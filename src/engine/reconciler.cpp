#include "vm_auto/reconciler.hpp"

#include "vm_auto/logger.hpp"
#include "vm_auto/win_utils.hpp"

#include <algorithm>

namespace vm_auto {
namespace {

constexpr uint64_t kStartupGraceMs = 1500;
constexpr int kMaxIdleWaitMs = 60000;
constexpr int kRetryWakeCapMs = 500;

}  // namespace

Reconciler::Reconciler(IVoicemeeterClient& vm, IAudioSnapshotProvider& audio)
    : m_vm(vm), m_audio(audio) {}

void Reconciler::SetEventCallback(EventCallback cb) {
    m_eventCb = std::move(cb);
}

void Reconciler::Reset() {
    m_vmWasRunning = false;
    m_lastBusCount = 0;
    m_vmConnectedSinceMs = 0;
    for (int i = 0; i < kMaxPhysicalBuses; ++i) {
        m_buses[i] = InternalBusState{};
    }
}

bool Reconciler::IsDriverAllowed(DriverType type, const AppConfig& cfg) {
    switch (type) {
    case DriverType::Wdm:
        return cfg.allowWdm;
    case DriverType::Ks:
        return cfg.allowKs;
    case DriverType::Mme:
        return cfg.allowMme;
    case DriverType::Asio:
        return cfg.allowAsio;
    default:
        return false;
    }
}

DriverType Reconciler::InferDriverType(
    const std::vector<OutputDeviceEntry>& devices, const std::wstring& deviceName) {
    static constexpr DriverType kPreferenceOrder[] = {
        DriverType::Wdm, DriverType::Ks, DriverType::Mme, DriverType::Asio};
    std::wstring normTarget = NormalizeDeviceName(deviceName);
    for (DriverType pref : kPreferenceOrder) {
        for (const auto& entry : devices) {
            if (entry.type == pref && NormalizeDeviceName(entry.name) == normTarget) {
                return pref;
            }
        }
    }
    return DriverType::Unknown;
}

bool Reconciler::FindDeviceInOutputList(
    const std::vector<OutputDeviceEntry>& devices,
    const std::wstring& targetName,
    DriverType type,
    std::wstring* outExactName) {
    if (targetName.empty()) {
        return false;
    }
    std::wstring normTarget = NormalizeDeviceName(targetName);
    for (const auto& entry : devices) {
        if (type != DriverType::Unknown && entry.type != type) {
            continue;
        }
        if (NormalizeDeviceName(entry.name) == normTarget) {
            if (outExactName) {
                *outExactName = entry.name;
            }
            return true;
        }
    }
    return false;
}

ReconcilerSnapshot Reconciler::Snapshot(bool paused) const {
    ReconcilerSnapshot snap;
    snap.voicemeeterRunning = m_vmWasRunning;
    snap.busCount = m_lastBusCount;
    snap.paused = paused;
    snap.reconnectCount = m_reconnectCount;
    for (int i = 0; i < kMaxPhysicalBuses; ++i) {
        snap.buses[i].busIndex = i;
        snap.buses[i].deviceName = m_buses[i].trackedName;
        snap.buses[i].driverType = m_buses[i].trackedType;
        snap.buses[i].health = m_buses[i].health;
        if (i < m_lastBusCount && !m_buses[i].trackedName.empty() &&
            (m_buses[i].health == BusHealth::WaitingForDevice ||
             m_buses[i].health == BusHealth::Failed ||
             m_buses[i].health == BusHealth::Reconnecting)) {
            ++snap.activeIssueCount;
        }
    }
    return snap;
}

int Reconciler::Step(
    uint64_t nowMs, const AppConfig& cfg, bool forceReconnect, const SleepFn& sleepFn) {
    if (!m_vm.EnsureLoggedIn()) {
        if (m_vmWasRunning) {
            Reset();
        }
        return 3000;
    }

    int busCount = 0;
    if (!m_vm.IsVoicemeeterRunning(busCount) || busCount <= 0) {
        if (m_vmWasRunning) {
            Logger::Log(LogLevel::Info, L"Voicemeeter closed; waiting for restart...");
            Reset();
        }
        return 2500;
    }

    if (!m_vmWasRunning) {
        m_vmWasRunning = true;
        m_lastBusCount = busCount;
        m_vmConnectedSinceMs = nowMs;
        Logger::Logf(LogLevel::Info, L"Voicemeeter active with %d physical hardware outputs.", busCount);
    } else {
        m_lastBusCount = busCount;
    }

    m_vm.IsParametersDirty();

    auto vmrOutputs = m_vm.EnumerateOutputDevices();
    CoreAudioSnapshot audioSnap = m_audio.InspectActiveEndpoints();

    bool graceElapsed = (nowMs - m_vmConnectedSinceMs) >= kStartupGraceMs;
    int nextWaitMs = kMaxIdleWaitMs;

    for (int i = 0; i < busCount && i < kMaxPhysicalBuses; ++i) {
        BusAssignment current;
        if (!m_vm.ReadBusAssignment(i, current)) {
            continue;
        }

        InternalBusState& state = m_buses[i];
        if (current.deviceName.empty()) {
            state = InternalBusState{};
            state.health = BusHealth::Unassigned;
            continue;
        }

        if (current.driverType == DriverType::Unknown) {
            DriverType inferred = InferDriverType(vmrOutputs, current.deviceName);
            if (inferred != DriverType::Unknown) {
                current.driverType = inferred;
            } else if (EqualsIgnoreCase(current.deviceName, state.trackedName)) {
                current.driverType = state.trackedType;
            }
        }

        bool nameChanged = !EqualsIgnoreCase(current.deviceName, state.trackedName);
        bool typeChanged = current.driverType != DriverType::Unknown &&
                           state.trackedType != DriverType::Unknown &&
                           current.driverType != state.trackedType;
        if (nameChanged || typeChanged) {
            bool hadPriorAssignment = !state.trackedName.empty();
            state = InternalBusState{};
            state.trackedName = current.deviceName;
            state.trackedType = current.driverType;
            state.startupRecoveryDone = cfg.respectManualChanges ? (graceElapsed || hadPriorAssignment) : true;
            state.health = BusHealth::Healthy;
        } else if (state.trackedType == DriverType::Unknown &&
                   current.driverType != DriverType::Unknown) {
            state.trackedType = current.driverType;
        }

        DriverType effectiveType =
            (current.driverType != DriverType::Unknown) ? current.driverType : state.trackedType;
        if (effectiveType == DriverType::Unknown || !IsDriverAllowed(effectiveType, cfg)) {
            state.sawDisconnected = false;
            state.pendingReconnect = false;
            state.health = BusHealth::Healthy;
            continue;
        }

        bool presentInVmr = FindDeviceInOutputList(vmrOutputs, current.deviceName, effectiveType);
        bool activeInCoreAudio =
            (effectiveType != DriverType::Wdm) ||
            (audioSnap.activeRenderNamesLower.count(ToLowerWide(current.deviceName)) > 0);

        if (!presentInVmr || !activeInCoreAudio) {
            if (!state.sawDisconnected) {
                Logger::Logf(
                    LogLevel::Warn, L"Bus A%d disconnected: \"%ls\" (%ls)", i + 1,
                    current.deviceName.c_str(), DriverTypeToLabel(effectiveType));
                if (m_eventCb) {
                    m_eventCb({ReconcilerEventType::DeviceDisconnected, i, current.deviceName,
                               effectiveType});
                }
            }
            state.sawDisconnected = true;
            state.pendingReconnect = false;
            state.failedAttempts = 0;
            state.health = BusHealth::WaitingForDevice;
            continue;
        }

        bool hasActiveSession =
            (effectiveType == DriverType::Wdm) &&
            (audioSnap.activeVmSessionNamesLower.count(ToLowerWide(current.deviceName)) > 0);

        if (effectiveType == DriverType::Wdm && audioSnap.anyActiveVmSession && hasActiveSession &&
            !forceReconnect) {
            if (state.sawDisconnected || state.pendingReconnect) {
                Logger::Logf(
                    LogLevel::Info, L"Bus A%d \"%ls\" active session verified.", i + 1,
                    current.deviceName.c_str());
            }
            state.sawDisconnected = false;
            state.pendingReconnect = false;
            state.failedAttempts = 0;
            state.startupRecoveryDone = true;
            state.health = BusHealth::Healthy;
            continue;
        }

        if (cfg.paused && !forceReconnect) {
            state.health =
                state.sawDisconnected ? BusHealth::WaitingForDevice : BusHealth::Healthy;
            continue;
        }

        bool deadWdmNeedsRecovery = cfg.checkWdmAudioSession && effectiveType == DriverType::Wdm &&
                                    audioSnap.anyActiveVmSession && !hasActiveSession &&
                                    graceElapsed &&
                                    (cfg.reconnectOnStartup || state.startupRecoveryDone);

        bool shouldRecover = forceReconnect || state.sawDisconnected || deadWdmNeedsRecovery;
        if (!shouldRecover) {
            state.health = BusHealth::Healthy;
            continue;
        }

        if (!forceReconnect && state.failedAttempts >= cfg.maxRetryAttempts) {
            state.health = BusHealth::Failed;
            continue;
        }

        if (!forceReconnect && state.lastAttemptMs != 0) {
            uint64_t waitWindow = (state.failedAttempts > 0)
                                      ? static_cast<uint64_t>(cfg.retryIntervalMs)
                                      : static_cast<uint64_t>(cfg.busCooldownMs);
            uint64_t elapsed = nowMs - state.lastAttemptMs;
            if (elapsed < waitWindow) {
                int rem = static_cast<int>(waitWindow - elapsed);
                nextWaitMs = std::min(nextWaitMs, std::max(rem, 50));
                nextWaitMs = std::min(nextWaitMs, kRetryWakeCapMs);
                continue;
            }
        }

        if (!forceReconnect) {
            if (!state.pendingReconnect) {
                state.pendingReconnect = true;
                state.readySinceMs = nowMs;
                state.health = BusHealth::Reconnecting;
                Logger::Logf(
                    LogLevel::Info, L"Bus A%d device ready (\"%ls\", %ls); debouncing %d ms...",
                    i + 1, current.deviceName.c_str(), DriverTypeToLabel(effectiveType),
                    cfg.debounceMs);
            }

            uint64_t settled = nowMs - state.readySinceMs;
            if (settled < static_cast<uint64_t>(cfg.debounceMs)) {
                int rem = static_cast<int>(static_cast<uint64_t>(cfg.debounceMs) - settled);
                nextWaitMs = std::min(nextWaitMs, std::max(rem, 50));
                continue;
            }
        }

        AttemptReconnectBus(i, current.deviceName, effectiveType, nowMs, cfg, sleepFn);
    }

    if (!graceElapsed) {
        int rem = static_cast<int>(kStartupGraceMs - (nowMs - m_vmConnectedSinceMs));
        nextWaitMs = std::min(nextWaitMs, std::max(rem, 100));
    }

    return nextWaitMs;
}

void Reconciler::AttemptReconnectBus(
    int busIdx,
    const std::wstring& deviceName,
    DriverType type,
    uint64_t nowMs,
    const AppConfig& cfg,
    const SleepFn& sleepFn) {
    InternalBusState& state = m_buses[busIdx];
    state.health = BusHealth::Reconnecting;

    // Confirm user did not switch/clear the bus manually right before we apply.
    BusAssignment latest;
    if (m_vm.IsParametersDirty() < 0 || !m_vm.ReadBusAssignment(busIdx, latest) ||
        !EqualsIgnoreCase(latest.deviceName, deviceName)) {
        Logger::Logf(LogLevel::Info, L"Bus A%d changed externally before reconnect; skipping.", busIdx + 1);
        state.pendingReconnect = false;
        state.sawDisconnected = false;
        return;
    }

    auto vmrOutputs = m_vm.EnumerateOutputDevices();
    std::wstring exactName;
    if (!FindDeviceInOutputList(vmrOutputs, deviceName, type, &exactName)) {
        Logger::Logf(
            LogLevel::Warn, L"Bus A%d device \"%ls\" vanished before reconnect.", busIdx + 1,
            deviceName.c_str());
        state.pendingReconnect = false;
        state.sawDisconnected = true;
        state.health = BusHealth::WaitingForDevice;
        return;
    }

    Logger::Logf(
        LogLevel::Info, L"Reconnecting Bus A%d: clearing and re-selecting %ls \"%ls\"...",
        busIdx + 1, DriverTypeToLabel(type), exactName.c_str());

    long clearRc = m_vm.SetBusDevice(busIdx, type, L"");
    state.lastAttemptMs = nowMs;
    if (clearRc != 0) {
        Logger::Logf(LogLevel::Debug, L"Bus A%d clear returned rc=%ld", busIdx + 1, clearRc);
    }

    bool interrupted = sleepFn ? !sleepFn(cfg.clearDelayMs) : false;
    if (!interrupted && sleepFn) {
        for (int poll = 0; poll < 6; ++poll) {
            m_vm.IsParametersDirty();
            BusAssignment check;
            if (m_vm.ReadBusAssignment(busIdx, check) && check.deviceName.empty()) {
                break;
            }
            if (!sleepFn(50)) {
                interrupted = true;
                break;
            }
        }
    }

    // Always restore device assignment even if interrupted so the user's bus is never left blank.
    long setRc = m_vm.SetBusDevice(busIdx, type, exactName);
    state.pendingReconnect = false;

    if (interrupted) {
        return;
    }

    if (setRc != 0) {
        ++state.failedAttempts;
        state.health = (state.failedAttempts >= cfg.maxRetryAttempts)
                           ? BusHealth::Failed
                           : BusHealth::WaitingForDevice;
        Logger::Logf(
            LogLevel::Error, L"Bus A%d re-select failed (rc=%ld, attempt %d/%d).", busIdx + 1,
            setRc, state.failedAttempts, cfg.maxRetryAttempts);
        if (state.failedAttempts >= cfg.maxRetryAttempts && m_eventCb) {
            m_eventCb({ReconcilerEventType::ReconnectFailed, busIdx, exactName, type});
        }
        return;
    }

    state.sawDisconnected = false;
    state.failedAttempts = 0;
    state.startupRecoveryDone = true;
    state.health = BusHealth::Healthy;
    ++m_reconnectCount;

    Logger::Logf(
        LogLevel::Info, L"Bus A%d reconnected cleanly to \"%ls\".", busIdx + 1, exactName.c_str());
    if (m_eventCb) {
        m_eventCb({ReconcilerEventType::DeviceReconnected, busIdx, exactName, type});
    }
}

}  // namespace vm_auto
