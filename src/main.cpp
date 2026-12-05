#include "vm_auto/audio_monitor.hpp"
#include "vm_auto/config.hpp"
#include "vm_auto/device_window.hpp"
#include "vm_auto/logger.hpp"
#include "vm_auto/reconciler.hpp"
#include "vm_auto/settings_dialog.hpp"
#include "vm_auto/startup.hpp"
#include "vm_auto/tray_ui.hpp"
#include "vm_auto/voicemeeter_client.hpp"
#include "vm_auto/win_utils.hpp"

#include <windows.h>
#include <commctrl.h>
#include <shellapi.h>

#include <atomic>
#include <cstdio>
#include <filesystem>
#include <memory>
#include <mutex>
#include <thread>

namespace vm_auto {
namespace {

constexpr const wchar_t* kSingleInstanceMutex = L"Local\\VoicemeeterAutoOutputSelect.SingleInstance";
constexpr UINT kMsgSyncTray = WM_APP + 101;
constexpr UINT kMsgShowToast = WM_APP + 102;
constexpr UINT kMsgQuitApp = WM_APP + 103;

struct ToastPayload {
    std::wstring title;
    std::wstring message;
    bool isWarning = false;
};

struct AppRuntime {
    std::wstring configPath;
    std::mutex mutex;
    AppConfig config;
    ReconcilerSnapshot snapshot;
    bool forceReconnect = false;

    std::atomic<bool> stopRequested{false};
    std::atomic<bool> settingsOpen{false};
    HANDLE wakeEvent = nullptr;
    HANDLE stopEvent = nullptr;
    HWND uiNotifyHwnd = nullptr;
};

AppRuntime* g_ctrlHandlerRuntime = nullptr;

BOOL WINAPI ConsoleCtrlHandler(DWORD ctrlType) {
    if (ctrlType == CTRL_C_EVENT || ctrlType == CTRL_CLOSE_EVENT ||
        ctrlType == CTRL_BREAK_EVENT) {
        if (g_ctrlHandlerRuntime && g_ctrlHandlerRuntime->uiNotifyHwnd) {
            g_ctrlHandlerRuntime->stopRequested.store(true, std::memory_order_release);
            if (g_ctrlHandlerRuntime->stopEvent) {
                SetEvent(g_ctrlHandlerRuntime->stopEvent);
            }
            PostMessageW(g_ctrlHandlerRuntime->uiNotifyHwnd, kMsgQuitApp, 0, 0);
        }
        return TRUE;
    }
    return FALSE;
}

void SyncUiAsync(const AppRuntime& rt) {
    if (rt.uiNotifyHwnd) {
        PostMessageW(rt.uiNotifyHwnd, kMsgSyncTray, 0, 0);
    }
}

void PostToastAsync(const AppRuntime& rt, const ReconcilerEvent& ev) {
    if (!rt.uiNotifyHwnd) {
        return;
    }
    auto payload = std::make_unique<ToastPayload>();
    wchar_t busTag[16]{};
    swprintf(busTag, 16, L"A%d", ev.busIndex + 1);

    switch (ev.type) {
    case ReconcilerEventType::DeviceDisconnected:
        payload->title = L"Voicemeeter Output Disconnected";
        payload->message = std::wstring(busTag) + L" (" + DriverTypeToLabel(ev.driverType) +
                           L"): " + ev.deviceName + L" unplugged. Waiting to reconnect.";
        payload->isWarning = true;
        break;
    case ReconcilerEventType::DeviceReconnected:
        payload->title = L"Voicemeeter Output Reconnected";
        payload->message = std::wstring(busTag) + L" (" + DriverTypeToLabel(ev.driverType) +
                           L"): " + ev.deviceName + L" restored.";
        payload->isWarning = false;
        break;
    case ReconcilerEventType::ReconnectFailed:
        payload->title = L"Voicemeeter Reconnect Failed";
        payload->message = std::wstring(busTag) + L": Could not re-bind " + ev.deviceName +
                           L" after retries.";
        payload->isWarning = true;
        break;
    }
    PostMessageW(
        rt.uiNotifyHwnd, kMsgShowToast, 0, reinterpret_cast<LPARAM>(payload.release()));
}

void RunWorkerLoop(AppRuntime* rt) {
    ComInitScope com(COINIT_MULTITHREADED);
    if (!com.Ok()) {
        Logger::Log(LogLevel::Error, L"Worker COM initialization failed.");
    }

    VoicemeeterRemoteClient vmClient;
    CoreAudioMonitor audioMonitor(rt->wakeEvent);
    audioMonitor.Start();

    Reconciler reconciler(vmClient, audioMonitor);
    reconciler.SetEventCallback([rt](const ReconcilerEvent& ev) {
        bool toastsEnabled = false;
        {
            std::lock_guard<std::mutex> lock(rt->mutex);
            toastsEnabled = rt->config.toastNotifications;
        }
        if (toastsEnabled) {
            PostToastAsync(*rt, ev);
        }
        SyncUiAsync(*rt);
    });

    auto interruptibleSleep = [rt](int ms) -> bool {
        if (ms <= 0) {
            return !rt->stopRequested.load(std::memory_order_acquire);
        }
        DWORD waitRc = WaitForSingleObject(rt->stopEvent, static_cast<DWORD>(ms));
        return waitRc == WAIT_TIMEOUT && !rt->stopRequested.load(std::memory_order_acquire);
    };

    Logger::Log(LogLevel::Info, L"Event-driven monitor loop started.");

    HANDLE handles[2] = {rt->stopEvent, rt->wakeEvent};
    while (!rt->stopRequested.load(std::memory_order_acquire)) {
        AppConfig cfgSnapshot;
        bool forceNow = false;
        {
            std::lock_guard<std::mutex> lock(rt->mutex);
            cfgSnapshot = rt->config;
            forceNow = rt->forceReconnect;
            rt->forceReconnect = false;
        }

        uint64_t nowMs = GetTickCount64();
        int waitMs = reconciler.Step(nowMs, cfgSnapshot, forceNow, interruptibleSleep);

        {
            std::lock_guard<std::mutex> lock(rt->mutex);
            rt->snapshot = reconciler.Snapshot(cfgSnapshot.paused);
        }
        SyncUiAsync(*rt);

        if (rt->stopRequested.load(std::memory_order_acquire)) {
            break;
        }

        DWORD timeout = (waitMs <= 0) ? 100 : static_cast<DWORD>(waitMs);
        DWORD rc = WaitForMultipleObjects(2, handles, FALSE, timeout);
        if (rc == WAIT_OBJECT_0) {
            break;
        }
    }

    reconciler.Reset();
    audioMonitor.Stop();
    vmClient.Disconnect();
    Logger::Log(LogLevel::Info, L"Worker loop shut down cleanly.");
}

constexpr const wchar_t* kAppDispatchClass = L"VmAutoOutputSelect_Dispatch";

struct DispatchCtx {
    AppRuntime* rt = nullptr;
    TrayController* tray = nullptr;
};

LRESULT CALLBACK DispatchWndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    auto* ctx = reinterpret_cast<DispatchCtx*>(GetWindowLongPtrW(hWnd, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        ctx = static_cast<DispatchCtx*>(cs->lpCreateParams);
        SetWindowLongPtrW(hWnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(ctx));
    }

    if (ctx && ctx->rt && ctx->tray) {
        if (msg == kMsgSyncTray) {
            AppConfig cfg;
            ReconcilerSnapshot snap;
            {
                std::lock_guard<std::mutex> lock(ctx->rt->mutex);
                cfg = ctx->rt->config;
                snap = ctx->rt->snapshot;
            }
            ctx->tray->UpdateIconAndTooltip(snap, cfg);
            return 0;
        }
        if (msg == kMsgShowToast) {
            std::unique_ptr<ToastPayload> payload(reinterpret_cast<ToastPayload*>(lParam));
            if (payload) {
                ctx->tray->ShowToast(payload->title, payload->message, payload->isWarning);
            }
            return 0;
        }
        if (msg == kMsgQuitApp) {
            PostQuitMessage(0);
            return 0;
        }
    }
    return DefWindowProcW(hWnd, msg, wParam, lParam);
}

}  // namespace
}  // namespace vm_auto

