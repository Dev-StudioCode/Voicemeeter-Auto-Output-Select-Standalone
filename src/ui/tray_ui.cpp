#include "vm_auto/tray_ui.hpp"

#include "resource.h"
#include "vm_auto/logger.hpp"

#include <shellapi.h>

#include <algorithm>
#include <cstdio>

namespace vm_auto {
namespace {

constexpr const wchar_t* kTrayWindowClass = L"VmAutoOutputSelect_TrayWindow";
constexpr UINT kTrayCallbackMsg = WM_APP + 42;
constexpr UINT kTrayIconId = 1;

enum MenuCmd : UINT {
    kCmdReconnectNow = 1001,
    kCmdTogglePause = 1002,
    kCmdToggleToasts = 1003,
    kCmdToggleStartup = 1004,
    kCmdOpenSettings = 1005,
    kCmdOpenLog = 1006,
    kCmdOpenConfigFolder = 1007,
    kCmdExit = 1008,
};

const wchar_t* HealthLabel(BusHealth health) {
    switch (health) {
    case BusHealth::Unassigned:
        return L"Empty";
    case BusHealth::Healthy:
        return L"Connected";
    case BusHealth::WaitingForDevice:
        return L"Disconnected";
    case BusHealth::Reconnecting:
        return L"Reconnecting...";
    case BusHealth::Failed:
        return L"Retry limit reached";
    }
    return L"Unknown";
}

std::wstring TruncateText(const std::wstring& s, size_t maxLen) {
    if (s.size() <= maxLen) {
        return s;
    }
    if (maxLen <= 3) {
        return s.substr(0, maxLen);
    }
    return s.substr(0, maxLen - 3) + L"...";
}

}  // namespace

TrayController::~TrayController() {
    Destroy();
}

bool TrayController::Create(HINSTANCE hInstance, TrayActions actions) {
    if (m_hwnd) {
        return true;
    }
    m_hInstance = hInstance;
    m_actions = std::move(actions);
    m_taskbarCreatedMsg = RegisterWindowMessageW(L"TaskbarCreated");

    m_iconNormal = LoadIconW(hInstance, MAKEINTRESOURCEW(IDI_APP_ICON));
    m_iconWarning = LoadIconW(hInstance, MAKEINTRESOURCEW(IDI_WARN_ICON));
    m_iconPaused = LoadIconW(hInstance, MAKEINTRESOURCEW(IDI_PAUSED_ICON));
    if (!m_iconNormal) {
        m_iconNormal = LoadIconW(nullptr, IDI_APPLICATION);
    }
    m_activeIcon = m_iconNormal;

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = &TrayController::WndProc;
    wc.hInstance = hInstance;
    wc.hIcon = m_iconNormal;
    wc.lpszClassName = kTrayWindowClass;
    RegisterClassExW(&wc);

    m_hwnd = CreateWindowExW(
        0, kTrayWindowClass, L"Voicemeeter Auto Output Select", WS_OVERLAPPEDWINDOW, 0, 0, 0, 0,
        nullptr, nullptr, hInstance, this);
    if (!m_hwnd) {
        Logger::Logf(LogLevel::Error, L"Failed to create tray window (err=%lu)", GetLastError());
        return false;
    }

    RegisterTrayIcon();
    return true;
}

void TrayController::Destroy() {
    UnregisterTrayIcon();
    if (m_hwnd) {
        DestroyWindow(m_hwnd);
        m_hwnd = nullptr;
    }
}

void TrayController::RegisterTrayIcon() {
    if (!m_hwnd) {
        return;
    }
    NOTIFYICONDATAW nid{};
    nid.cbSize = sizeof(nid);
    nid.hWnd = m_hwnd;
    nid.uID = kTrayIconId;
    nid.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
    nid.uCallbackMessage = kTrayCallbackMsg;
    nid.hIcon = m_activeIcon ? m_activeIcon : m_iconNormal;
    wcsncpy(nid.szTip, TruncateText(m_tooltip, 127).c_str(), 127);

    m_iconAdded = Shell_NotifyIconW(NIM_ADD, &nid) != FALSE;
    if (m_iconAdded) {
        nid.uVersion = NOTIFYICON_VERSION_4;
        Shell_NotifyIconW(NIM_SETVERSION, &nid);
    }
}

void TrayController::UnregisterTrayIcon() {
    if (!m_hwnd || !m_iconAdded) {
        return;
    }
    NOTIFYICONDATAW nid{};
    nid.cbSize = sizeof(nid);
    nid.hWnd = m_hwnd;
    nid.uID = kTrayIconId;
    Shell_NotifyIconW(NIM_DELETE, &nid);
    m_iconAdded = false;
}

void TrayController::ApplyIconStateLocked(const ReconcilerSnapshot& snap, const AppConfig& cfg) {
    HICON nextIcon = m_iconNormal;
    std::wstring nextTip = L"Voicemeeter Auto Output Select";

    if (cfg.paused) {
        if (m_iconPaused) {
            nextIcon = m_iconPaused;
        }
        nextTip += L" (Paused)";
    } else if (!snap.voicemeeterRunning) {
        if (m_iconPaused) {
            nextIcon = m_iconPaused;
        }
        nextTip += L" - Waiting for Voicemeeter";
    } else if (snap.activeIssueCount > 0) {
        if (m_iconWarning) {
            nextIcon = m_iconWarning;
        }
        wchar_t suffix[64]{};
        swprintf(suffix, 64, L" - %d output(s) disconnected", snap.activeIssueCount);
        nextTip += suffix;
    } else {
        wchar_t suffix[64]{};
        swprintf(suffix, 64, L" - Monitoring A1-A%d", std::max(1, snap.busCount));
        nextTip += suffix;
    }

    if (nextIcon == m_activeIcon && nextTip == m_tooltip) {
        return;
    }

    m_activeIcon = nextIcon;
    m_tooltip = nextTip;

    if (!m_hwnd || !m_iconAdded) {
        return;
    }

    NOTIFYICONDATAW nid{};
    nid.cbSize = sizeof(nid);
    nid.hWnd = m_hwnd;
    nid.uID = kTrayIconId;
    nid.uFlags = NIF_ICON | NIF_TIP;
    nid.hIcon = m_activeIcon;
    wcsncpy(nid.szTip, TruncateText(m_tooltip, 127).c_str(), 127);
    Shell_NotifyIconW(NIM_MODIFY, &nid);
}

void TrayController::UpdateIconAndTooltip(const ReconcilerSnapshot& snap, const AppConfig& cfg) {
    ApplyIconStateLocked(snap, cfg);
}

void TrayController::ShowToast(
    const std::wstring& title, const std::wstring& message, bool isWarning) {
    if (!m_hwnd || !m_iconAdded) {
        return;
    }
    NOTIFYICONDATAW nid{};
    nid.cbSize = sizeof(nid);
    nid.hWnd = m_hwnd;
    nid.uID = kTrayIconId;
    nid.uFlags = NIF_INFO;
    nid.dwInfoFlags = (isWarning ? NIIF_WARNING : NIIF_INFO) | NIIF_NOSOUND;
    wcsncpy(nid.szInfoTitle, TruncateText(title, 63).c_str(), 63);
    wcsncpy(nid.szInfo, TruncateText(message, 255).c_str(), 255);
    Shell_NotifyIconW(NIM_MODIFY, &nid);
}

void TrayController::ShowContextMenu() {
    if (!m_hwnd) {
        return;
    }

    AppConfig cfg;
    ReconcilerSnapshot snap;
    if (m_actions.getState) {
        auto statePair = m_actions.getState();
        cfg = std::move(statePair.first);
        snap = std::move(statePair.second);
    }

    HMENU menu = CreatePopupMenu();
    if (!menu) {
        return;
    }

    if (!snap.voicemeeterRunning) {
        AppendMenuW(menu, MF_STRING | MF_GRAYED, 0, L"Voicemeeter: Not running (standby)");
    } else {
        wchar_t hdr[128]{};
        const wchar_t* edition = (snap.busCount >= 5) ? L"Potato"
                                 : (snap.busCount == 3) ? L"Banana"
                                                        : L"Standard";
        swprintf(
            hdr, 128, L"Voicemeeter %ls - Reconnects: %d", edition, snap.reconnectCount);
        AppendMenuW(menu, MF_STRING | MF_GRAYED, 0, hdr);

        for (int i = 0; i < snap.busCount && i < kMaxPhysicalBuses; ++i) {
            const BusStatus& bs = snap.buses[i];
            wchar_t line[256]{};
            if (bs.deviceName.empty()) {
                swprintf(line, 256, L"  A%d: (unassigned)", i + 1);
            } else {
                swprintf(
                    line, 256, L"  A%d [%ls] %ls (%ls)", i + 1, DriverTypeToLabel(bs.driverType),
                    TruncateText(bs.deviceName, 40).c_str(), HealthLabel(bs.health));
            }
            AppendMenuW(menu, MF_STRING | MF_GRAYED, 0, line);
        }
    }

    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, kCmdReconnectNow, L"Reconnect All Outputs Now");
    AppendMenuW(
        menu, MF_STRING | (cfg.paused ? MF_CHECKED : MF_UNCHECKED), kCmdTogglePause,
        L"Pause Auto-Reconnect");
    AppendMenuW(
        menu, MF_STRING | (cfg.toastNotifications ? MF_CHECKED : MF_UNCHECKED), kCmdToggleToasts,
        L"Toast Notifications");
    AppendMenuW(
        menu, MF_STRING | (cfg.startWithWindows ? MF_CHECKED : MF_UNCHECKED), kCmdToggleStartup,
        L"Start with Windows");

    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, kCmdOpenSettings, L"Settings...");
    AppendMenuW(menu, MF_STRING, kCmdOpenLog, L"Open Log File");
    AppendMenuW(menu, MF_STRING, kCmdOpenConfigFolder, L"Open Config Folder");

    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, kCmdExit, L"Exit");

    POINT pt{};
    GetCursorPos(&pt);
    SetForegroundWindow(m_hwnd);
    UINT selected = TrackPopupMenuEx(
        menu, TPM_RIGHTBUTTON | TPM_RETURNCMD | TPM_NONOTIFY, pt.x, pt.y, m_hwnd, nullptr);
    PostMessageW(m_hwnd, WM_NULL, 0, 0);
    DestroyMenu(menu);

    switch (selected) {
    case kCmdReconnectNow:
        if (m_actions.onReconnectNow) {
            m_actions.onReconnectNow();
        }
        break;
    case kCmdTogglePause:
        if (m_actions.onTogglePause) {
            m_actions.onTogglePause();
        }
        break;
    case kCmdToggleToasts:
        if (m_actions.onToggleToasts) {
            m_actions.onToggleToasts();
        }
        break;
    case kCmdToggleStartup:
        if (m_actions.onToggleStartup) {
            m_actions.onToggleStartup();
        }
        break;
    case kCmdOpenSettings:
        if (m_actions.onOpenSettings) {
            m_actions.onOpenSettings();
        }
        break;
    case kCmdOpenLog:
        if (m_actions.onOpenLog) {
            m_actions.onOpenLog();
        }
        break;
    case kCmdOpenConfigFolder:
        if (m_actions.onOpenConfigFolder) {
            m_actions.onOpenConfigFolder();
        }
        break;
    case kCmdExit:
        if (m_actions.onExit) {
            m_actions.onExit();
        }
        break;
    default:
        break;
    }
}

LRESULT CALLBACK TrayController::WndProc(
    HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    auto* self = reinterpret_cast<TrayController*>(GetWindowLongPtrW(hWnd, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        self = static_cast<TrayController*>(cs->lpCreateParams);
        SetWindowLongPtrW(hWnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    }

    if (self) {
        if (msg == self->m_taskbarCreatedMsg && self->m_taskbarCreatedMsg != 0) {
            self->RegisterTrayIcon();
            return 0;
        }
        if (msg == kTrayCallbackMsg) {
            UINT event = LOWORD(lParam);
            if (event == WM_RBUTTONUP || event == WM_CONTEXTMENU || event == NIN_SELECT ||
                event == NIN_KEYSELECT || event == WM_LBUTTONUP) {
                self->ShowContextMenu();
            } else if (event == WM_LBUTTONDBLCLK) {
                if (self->m_actions.onOpenSettings) {
                    self->m_actions.onOpenSettings();
                }
            }
            return 0;
        }
        if (msg == WM_ENDSESSION && wParam) {
            if (self->m_actions.onExit) {
                self->m_actions.onExit();
            }
            return 0;
        }
    }

    return DefWindowProcW(hWnd, msg, wParam, lParam);
}

}  // namespace vm_auto
