#include "vm_auto/config.hpp"

#include "vm_auto/win_utils.hpp"

#include <windows.h>
#include <shlobj.h>

#include <algorithm>
#include <filesystem>
#include <sstream>

namespace vm_auto {
namespace {

int ClampInt(int v, int lo, int hi) {
    return std::max(lo, std::min(v, hi));
}

bool ParseBool(std::wstring_view val, bool fallback) {
    std::wstring low = ToLowerWide(TrimWide(val));
    if (low == L"1" || low == L"true" || low == L"yes" || low == L"on") {
        return true;
    }
    if (low == L"0" || low == L"false" || low == L"no" || low == L"off") {
        return false;
    }
    return fallback;
}

int ParseInt(std::wstring_view val, int fallback) {
    std::wstring s = TrimWide(val);
    if (s.empty()) {
        return fallback;
    }
    wchar_t* end = nullptr;
    long parsed = wcstol(s.c_str(), &end, 10);
    if (end == s.c_str() || *end != L'\0') {
        return fallback;
    }
    return static_cast<int>(parsed);
}

}  // namespace

std::wstring ConfigStore::DefaultConfigPath() {
    PWSTR appData = nullptr;
    std::wstring base;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_RoamingAppData, 0, nullptr, &appData)) && appData) {
        base = appData;
        CoTaskMemFree(appData);
    } else {
        wchar_t tempBuf[MAX_PATH]{};
        GetTempPathW(MAX_PATH, tempBuf);
        base = tempBuf;
    }
    std::filesystem::path dir =
        std::filesystem::path(base) / L"VoicemeeterAutoOutputSelect";
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    return (dir / L"config.ini").wstring();
}

AppConfig ConfigStore::ParseIni(const std::wstring& content) {
    AppConfig cfg;
    std::wistringstream stream(content);
    std::wstring line;
    while (std::getline(stream, line)) {
        if (!line.empty() && line.back() == L'\r') {
            line.pop_back();
        }
        std::wstring trimmed = TrimWide(line);
        if (trimmed.empty() || trimmed[0] == L';' || trimmed[0] == L'#' || trimmed[0] == L'[') {
            continue;
        }
        size_t eq = trimmed.find(L'=');
        if (eq == std::wstring::npos) {
            continue;
        }
        std::wstring key = ToLowerWide(TrimWide(trimmed.substr(0, eq)));
        std::wstring val = TrimWide(trimmed.substr(eq + 1));

        if (key == L"debouncems") {
            cfg.debounceMs = ClampInt(ParseInt(val, cfg.debounceMs), 250, 15000);
        } else if (key == L"cleardelayms") {
            cfg.clearDelayMs = ClampInt(ParseInt(val, cfg.clearDelayMs), 50, 2000);
        } else if (key == L"buscooldownms") {
            cfg.busCooldownMs = ClampInt(ParseInt(val, cfg.busCooldownMs), 500, 30000);
        } else if (key == L"maxretryattempts") {
            cfg.maxRetryAttempts = ClampInt(ParseInt(val, cfg.maxRetryAttempts), 1, 10);
        } else if (key == L"retryintervalms") {
            cfg.retryIntervalMs = ClampInt(ParseInt(val, cfg.retryIntervalMs), 500, 15000);
        } else if (key == L"allowwdm") {
            cfg.allowWdm = ParseBool(val, cfg.allowWdm);
        } else if (key == L"allowks") {
            cfg.allowKs = ParseBool(val, cfg.allowKs);
        } else if (key == L"allowmme") {
            cfg.allowMme = ParseBool(val, cfg.allowMme);
        } else if (key == L"allowasio") {
            cfg.allowAsio = ParseBool(val, cfg.allowAsio);
        } else if (key == L"checkwdmaudiosession") {
            cfg.checkWdmAudioSession = ParseBool(val, cfg.checkWdmAudioSession);
        } else if (key == L"respectmanualchanges") {
            cfg.respectManualChanges = ParseBool(val, cfg.respectManualChanges);
        } else if (key == L"reconnectonstartup") {
            cfg.reconnectOnStartup = ParseBool(val, cfg.reconnectOnStartup);
        } else if (key == L"toastnotifications") {
            cfg.toastNotifications = ParseBool(val, cfg.toastNotifications);
        } else if (key == L"startwithwindows") {
            cfg.startWithWindows = ParseBool(val, cfg.startWithWindows);
        } else if (key == L"paused") {
            cfg.paused = ParseBool(val, cfg.paused);
        } else if (key == L"verboselogging") {
            cfg.verboseLogging = ParseBool(val, cfg.verboseLogging);
        }
    }
    return cfg;
}

