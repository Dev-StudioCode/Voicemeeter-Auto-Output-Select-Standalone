#pragma once

#include <string>

namespace vm_auto {

struct AppConfig {
    int debounceMs = 1500;
    int clearDelayMs = 200;
    int busCooldownMs = 3000;
    int maxRetryAttempts = 3;
    int retryIntervalMs = 2000;

    bool allowWdm = true;
    bool allowKs = true;
    bool allowMme = true;
    bool allowAsio = false;

    bool checkWdmAudioSession = true;
    bool respectManualChanges = true;
    bool reconnectOnStartup = true;
    bool toastNotifications = true;
    bool startWithWindows = false;
    bool paused = false;
    bool verboseLogging = false;
};

class ConfigStore {
public:
    static std::wstring DefaultConfigPath();
    static AppConfig Load(const std::wstring& path);
    static bool Save(const std::wstring& path, const AppConfig& cfg);
    static AppConfig ParseIni(const std::wstring& content);
    static std::wstring SerializeIni(const AppConfig& cfg);
};

}  // namespace vm_auto
