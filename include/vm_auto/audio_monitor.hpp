#pragma once

#include <windows.h>

#include <string>
#include <unordered_set>

namespace vm_auto {

struct CoreAudioSnapshot {
    std::unordered_set<std::wstring> activeRenderNamesLower;
    std::unordered_set<std::wstring> activeVmSessionNamesLower;
    bool anyActiveVmSession = false;
};

class IAudioSnapshotProvider {
public:
    virtual ~IAudioSnapshotProvider() = default;
    virtual CoreAudioSnapshot InspectActiveEndpoints() = 0;
};

class CoreAudioMonitor final : public IAudioSnapshotProvider {
public:
    explicit CoreAudioMonitor(HANDLE wakeEvent);
    ~CoreAudioMonitor() override;

    CoreAudioMonitor(const CoreAudioMonitor&) = delete;
    CoreAudioMonitor& operator=(const CoreAudioMonitor&) = delete;

    bool Start();
    void Stop();

    CoreAudioSnapshot InspectActiveEndpoints() override;
    static bool IsVoicemeeterHostExe(const wchar_t* exeName);

private:
    class NotificationClient;
    HANDLE m_wakeEvent = nullptr;
    struct Impl;
    Impl* m_impl = nullptr;
};

}  // namespace vm_auto
