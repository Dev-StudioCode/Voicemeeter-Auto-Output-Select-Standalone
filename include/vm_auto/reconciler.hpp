#pragma once

#include "vm_auto/audio_monitor.hpp"
#include "vm_auto/config.hpp"
#include "vm_auto/voicemeeter_client.hpp"

#include <array>
#include <cstdint>
#include <functional>
#include <string>

namespace vm_auto {

enum class BusHealth {
    Unassigned = 0,
    Healthy,
    WaitingForDevice,
    Reconnecting,
    Failed,
};

struct BusStatus {
    int busIndex = 0;
    std::wstring deviceName;
    DriverType driverType = DriverType::Unknown;
    BusHealth health = BusHealth::Unassigned;
};

struct ReconcilerSnapshot {
    bool voicemeeterRunning = false;
    int busCount = 0;
    bool paused = false;
    std::array<BusStatus, kMaxPhysicalBuses> buses{};
    int activeIssueCount = 0;
    int reconnectCount = 0;
};

enum class ReconcilerEventType {
    DeviceDisconnected,
    DeviceReconnected,
    ReconnectFailed,
};

struct ReconcilerEvent {
    ReconcilerEventType type = ReconcilerEventType::DeviceDisconnected;
    int busIndex = 0;
    std::wstring deviceName;
    DriverType driverType = DriverType::Unknown;
};

class Reconciler {
public:
    using SleepFn = std::function<bool(int ms)>;
    using EventCallback = std::function<void(const ReconcilerEvent&)>;

    Reconciler(IVoicemeeterClient& vm, IAudioSnapshotProvider& audio);

    void SetEventCallback(EventCallback cb);
    void Reset();

    // Evaluates all buses and returns recommended wait timeout in ms (or INFINITE-like maxWaitMs).
    int Step(uint64_t nowMs, const AppConfig& cfg, bool forceReconnect, const SleepFn& sleepFn);

    ReconcilerSnapshot Snapshot(bool paused) const;

    static bool IsDriverAllowed(DriverType type, const AppConfig& cfg);
    static DriverType InferDriverType(
        const std::vector<OutputDeviceEntry>& devices, const std::wstring& deviceName);
    static bool FindDeviceInOutputList(
        const std::vector<OutputDeviceEntry>& devices,
        const std::wstring& targetName,
        DriverType type,
        std::wstring* outExactName = nullptr);

private:
    struct InternalBusState {
        std::wstring trackedName;
        DriverType trackedType = DriverType::Unknown;
        bool sawDisconnected = false;
        bool pendingReconnect = false;
        bool startupRecoveryDone = false;
        uint64_t readySinceMs = 0;
        uint64_t lastAttemptMs = 0;
        int failedAttempts = 0;
        BusHealth health = BusHealth::Unassigned;
    };

    void AttemptReconnectBus(
        int busIdx,
        const std::wstring& deviceName,
        DriverType type,
        uint64_t nowMs,
        const AppConfig& cfg,
        const SleepFn& sleepFn);

    IVoicemeeterClient& m_vm;
    IAudioSnapshotProvider& m_audio;
    EventCallback m_eventCb;

    bool m_vmWasRunning = false;
    int m_lastBusCount = 0;
    uint64_t m_vmConnectedSinceMs = 0;
    int m_reconnectCount = 0;
    std::array<InternalBusState, kMaxPhysicalBuses> m_buses{};
};

}  // namespace vm_auto
