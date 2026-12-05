#include "vm_auto/device_window.hpp"

#include "vm_auto/logger.hpp"

#include <dbt.h>

namespace vm_auto {
namespace {

constexpr const wchar_t* kDeviceWindowClass = L"VmAutoOutputSelect_DeviceListener";
constexpr GUID kKSCategoryAudio = {
    0x6994AD04, 0x93EF, 0x11D0, {0xA3, 0xCC, 0x00, 0xA0, 0xC9, 0x22, 0x31, 0x96}};

}  // namespace

DeviceChangeWindow::DeviceChangeWindow(HANDLE wakeEvent) : m_wakeEvent(wakeEvent) {}

DeviceChangeWindow::~DeviceChangeWindow() {
    Destroy();
}

bool DeviceChangeWindow::Create(HINSTANCE hInstance) {
    if (m_hwnd) {
        return true;
    }

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = &DeviceChangeWindow::WndProc;
    wc.hInstance = hInstance;
    wc.lpszClassName = kDeviceWindowClass;
    RegisterClassExW(&wc);

    m_hwnd = CreateWindowExW(
        0, kDeviceWindowClass, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, hInstance, this);
    if (!m_hwnd) {
        Logger::Logf(
            LogLevel::Warn, L"Failed to create PnP device listener window (err=%lu)",
            GetLastError());
        return false;
    }

    DEV_BROADCAST_DEVICEINTERFACE_W filter{};
    filter.dbcc_size = sizeof(filter);
    filter.dbcc_devicetype = DBT_DEVTYP_DEVICEINTERFACE;
    filter.dbcc_classguid = kKSCategoryAudio;
    m_devNotify = RegisterDeviceNotificationW(
        m_hwnd, &filter, DEVICE_NOTIFY_WINDOW_HANDLE);
    if (!m_devNotify) {
        Logger::Logf(
            LogLevel::Warn, L"RegisterDeviceNotificationW failed (err=%lu)", GetLastError());
    }
    return true;
}

void DeviceChangeWindow::Destroy() {
    if (m_devNotify) {
        UnregisterDeviceNotification(m_devNotify);
        m_devNotify = nullptr;
    }
    if (m_hwnd) {
        DestroyWindow(m_hwnd);
        m_hwnd = nullptr;
    }
}

LRESULT CALLBACK DeviceChangeWindow::WndProc(
    HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    auto* self = reinterpret_cast<DeviceChangeWindow*>(GetWindowLongPtrW(hWnd, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        self = static_cast<DeviceChangeWindow*>(cs->lpCreateParams);
        SetWindowLongPtrW(hWnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    }

    if (msg == WM_DEVICECHANGE && self && self->m_wakeEvent) {
        if (wParam == DBT_DEVICEARRIVAL || wParam == DBT_DEVICEREMOVECOMPLETE ||
            wParam == DBT_DEVNODES_CHANGED) {
            SetEvent(self->m_wakeEvent);
        }
    }
    return DefWindowProcW(hWnd, msg, wParam, lParam);
}

}  // namespace vm_auto
