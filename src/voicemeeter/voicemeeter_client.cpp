#include "vm_auto/voicemeeter_client.hpp"

#include "vm_auto/logger.hpp"

#include <windows.h>

#include <cmath>
#include <cstdio>

namespace vm_auto {
namespace {

using VBVMR_Login_t = long(WINAPI*)();
using VBVMR_Logout_t = long(WINAPI*)();
using VBVMR_GetVoicemeeterType_t = long(WINAPI*)(long* pType);
using VBVMR_IsParametersDirty_t = long(WINAPI*)();
using VBVMR_GetParameterFloat_t = long(WINAPI*)(const char* szParamName, float* pValue);
using VBVMR_GetParameterStringW_t = long(WINAPI*)(const char* szParamName, WCHAR* wszString);
using VBVMR_SetParameterStringW_t = long(WINAPI*)(const char* szParamName, const WCHAR* wszString);
using VBVMR_Output_GetDeviceNumber_t = long(WINAPI*)();
using VBVMR_Output_GetDeviceDescW_t =
    long(WINAPI*)(long zindex, long* nType, WCHAR* wszDeviceName, WCHAR* wszHardwareId);

bool QueryInstallDirFromUninstallKey(HKEY rootKey, const wchar_t* subkey, std::wstring& outDir) {
    HKEY hKey = nullptr;
    if (RegOpenKeyExW(rootKey, subkey, 0, KEY_READ, &hKey) != ERROR_SUCCESS) {
        return false;
    }
    wchar_t buf[MAX_PATH * 2]{};
    DWORD size = sizeof(buf);
    DWORD type = 0;
    LSTATUS rc = RegQueryValueExW(
        hKey, L"UninstallString", nullptr, &type, reinterpret_cast<BYTE*>(buf), &size);
    RegCloseKey(hKey);
    if (rc != ERROR_SUCCESS || (type != REG_SZ && type != REG_EXPAND_SZ)) {
        return false;
    }

    std::wstring path = buf;
    if (!path.empty() && path.front() == L'"') {
        size_t closeQuote = path.find(L'"', 1);
        if (closeQuote != std::wstring::npos) {
            path = path.substr(1, closeQuote - 1);
        }
    }
    size_t slash = path.find_last_of(L"\\/");
    if (slash == std::wstring::npos) {
        return false;
    }
    outDir = path.substr(0, slash);
    DWORD attrs = GetFileAttributesW(outDir.c_str());
    return attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY);
}

DriverType ParseDriverType(long raw) {
    switch (raw) {
    case 1:
        return DriverType::Mme;
    case 3:
        return DriverType::Wdm;
    case 4:
        return DriverType::Ks;
    case 5:
        return DriverType::Asio;
    default:
        return DriverType::Unknown;
    }
}

}  // namespace

struct VoicemeeterRemoteClient::ApiTable {
    HMODULE module = nullptr;
    VBVMR_Login_t Login = nullptr;
    VBVMR_Logout_t Logout = nullptr;
    VBVMR_GetVoicemeeterType_t GetVoicemeeterType = nullptr;
    VBVMR_IsParametersDirty_t IsParametersDirty = nullptr;
    VBVMR_GetParameterFloat_t GetParameterFloat = nullptr;
    VBVMR_GetParameterStringW_t GetParameterStringW = nullptr;
    VBVMR_SetParameterStringW_t SetParameterStringW = nullptr;
    VBVMR_Output_GetDeviceNumber_t OutputGetDeviceNumber = nullptr;
    VBVMR_Output_GetDeviceDescW_t OutputGetDeviceDescW = nullptr;
    bool loggedIn = false;
};

const char* DriverTypeToParamSuffix(DriverType type) {
    switch (type) {
    case DriverType::Mme:
        return "mme";
    case DriverType::Wdm:
        return "wdm";
    case DriverType::Ks:
        return "ks";
    case DriverType::Asio:
        return "asio";
    default:
        return nullptr;
    }
}

const wchar_t* DriverTypeToLabel(DriverType type) {
    switch (type) {
    case DriverType::Mme:
        return L"MME";
    case DriverType::Wdm:
        return L"WDM";
    case DriverType::Ks:
        return L"KS";
    case DriverType::Asio:
        return L"ASIO";
    default:
        return L"Unknown";
    }
}

