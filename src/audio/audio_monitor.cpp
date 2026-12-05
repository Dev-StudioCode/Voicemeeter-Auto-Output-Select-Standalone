#include "vm_auto/audio_monitor.hpp"

#include "vm_auto/logger.hpp"
#include "vm_auto/win_utils.hpp"

#include <mmdeviceapi.h>
#include <audiopolicy.h>
#include <initguid.h>
#include <propkeydef.h>
#include <functiondiscoverykeys_devpkey.h>
#include <propsys.h>
#include <tlhelp32.h>

#include <mutex>

namespace vm_auto {
namespace {

std::unordered_set<DWORD> GetVoicemeeterProcessIds() {
    std::unordered_set<DWORD> pids;
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) {
        return pids;
    }

    PROCESSENTRY32W pe{};
    pe.dwSize = sizeof(pe);
    if (Process32FirstW(snap, &pe)) {
        do {
            if (CoreAudioMonitor::IsVoicemeeterHostExe(pe.szExeFile)) {
                pids.insert(pe.th32ProcessID);
            }
        } while (Process32NextW(snap, &pe));
    }
    CloseHandle(snap);
    return pids;
}

}  // namespace

class CoreAudioMonitor::NotificationClient final : public IMMNotificationClient {
public:
    explicit NotificationClient(HANDLE wakeEvent) : m_refCount(1), m_wakeEvent(wakeEvent) {}

    ULONG STDMETHODCALLTYPE AddRef() override {
        return static_cast<ULONG>(InterlockedIncrement(&m_refCount));
    }

