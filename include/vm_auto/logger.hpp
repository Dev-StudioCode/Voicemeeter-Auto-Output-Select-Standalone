#pragma once

#include <string>
#include <string_view>

namespace vm_auto {

enum class LogLevel {
    Debug = 0,
    Info = 1,
    Warn = 2,
    Error = 3,
};

class Logger {
public:
    static void Init(const std::wstring& logFilePath, bool attachConsole = true);
    static void SetVerbose(bool verbose);
    static bool IsVerbose();
    static std::wstring GetLogFilePath();
    static void Log(LogLevel level, std::wstring_view message);
    static void Logf(LogLevel level, const wchar_t* fmt, ...);
};

std::wstring DefaultLogFilePath();

}  // namespace vm_auto
