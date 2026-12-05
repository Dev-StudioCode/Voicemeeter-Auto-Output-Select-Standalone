#pragma once

#include <string>
#include <vector>

namespace vm_auto {

constexpr int kMaxPhysicalBuses = 5;

enum class DriverType : long {
    Unknown = 0,
    Mme = 1,
    Wdm = 3,
    Ks = 4,
    Asio = 5,
};

struct OutputDeviceEntry {
    DriverType type = DriverType::Unknown;
    std::wstring name;
};

struct BusAssignment {
    std::wstring deviceName;
    DriverType driverType = DriverType::Unknown;
};

const char* DriverTypeToParamSuffix(DriverType type);
const wchar_t* DriverTypeToLabel(DriverType type);
int PhysicalBusCountForVmType(long vmType);

class IVoicemeeterClient {
public:
    virtual ~IVoicemeeterClient() = default;

    virtual bool EnsureLoggedIn() = 0;
    virtual void Disconnect() = 0;
    virtual bool IsVoicemeeterRunning(int& outBusCount) = 0;
    virtual int IsParametersDirty() = 0;
    virtual bool ReadBusAssignment(int busIndex, BusAssignment& outAssignment) = 0;
    virtual std::vector<OutputDeviceEntry> EnumerateOutputDevices() = 0;
    virtual long SetBusDevice(int busIndex, DriverType type, const std::wstring& deviceName) = 0;
};

class VoicemeeterRemoteClient final : public IVoicemeeterClient {
public:
    VoicemeeterRemoteClient() = default;
    ~VoicemeeterRemoteClient() override;

    VoicemeeterRemoteClient(const VoicemeeterRemoteClient&) = delete;
    VoicemeeterRemoteClient& operator=(const VoicemeeterRemoteClient&) = delete;

    static bool FindVoicemeeterInstallDir(std::wstring& outDir);

    bool EnsureLoggedIn() override;
    void Disconnect() override;
    bool IsVoicemeeterRunning(int& outBusCount) override;
    int IsParametersDirty() override;
    bool ReadBusAssignment(int busIndex, BusAssignment& outAssignment) override;
    std::vector<OutputDeviceEntry> EnumerateOutputDevices() override;
    long SetBusDevice(int busIndex, DriverType type, const std::wstring& deviceName) override;

private:
    struct ApiTable;
    ApiTable* m_api = nullptr;
};

}  // namespace vm_auto
