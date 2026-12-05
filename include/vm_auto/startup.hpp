#pragma once

#include <string>

namespace vm_auto {

class StartupManager {
public:
    static bool IsEnabled(const wchar_t* valueName = L"VoicemeeterAutoOutputSelect");
    static bool SetEnabled(
        bool enabled,
        const wchar_t* valueName = L"VoicemeeterAutoOutputSelect",
        const std::wstring& exePath = {});
    static std::wstring CurrentExecutablePath();
};

}  // namespace vm_auto
