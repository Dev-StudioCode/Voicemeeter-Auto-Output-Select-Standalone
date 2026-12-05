#include "vm_auto/logger.hpp"

#include <windows.h>
#include <shlobj.h>

#include <atomic>
#include <cstdarg>
#include <cstdio>
#include <filesystem>
#include <mutex>

namespace vm_auto {
namespace {

constexpr ULONGLONG kMaxLogBytes = 512ULL * 1024ULL;

std::mutex g_logMutex;
std::wstring g_logPath;
std::atomic<bool> g_verbose{false};
std::atomic<bool> g_hasConsole{false};

const wchar_t* LevelTag(LogLevel level) {
    switch (level) {
    case LogLevel::Debug:
        return L"DEBUG";
    case LogLevel::Info:
        return L"INFO ";
    case LogLevel::Warn:
        return L"WARN ";
    case LogLevel::Error:
        return L"ERROR";
    }
    return L"INFO ";
}

void RotateIfNeededLocked() {
    if (g_logPath.empty()) {
        return;
    }
    std::error_code ec;
    auto size = std::filesystem::file_size(g_logPath, ec);
    if (!ec && size >= kMaxLogBytes) {
        std::wstring backup = g_logPath + L".1";
        std::filesystem::remove(backup, ec);
        std::filesystem::rename(g_logPath, backup, ec);
    }
}

void AppendLineLocked(const std::wstring& line) {
    if (g_hasConsole.load(std::memory_order_relaxed)) {
        HANDLE hOut = GetStdHandle(STD_OUTPUT_HANDLE);
        if (hOut && hOut != INVALID_HANDLE_VALUE) {
            DWORD written = 0;
            WriteConsoleW(hOut, line.c_str(), static_cast<DWORD>(line.size()), &written, nullptr);
        }
    }

    if (g_logPath.empty()) {
        return;
    }

    RotateIfNeededLocked();

    HANDLE hFile = CreateFileW(
        g_logPath.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
        OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hFile == INVALID_HANDLE_VALUE) {
        return;
    }

    int utf8Len = WideCharToMultiByte(
        CP_UTF8, 0, line.c_str(), static_cast<int>(line.size()), nullptr, 0, nullptr, nullptr);
    if (utf8Len > 0) {
        std::string utf8(static_cast<size_t>(utf8Len), '\0');
        WideCharToMultiByte(
            CP_UTF8, 0, line.c_str(), static_cast<int>(line.size()), utf8.data(), utf8Len, nullptr,
            nullptr);
        DWORD written = 0;
        WriteFile(hFile, utf8.data(), static_cast<DWORD>(utf8.size()), &written, nullptr);
    }
    CloseHandle(hFile);
}

}  // namespace

std::wstring DefaultLogFilePath() {
    PWSTR localAppData = nullptr;
    std::wstring base;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &localAppData)) &&
        localAppData) {
        base = localAppData;
        CoTaskMemFree(localAppData);
    } else {
        wchar_t tempBuf[MAX_PATH]{};
        GetTempPathW(MAX_PATH, tempBuf);
        base = tempBuf;
    }
    std::filesystem::path dir =
        std::filesystem::path(base) / L"VoicemeeterAutoOutputSelect" / L"logs";
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    return (dir / L"app.log").wstring();
}

void Logger::Init(const std::wstring& logFilePath, bool attachConsole) {
    if (attachConsole && AttachConsole(ATTACH_PARENT_PROCESS)) {
        g_hasConsole.store(true, std::memory_order_relaxed);
    }
    std::lock_guard<std::mutex> lock(g_logMutex);
    g_logPath = logFilePath;
    if (!g_logPath.empty()) {
        std::error_code ec;
        std::filesystem::create_directories(std::filesystem::path(g_logPath).parent_path(), ec);
    }
}

void Logger::SetVerbose(bool verbose) {
    g_verbose.store(verbose, std::memory_order_relaxed);
}

bool Logger::IsVerbose() {
    return g_verbose.load(std::memory_order_relaxed);
}

std::wstring Logger::GetLogFilePath() {
    std::lock_guard<std::mutex> lock(g_logMutex);
    return g_logPath;
}

void Logger::Log(LogLevel level, std::wstring_view message) {
    if (level == LogLevel::Debug && !g_verbose.load(std::memory_order_relaxed)) {
        return;
    }

    SYSTEMTIME st{};
    GetLocalTime(&st);
    wchar_t prefix[64]{};
    swprintf(
        prefix, 64, L"[%04u-%02u-%02u %02u:%02u:%02u.%03u] [%ls] ", st.wYear, st.wMonth, st.wDay,
        st.wHour, st.wMinute, st.wSecond, st.wMilliseconds, LevelTag(level));

    std::wstring line = prefix;
    line.append(message);
    line.append(L"\r\n");

    std::lock_guard<std::mutex> lock(g_logMutex);
    AppendLineLocked(line);
}

void Logger::Logf(LogLevel level, const wchar_t* fmt, ...) {
    if (level == LogLevel::Debug && !g_verbose.load(std::memory_order_relaxed)) {
        return;
    }

    wchar_t buf[1024]{};
    va_list args;
    va_start(args, fmt);
    _vsnwprintf(buf, 1023, fmt, args);
    va_end(args);
    buf[1023] = L'\0';
    Log(level, buf);
}

}  // namespace vm_auto