int PhysicalBusCountForVmType(long vmType) {
    switch (vmType) {
    case 1:
        return 2;  // Standard (A1, A2)
    case 2:
        return 3;  // Banana (A1..A3)
    case 3:
        return 5;  // Potato (A1..A5)
    default:
        return 0;
    }
}

VoicemeeterRemoteClient::~VoicemeeterRemoteClient() {
    Disconnect();
}

bool VoicemeeterRemoteClient::FindVoicemeeterInstallDir(std::wstring& outDir) {
    static const wchar_t* kUninstallKeys[] = {
        L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\VB:Voicemeeter {17359A74-1236-5467}",
        L"SOFTWARE\\WOW6432Node\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\VB:Voicemeeter {17359A74-1236-5467}",
    };
    for (const wchar_t* key : kUninstallKeys) {
        if (QueryInstallDirFromUninstallKey(HKEY_LOCAL_MACHINE, key, outDir)) {
            return true;
        }
    }

    static const wchar_t* kFallbackDirs[] = {
        L"C:\\Program Files (x86)\\VB\\Voicemeeter",
        L"C:\\Program Files\\VB\\Voicemeeter",
    };
    for (const wchar_t* dir : kFallbackDirs) {
        DWORD attrs = GetFileAttributesW(dir);
        if (attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY)) {
            outDir = dir;
            return true;
        }
    }
    return false;
}

bool VoicemeeterRemoteClient::EnsureLoggedIn() {
    if (m_api && m_api->loggedIn) {
        return true;
    }

    std::wstring vmDir;
    if (!FindVoicemeeterInstallDir(vmDir)) {
        return false;
    }

    std::wstring dllPath = vmDir;
    if constexpr (sizeof(void*) == 8) {
        dllPath += L"\\VoicemeeterRemote64.dll";
    } else {
        dllPath += L"\\VoicemeeterRemote.dll";
    }

    HMODULE mod = LoadLibraryW(dllPath.c_str());
    if (!mod) {
        Logger::Logf(
            LogLevel::Warn, L"Failed to load %ls (err=%lu)", dllPath.c_str(), GetLastError());
        return false;
    }

    auto* api = new ApiTable();
    api->module = mod;
    api->Login = reinterpret_cast<VBVMR_Login_t>(GetProcAddress(mod, "VBVMR_Login"));
    api->Logout = reinterpret_cast<VBVMR_Logout_t>(GetProcAddress(mod, "VBVMR_Logout"));
    api->GetVoicemeeterType =
        reinterpret_cast<VBVMR_GetVoicemeeterType_t>(GetProcAddress(mod, "VBVMR_GetVoicemeeterType"));
    api->IsParametersDirty =
        reinterpret_cast<VBVMR_IsParametersDirty_t>(GetProcAddress(mod, "VBVMR_IsParametersDirty"));
    api->GetParameterFloat =
        reinterpret_cast<VBVMR_GetParameterFloat_t>(GetProcAddress(mod, "VBVMR_GetParameterFloat"));
    api->GetParameterStringW = reinterpret_cast<VBVMR_GetParameterStringW_t>(
        GetProcAddress(mod, "VBVMR_GetParameterStringW"));
    api->SetParameterStringW = reinterpret_cast<VBVMR_SetParameterStringW_t>(
        GetProcAddress(mod, "VBVMR_SetParameterStringW"));
    api->OutputGetDeviceNumber = reinterpret_cast<VBVMR_Output_GetDeviceNumber_t>(
        GetProcAddress(mod, "VBVMR_Output_GetDeviceNumber"));
    api->OutputGetDeviceDescW = reinterpret_cast<VBVMR_Output_GetDeviceDescW_t>(
        GetProcAddress(mod, "VBVMR_Output_GetDeviceDescW"));

    if (!api->Login || !api->Logout || !api->GetVoicemeeterType || !api->IsParametersDirty ||
        !api->GetParameterFloat || !api->GetParameterStringW || !api->SetParameterStringW ||
        !api->OutputGetDeviceNumber || !api->OutputGetDeviceDescW) {
        Logger::Logf(LogLevel::Error, L"Missing expected VBVMR exports in %ls", dllPath.c_str());
        FreeLibrary(mod);
        delete api;
        return false;
    }

    long loginRc = api->Login();
    if (loginRc < 0) {
        Logger::Logf(LogLevel::Warn, L"VBVMR_Login failed: rc=%ld", loginRc);
        FreeLibrary(mod);
        delete api;
        return false;
    }

    api->loggedIn = true;
    m_api = api;
    Logger::Logf(
        LogLevel::Info, L"Connected Voicemeeter Remote API (%ls, loginRc=%ld).", dllPath.c_str(),
        loginRc);
    return true;
}

