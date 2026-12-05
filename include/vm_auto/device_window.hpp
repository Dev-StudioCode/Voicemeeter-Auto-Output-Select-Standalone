#pragma once

#include <windows.h>

namespace vm_auto {

// Hidden message-only window that listens for KSCATEGORY_AUDIO PnP device arrival/removal.
class DeviceChangeWindow {
public:
    explicit DeviceChangeWindow(HANDLE wakeEvent);
    ~DeviceChangeWindow();

    DeviceChangeWindow(const DeviceChangeWindow&) = delete;
    DeviceChangeWindow& operator=(const DeviceChangeWindow&) = delete;

    bool Create(HINSTANCE hInstance);
    void Destroy();

private:
    static LRESULT CALLBACK WndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);

    HANDLE m_wakeEvent = nullptr;
    HWND m_hwnd = nullptr;
    HDEVNOTIFY m_devNotify = nullptr;
};

}  // namespace vm_auto