std::wstring ConfigStore::SerializeIni(const AppConfig& cfg) {
    std::wostringstream out;
    out << L"; Voicemeeter Auto Output Select configuration\r\n"
        << L"[Timing]\r\n"
        << L"DebounceMs=" << cfg.debounceMs << L"\r\n"
        << L"ClearDelayMs=" << cfg.clearDelayMs << L"\r\n"
        << L"BusCooldownMs=" << cfg.busCooldownMs << L"\r\n"
        << L"MaxRetryAttempts=" << cfg.maxRetryAttempts << L"\r\n"
        << L"RetryIntervalMs=" << cfg.retryIntervalMs << L"\r\n"
        << L"\r\n[Drivers]\r\n"
        << L"AllowWDM=" << (cfg.allowWdm ? 1 : 0) << L"\r\n"
        << L"AllowKS=" << (cfg.allowKs ? 1 : 0) << L"\r\n"
        << L"AllowMME=" << (cfg.allowMme ? 1 : 0) << L"\r\n"
        << L"AllowASIO=" << (cfg.allowAsio ? 1 : 0) << L"\r\n"
        << L"\r\n[Behavior]\r\n"
        << L"CheckWdmAudioSession=" << (cfg.checkWdmAudioSession ? 1 : 0) << L"\r\n"
        << L"RespectManualChanges=" << (cfg.respectManualChanges ? 1 : 0) << L"\r\n"
        << L"ReconnectOnStartup=" << (cfg.reconnectOnStartup ? 1 : 0) << L"\r\n"
        << L"ToastNotifications=" << (cfg.toastNotifications ? 1 : 0) << L"\r\n"
        << L"StartWithWindows=" << (cfg.startWithWindows ? 1 : 0) << L"\r\n"
        << L"Paused=" << (cfg.paused ? 1 : 0) << L"\r\n"
        << L"VerboseLogging=" << (cfg.verboseLogging ? 1 : 0) << L"\r\n";
    return out.str();
}

AppConfig ConfigStore::Load(const std::wstring& path) {
    HANDLE hFile = CreateFileW(
        path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
        FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hFile == INVALID_HANDLE_VALUE) {
        return AppConfig{};
    }

    LARGE_INTEGER size{};
    std::string raw;
    if (GetFileSizeEx(hFile, &size) && size.QuadPart > 0 && size.QuadPart < 1024 * 1024) {
        raw.resize(static_cast<size_t>(size.QuadPart));
        DWORD bytesRead = 0;
        if (!ReadFile(hFile, raw.data(), static_cast<DWORD>(raw.size()), &bytesRead, nullptr)) {
            raw.clear();
        } else {
            raw.resize(bytesRead);
        }
    }
    CloseHandle(hFile);
    if (raw.empty()) {
        return AppConfig{};
    }
    return ParseIni(Utf8ToWide(raw));
}

bool ConfigStore::Save(const std::wstring& path, const AppConfig& cfg) {
    std::error_code ec;
    std::filesystem::create_directories(std::filesystem::path(path).parent_path(), ec);

    std::string utf8 = WideToUtf8(SerializeIni(cfg));
    std::wstring tmpPath = path + L".tmp";
    HANDLE hFile = CreateFileW(
        tmpPath.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hFile == INVALID_HANDLE_VALUE) {
        return false;
    }

    DWORD written = 0;
    bool ok = WriteFile(hFile, utf8.data(), static_cast<DWORD>(utf8.size()), &written, nullptr) &&
              written == utf8.size();
    FlushFileBuffers(hFile);
    CloseHandle(hFile);
    if (!ok) {
        DeleteFileW(tmpPath.c_str());
        return false;
    }
    return MoveFileExW(tmpPath.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != FALSE;
}

}  // namespace vm_auto
