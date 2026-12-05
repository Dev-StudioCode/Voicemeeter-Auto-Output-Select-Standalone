#include "vm_auto/win_utils.hpp"

#include <cwctype>

namespace vm_auto {

ComInitScope::ComInitScope(DWORD coInit) {
    HRESULT hr = CoInitializeEx(nullptr, coInit);
    if (hr == S_OK || hr == S_FALSE) {
        m_shouldUninit = true;
        m_ok = true;
    } else if (hr == RPC_E_CHANGED_MODE) {
        m_ok = true;
    }
}

ComInitScope::~ComInitScope() {
    if (m_shouldUninit) {
        CoUninitialize();
    }
}

SingleInstanceLock::SingleInstanceLock(const wchar_t* mutexName) {
    m_mutex = CreateMutexW(nullptr, TRUE, mutexName);
    if (m_mutex && GetLastError() != ERROR_ALREADY_EXISTS) {
        m_acquired = true;
    }
}

SingleInstanceLock::~SingleInstanceLock() {
    if (m_mutex) {
        if (m_acquired) {
            ReleaseMutex(m_mutex);
        }
        CloseHandle(m_mutex);
    }
}

bool EnableEcoMode() {
    PROCESS_POWER_THROTTLING_STATE state{};
    state.Version = PROCESS_POWER_THROTTLING_CURRENT_VERSION;
    state.ControlMask = PROCESS_POWER_THROTTLING_EXECUTION_SPEED;
    state.StateMask = PROCESS_POWER_THROTTLING_EXECUTION_SPEED;
    return SetProcessInformation(
               GetCurrentProcess(), ProcessPowerThrottling, &state, sizeof(state)) != FALSE;
}

std::wstring TrimWide(std::wstring_view text) {
    size_t start = 0;
    while (start < text.size() && std::iswspace(text[start])) {
        ++start;
    }
    size_t end = text.size();
    while (end > start && std::iswspace(text[end - 1])) {
        --end;
    }
    return std::wstring(text.substr(start, end - start));
}

std::wstring ToLowerWide(std::wstring_view text) {
    std::wstring out;
    out.reserve(text.size());
    for (wchar_t ch : text) {
        out.push_back(static_cast<wchar_t>(std::towlower(ch)));
    }
    return out;
}

bool EqualsIgnoreCase(std::wstring_view a, std::wstring_view b) {
    if (a.size() != b.size()) {
        return false;
    }
    for (size_t i = 0; i < a.size(); ++i) {
        if (std::towlower(a[i]) != std::towlower(b[i])) {
            return false;
        }
    }
    return true;
}

bool ContainsIgnoreCase(std::wstring_view haystack, std::wstring_view needle) {
    if (needle.empty()) {
        return true;
    }
    return ToLowerWide(haystack).find(ToLowerWide(needle)) != std::wstring::npos;
}

std::wstring NormalizeDeviceName(std::wstring_view name) {
    std::wstring trimmed = TrimWide(name);
    std::wstring out;
    out.reserve(trimmed.size());
    bool prevSpace = false;
    for (wchar_t ch : trimmed) {
        if (std::iswspace(ch)) {
            if (!prevSpace) {
                out.push_back(L' ');
                prevSpace = true;
            }
        } else {
            out.push_back(static_cast<wchar_t>(std::towlower(ch)));
            prevSpace = false;
        }
    }
    return out;
}

std::wstring Utf8ToWide(std::string_view utf8) {
    if (utf8.empty()) {
        return {};
    }
    int needed = MultiByteToWideChar(
        CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), nullptr, 0);
    if (needed <= 0) {
        return {};
    }
    std::wstring out(static_cast<size_t>(needed), L'\0');
    MultiByteToWideChar(
        CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), out.data(), needed);
    return out;
}

std::string WideToUtf8(std::wstring_view wide) {
    if (wide.empty()) {
        return {};
    }
    int needed = WideCharToMultiByte(
        CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), nullptr, 0, nullptr, nullptr);
    if (needed <= 0) {
        return {};
    }
    std::string out(static_cast<size_t>(needed), '\0');
    WideCharToMultiByte(
        CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), out.data(), needed, nullptr,
        nullptr);
    return out;
}

}  // namespace vm_auto