    ULONG STDMETHODCALLTYPE Release() override {
        ULONG ref = static_cast<ULONG>(InterlockedDecrement(&m_refCount));
        if (ref == 0) {
            delete this;
        }
        return ref;
    }

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppvObject) override {
        if (!ppvObject) {
            return E_POINTER;
        }
        if (riid == IID_IUnknown || riid == __uuidof(IMMNotificationClient)) {
            *ppvObject = static_cast<IMMNotificationClient*>(this);
            AddRef();
            return S_OK;
        }
        *ppvObject = nullptr;
        return E_NOINTERFACE;
    }

    HRESULT STDMETHODCALLTYPE OnDeviceStateChanged(LPCWSTR /*pwstrDeviceId*/, DWORD /*dwNewState*/) override {
        Signal();
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE OnDeviceAdded(LPCWSTR /*pwstrDeviceId*/) override {
        Signal();
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE OnDeviceRemoved(LPCWSTR /*pwstrDeviceId*/) override {
        Signal();
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE OnDefaultDeviceChanged(
        EDataFlow /*flow*/, ERole /*role*/, LPCWSTR /*pwstrDeviceId*/) override {
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE OnPropertyValueChanged(
        LPCWSTR /*pwstrDeviceId*/, const PROPERTYKEY /*key*/) override {
        return S_OK;
    }

private:
    ~NotificationClient() = default;

    void Signal() const {
        if (m_wakeEvent) {
            SetEvent(m_wakeEvent);
        }
    }

    volatile LONG m_refCount;
    HANDLE m_wakeEvent;
};

struct CoreAudioMonitor::Impl {
    std::mutex mutex;
    ComPtr<IMMDeviceEnumerator> enumerator;
    ComPtr<NotificationClient> client;
    bool registered = false;
};

CoreAudioMonitor::CoreAudioMonitor(HANDLE wakeEvent)
    : m_wakeEvent(wakeEvent), m_impl(new Impl()) {}

CoreAudioMonitor::~CoreAudioMonitor() {
    Stop();
    delete m_impl;
    m_impl = nullptr;
}

bool CoreAudioMonitor::IsVoicemeeterHostExe(const wchar_t* exeName) {
    if (!exeName || *exeName == L'\0') {
        return false;
    }
    static const wchar_t* kHostExes[] = {
        L"voicemeeter.exe",
        L"voicemeeter_x64.exe",
        L"voicemeeter_vmchroma.exe",
        L"voicemeeter_x64_vmchroma.exe",
        L"voicemeeterpro.exe",
        L"voicemeeterpro_x64.exe",
        L"voicemeeterpro_vmchroma.exe",
        L"voicemeeterpro_x64_vmchroma.exe",
        L"voicemeeter8.exe",
        L"voicemeeter8x64.exe",
        L"voicemeeter8_vmchroma.exe",
        L"voicemeeter8x64_vmchroma.exe",
    };
    for (const wchar_t* known : kHostExes) {
        if (EqualsIgnoreCase(exeName, known)) {
            return true;
        }
    }
    return false;
}

bool CoreAudioMonitor::Start() {
    std::lock_guard<std::mutex> lock(m_impl->mutex);
    if (m_impl->registered) {
        return true;
    }

    HRESULT hr = CoCreateInstance(
        __uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, __uuidof(IMMDeviceEnumerator),
        reinterpret_cast<void**>(m_impl->enumerator.Put()));
    if (FAILED(hr) || !m_impl->enumerator) {
        Logger::Logf(LogLevel::Error, L"Failed to create IMMDeviceEnumerator (hr=0x%08lX)", hr);
        return false;
    }

    m_impl->client.Reset(new NotificationClient(m_wakeEvent));
    hr = m_impl->enumerator->RegisterEndpointNotificationCallback(m_impl->client.Get());
    if (FAILED(hr)) {
        Logger::Logf(
            LogLevel::Error, L"RegisterEndpointNotificationCallback failed (hr=0x%08lX)", hr);
        m_impl->client.Reset();
        m_impl->enumerator.Reset();
        return false;
    }

    m_impl->registered = true;
    Logger::Log(LogLevel::Info, L"Core Audio endpoint notifications registered.");
    return true;
}

void CoreAudioMonitor::Stop() {
    std::lock_guard<std::mutex> lock(m_impl->mutex);
    if (m_impl->registered && m_impl->enumerator && m_impl->client) {
        m_impl->enumerator->UnregisterEndpointNotificationCallback(m_impl->client.Get());
    }
    m_impl->registered = false;
    m_impl->client.Reset();
    m_impl->enumerator.Reset();
}

CoreAudioSnapshot CoreAudioMonitor::InspectActiveEndpoints() {
    CoreAudioSnapshot snap;
    ComPtr<IMMDeviceEnumerator> enumerator;
    {
        std::lock_guard<std::mutex> lock(m_impl->mutex);
        enumerator = m_impl->enumerator;
    }
    if (!enumerator) {
        return snap;
    }

    std::unordered_set<DWORD> vmPids = GetVoicemeeterProcessIds();

    ComPtr<IMMDeviceCollection> collection;
    if (FAILED(enumerator->EnumAudioEndpoints(eRender, DEVICE_STATE_ACTIVE, collection.Put())) ||
        !collection) {
        return snap;
    }

    UINT count = 0;
    if (FAILED(collection->GetCount(&count))) {
        return snap;
    }

    for (UINT i = 0; i < count; ++i) {
        ComPtr<IMMDevice> device;
        if (FAILED(collection->Item(i, device.Put())) || !device) {
            continue;
        }

        std::wstring friendlyName;
        ComPtr<IPropertyStore> props;
        if (SUCCEEDED(device->OpenPropertyStore(STGM_READ, props.Put())) && props) {
            PROPVARIANT var;
            PropVariantInit(&var);
            if (SUCCEEDED(props->GetValue(PKEY_Device_FriendlyName, &var))) {
                if (var.vt == VT_LPWSTR && var.pwszVal) {
                    friendlyName = var.pwszVal;
                }
                PropVariantClear(&var);
            }
        }

        if (friendlyName.empty()) {
            continue;
        }

        std::wstring lowerName = ToLowerWide(friendlyName);
        snap.activeRenderNamesLower.insert(lowerName);

        if (vmPids.empty()) {
            continue;
        }

        ComPtr<IAudioSessionManager2> mgr;
        if (FAILED(device->Activate(
                __uuidof(IAudioSessionManager2), CLSCTX_ALL, nullptr,
                reinterpret_cast<void**>(mgr.Put()))) ||
            !mgr) {
            continue;
        }

        ComPtr<IAudioSessionEnumerator> sesEnum;
        if (FAILED(mgr->GetSessionEnumerator(sesEnum.Put())) || !sesEnum) {
            continue;
        }

        int sessionCount = 0;
        if (FAILED(sesEnum->GetCount(&sessionCount))) {
            continue;
        }

        for (int s = 0; s < sessionCount; ++s) {
            ComPtr<IAudioSessionControl> ctrl;
            if (FAILED(sesEnum->GetSession(s, ctrl.Put())) || !ctrl) {
                continue;
            }
            ComPtr<IAudioSessionControl2> ctrl2;
            if (SUCCEEDED(ctrl->QueryInterface(__uuidof(IAudioSessionControl2), reinterpret_cast<void**>(ctrl2.Put()))) &&
                ctrl2) {
                DWORD pid = 0;
                AudioSessionState state = AudioSessionStateInactive;
                if (SUCCEEDED(ctrl2->GetProcessId(&pid)) && SUCCEEDED(ctrl->GetState(&state)) &&
                    state == AudioSessionStateActive && vmPids.count(pid) > 0) {
                    snap.activeVmSessionNamesLower.insert(lowerName);
                    snap.anyActiveVmSession = true;
                    break;
                }
            }
        }
    }

    return snap;
}

}  // namespace vm_auto
