#pragma once

#include "vm_auto/config.hpp"

#include <windows.h>

namespace vm_auto {

// Displays modal Win32 settings dialog. Returns true if the user saved changes.
bool ShowSettingsDialog(HINSTANCE hInstance, HWND parentHwnd, AppConfig& inOutConfig);

}  // namespace vm_auto