void VoicemeeterRemoteClient::Disconnect() {
    if (!m_api) {
        return;
    }
    if (m_api->loggedIn && m_api->Logout) {
        m_api->Logout();
        m_api->loggedIn = false;
        Logger::Log(LogLevel::Info, L"Logged out from Voicemeeter Remote API.");
    }
    if (m_api->module) {
        FreeLibrary(m_api->module);
    }
    delete m_api;
    m_api = nullptr;
}

bool VoicemeeterRemoteClient::IsVoicemeeterRunning(int& outBusCount) {
    outBusCount = 0;
    if (!m_api || !m_api->loggedIn) {
        return false;
    }
    long vmType = 0;
    long rc = m_api->GetVoicemeeterType(&vmType);
    if (rc != 0) {
        return false;
    }
    outBusCount = PhysicalBusCountForVmType(vmType);
    return outBusCount > 0;
}

int VoicemeeterRemoteClient::IsParametersDirty() {
    if (!m_api || !m_api->loggedIn) {
        return -1;
    }
    return static_cast<int>(m_api->IsParametersDirty());
}

bool VoicemeeterRemoteClient::ReadBusAssignment(int busIndex, BusAssignment& outAssignment) {
    outAssignment = {};
    if (!m_api || !m_api->loggedIn || busIndex < 0 || busIndex >= kMaxPhysicalBuses) {
        return false;
    }

    char paramName[64]{};
    WCHAR nameBuf[512]{};
    snprintf(paramName, sizeof(paramName), "Bus[%d].device.name", busIndex);
    if (m_api->GetParameterStringW(paramName, nameBuf) != 0) {
        return false;
    }

    outAssignment.deviceName = nameBuf;
    if (outAssignment.deviceName == L"-") {
        outAssignment.deviceName.clear();
    }

    float rawType = 0.0f;
    snprintf(paramName, sizeof(paramName), "Bus[%d].device.type", busIndex);
    if (m_api->GetParameterFloat(paramName, &rawType) == 0) {
        outAssignment.driverType = ParseDriverType(static_cast<long>(std::lround(rawType)));
    }
    return true;
}

std::vector<OutputDeviceEntry> VoicemeeterRemoteClient::EnumerateOutputDevices() {
    std::vector<OutputDeviceEntry> devices;
    if (!m_api || !m_api->loggedIn) {
        return devices;
    }

    long count = m_api->OutputGetDeviceNumber();
    if (count <= 0) {
        return devices;
    }

    devices.reserve(static_cast<size_t>(count));
    for (long i = 0; i < count; ++i) {
        long devType = 0;
        WCHAR name[512]{};
        WCHAR hwId[512]{};
        if (m_api->OutputGetDeviceDescW(i, &devType, name, hwId) == 0 && name[0] != L'\0') {
            OutputDeviceEntry entry;
            entry.type = ParseDriverType(devType);
            entry.name = name;
            devices.push_back(std::move(entry));
        }
    }
    return devices;
}

long VoicemeeterRemoteClient::SetBusDevice(
    int busIndex, DriverType type, const std::wstring& deviceName) {
    if (!m_api || !m_api->loggedIn || busIndex < 0 || busIndex >= kMaxPhysicalBuses) {
        return -1;
    }
    const char* suffix = DriverTypeToParamSuffix(type);
    if (!suffix) {
        return -2;
    }

    char setParam[64]{};
    snprintf(setParam, sizeof(setParam), "Bus[%d].device.%s", busIndex, suffix);
    return m_api->SetParameterStringW(setParam, deviceName.c_str());
}

}  // namespace vm_auto
