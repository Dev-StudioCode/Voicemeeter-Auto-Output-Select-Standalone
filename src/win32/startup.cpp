#include "vm_auto/startup.hpp"

#include "vm_auto/logger.hpp"

#include <windows.h>

namespace vm_auto {
namespace {

constexpr const wchar_t* kRunSubkey = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";

}  // namespace

std::wstring StartupManager::CurrentExecutablePath() {
    std::wstring buf(MAX_PATH, L'\0');
    for (;;) {
        DWORD len = GetModuleFileNameW(nullptr, buf.data(), static_cast<DWORD>(buf.size()));
        if (len == 0) {
            return {};
        }
        if (len < buf.size() - 1) {
            buf.resize(len);
            return buf;
        }
        buf.resize(buf.size() * 2);
    }
}

bool StartupManager::IsEnabled(const wchar_t* valueName) {
    HKEY hKey = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kRunSubkey, 0, KEY_READ, &hKey) != ERROR_SUCCESS) {
        return false;
    }
    DWORD type = 0;
    DWORD size = 0;
    LSTATUS rc = RegQueryValueExW(hKey, valueName, nullptr, &type, nullptr, &size);
    RegCloseKey(hKey);
    return rc == ERROR_SUCCESS && (type == REG_SZ || type == REG_EXPAND_SZ) && size > sizeof(wchar_t);
}

bool StartupManager::SetEnabled(
    bool enabled, const wchar_t* valueName, const std::wstring& exePath) {
    HKEY hKey = nullptr;
    LSTATUS rc = RegCreateKeyExW(
        HKEY_CURRENT_USER, kRunSubkey, 0, nullptr, REG_OPTION_NON_VOLATILE, KEY_SET_VALUE,
        nullptr, &hKey, nullptr);
    if (rc != ERROR_SUCCESS) {
        Logger::Logf(LogLevel::Error, L"Failed to open HKCU Run key (rc=%ld)", rc);
        return false;
    }

    if (!enabled) {
        rc = RegDeleteValueW(hKey, valueName);
        RegCloseKey(hKey);
        return rc == ERROR_SUCCESS || rc == ERROR_FILE_NOT_FOUND;
    }

    std::wstring target = exePath.empty() ? CurrentExecutablePath() : exePath;
    if (target.empty()) {
        RegCloseKey(hKey);
        return false;
    }

    std::wstring quoted = L"\"" + target + L"\"";
    DWORD bytes = static_cast<DWORD>((quoted.size() + 1) * sizeof(wchar_t));
    rc = RegSetValueExW(
        hKey, valueName, 0, REG_SZ, reinterpret_cast<const BYTE*>(quoted.c_str()), bytes);
    RegCloseKey(hKey);
    if (rc != ERROR_SUCCESS) {
        Logger::Logf(LogLevel::Error, L"Failed to write HKCU Run key (rc=%ld)", rc);
        return false;
    }
    return true;
}

}  // namespace vm_auto