int WINAPI wWinMain(HINSTANCE hInstance, HINSTANCE, PWSTR, int) {
    using namespace vm_auto;

    ComInitScope mainCom(COINIT_APARTMENTTHREADED);
    Logger::Init(DefaultLogFilePath(), true);

    SingleInstanceLock instanceLock(kSingleInstanceMutex);
    if (!instanceLock.Acquired()) {
        Logger::Log(LogLevel::Info, L"Another instance is already running; exiting.");
        return 0;
    }

    EnableEcoMode();

    INITCOMMONCONTROLSEX icc{};
    icc.dwSize = sizeof(icc);
    icc.dwICC = ICC_STANDARD_CLASSES | ICC_WIN95_CLASSES;
    InitCommonControlsEx(&icc);

    AppRuntime runtime;
    runtime.configPath = ConfigStore::DefaultConfigPath();
    runtime.config = ConfigStore::Load(runtime.configPath);
    runtime.config.startWithWindows = StartupManager::IsEnabled();
    Logger::SetVerbose(runtime.config.verboseLogging);
    ConfigStore::Save(runtime.configPath, runtime.config);

    runtime.wakeEvent = CreateEventW(nullptr, FALSE, TRUE, nullptr);
    runtime.stopEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!runtime.wakeEvent || !runtime.stopEvent) {
        Logger::Log(LogLevel::Error, L"Failed to create synchronization events.");
        if (runtime.wakeEvent) {
            CloseHandle(runtime.wakeEvent);
        }
        if (runtime.stopEvent) {
            CloseHandle(runtime.stopEvent);
        }
        return 1;
    }

    TrayController tray;
    DispatchCtx dispatchCtx{&runtime, &tray};

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = &DispatchWndProc;
    wc.hInstance = hInstance;
    wc.lpszClassName = kAppDispatchClass;
    RegisterClassExW(&wc);

    runtime.uiNotifyHwnd = CreateWindowExW(
        0, kAppDispatchClass, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, hInstance, &dispatchCtx);

    g_ctrlHandlerRuntime = &runtime;
    SetConsoleCtrlHandler(ConsoleCtrlHandler, TRUE);

    TrayActions actions;
    actions.getState = [&runtime]() -> std::pair<AppConfig, ReconcilerSnapshot> {
        std::lock_guard<std::mutex> lock(runtime.mutex);
        return {runtime.config, runtime.snapshot};
    };
    actions.onReconnectNow = [&runtime]() {
        {
            std::lock_guard<std::mutex> lock(runtime.mutex);
            runtime.forceReconnect = true;
        }
        Logger::Log(LogLevel::Info, L"Manual reconnect triggered from tray.");
        SetEvent(runtime.wakeEvent);
    };
    actions.onTogglePause = [&runtime, &tray]() {
        AppConfig updated;
        ReconcilerSnapshot snap;
        {
            std::lock_guard<std::mutex> lock(runtime.mutex);
            runtime.config.paused = !runtime.config.paused;
            updated = runtime.config;
            snap = runtime.snapshot;
        }
        ConfigStore::Save(runtime.configPath, updated);
        tray.UpdateIconAndTooltip(snap, updated);
        SetEvent(runtime.wakeEvent);
    };
    actions.onToggleToasts = [&runtime]() {
        AppConfig updated;
        {
            std::lock_guard<std::mutex> lock(runtime.mutex);
            runtime.config.toastNotifications = !runtime.config.toastNotifications;
            updated = runtime.config;
        }
        ConfigStore::Save(runtime.configPath, updated);
    };
    actions.onToggleStartup = [&runtime]() {
        bool targetState = false;
        AppConfig updated;
        {
            std::lock_guard<std::mutex> lock(runtime.mutex);
            targetState = !runtime.config.startWithWindows;
        }
        if (StartupManager::SetEnabled(targetState)) {
            std::lock_guard<std::mutex> lock(runtime.mutex);
            runtime.config.startWithWindows = targetState;
            updated = runtime.config;
            ConfigStore::Save(runtime.configPath, updated);
        }
    };
    actions.onOpenSettings = [hInstance, &runtime, &tray]() {
        if (runtime.settingsOpen.exchange(true)) {
            return;
        }
        AppConfig edited;
        {
            std::lock_guard<std::mutex> lock(runtime.mutex);
            edited = runtime.config;
            edited.startWithWindows = StartupManager::IsEnabled();
        }
        if (ShowSettingsDialog(hInstance, tray.GetHwnd(), edited)) {
            StartupManager::SetEnabled(edited.startWithWindows);
            Logger::SetVerbose(edited.verboseLogging);
            {
                std::lock_guard<std::mutex> lock(runtime.mutex);
                edited.paused = runtime.config.paused;
                runtime.config = edited;
            }
            ConfigStore::Save(runtime.configPath, edited);
            SetEvent(runtime.wakeEvent);
        }
        runtime.settingsOpen.store(false);
    };
    actions.onOpenLog = []() {
        std::wstring logPath = Logger::GetLogFilePath();
        if (!logPath.empty()) {
            ShellExecuteW(nullptr, L"open", logPath.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        }
    };
    actions.onOpenConfigFolder = [&runtime]() {
        std::wstring dir = std::filesystem::path(runtime.configPath).parent_path().wstring();
        if (!dir.empty()) {
            ShellExecuteW(nullptr, L"open", dir.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        }
    };
    actions.onExit = [&runtime]() {
        runtime.stopRequested.store(true, std::memory_order_release);
        SetEvent(runtime.stopEvent);
        PostQuitMessage(0);
    };

    tray.Create(hInstance, std::move(actions));

    DeviceChangeWindow devWin(runtime.wakeEvent);
    devWin.Create(hInstance);

    std::thread worker(RunWorkerLoop, &runtime);

    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    runtime.stopRequested.store(true, std::memory_order_release);
    SetEvent(runtime.stopEvent);
    if (worker.joinable()) {
        worker.join();
    }

    devWin.Destroy();
    tray.Destroy();
    if (runtime.uiNotifyHwnd) {
        DestroyWindow(runtime.uiNotifyHwnd);
        runtime.uiNotifyHwnd = nullptr;
    }
    g_ctrlHandlerRuntime = nullptr;
    CloseHandle(runtime.stopEvent);
    CloseHandle(runtime.wakeEvent);
    return 0;
}
