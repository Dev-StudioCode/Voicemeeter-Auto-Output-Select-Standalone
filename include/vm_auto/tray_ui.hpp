#pragma once

#include "vm_auto/config.hpp"
#include "vm_auto/reconciler.hpp"

#include <windows.h>

#include <functional>
#include <string>

namespace vm_auto {

struct TrayActions {
    std::function<void()> onReconnectNow;
    std::function<void()> onTogglePause;
    std::function<void()> onToggleToasts;
    std::function<void()> onToggleStartup;
    std::function<void()> onOpenSettings;
    std::function<void()> onOpenLog;
    std::function<void()> onOpenConfigFolder;
    std::function<void()> onExit;
    std::function<std::pair<AppConfig, ReconcilerSnapshot>()> getState;
};

class TrayController {
public:
    TrayController() = default;
    ~TrayController();

    TrayController(const TrayController&) = delete;
    TrayController& operator=(const TrayController&) = delete;

    bool Create(HINSTANCE hInstance, TrayActions actions);
    void Destroy();

    void UpdateIconAndTooltip(const ReconcilerSnapshot& snap, const AppConfig& cfg);
    void ShowToast(const std::wstring& title, const std::wstring& message, bool isWarning);
    HWND GetHwnd() const { return m_hwnd; }

private:
    static LRESULT CALLBACK WndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);

    void RegisterTrayIcon();
    void UnregisterTrayIcon();
    void ShowContextMenu();
    void ApplyIconStateLocked(const ReconcilerSnapshot& snap, const AppConfig& cfg);

    HINSTANCE m_hInstance = nullptr;
    HWND m_hwnd = nullptr;
    UINT m_taskbarCreatedMsg = 0;

    HICON m_iconNormal = nullptr;
    HICON m_iconWarning = nullptr;
    HICON m_iconPaused = nullptr;
    HICON m_activeIcon = nullptr;
    std::wstring m_tooltip = L"Voicemeeter Auto Output Select";
    bool m_iconAdded = false;

    TrayActions m_actions;
};

}  // namespace vm_auto
