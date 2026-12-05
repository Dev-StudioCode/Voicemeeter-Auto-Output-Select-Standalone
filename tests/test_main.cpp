#include "vm_auto/config.hpp"
#include "vm_auto/reconciler.hpp"
#include "vm_auto/voicemeeter_client.hpp"
#include "vm_auto/win_utils.hpp"

#include <array>
#include <cstdio>
#include <filesystem>
#include <string>
#include <vector>

namespace {

using namespace vm_auto;
using vm_auto::DriverType;

int g_failures = 0;

#define ASSERT_TRUE(expr)                                                                     \
    do {                                                                                      \
        if (!(expr)) {                                                                        \
            std::printf("FAIL (%s:%d): %s\n", __FILE__, __LINE__, #expr);                     \
            ++g_failures;                                                                     \
        }                                                                                     \
    } while (false)

#define ASSERT_EQ(a, b)                                                                       \
    do {                                                                                      \
        if (!((a) == (b))) {                                                                  \
            std::printf("FAIL (%s:%d): %s != %s\n", __FILE__, __LINE__, #a, #b);              \
            ++g_failures;                                                                     \
        }                                                                                     \
    } while (false)

struct SetCall {
    int busIndex = 0;
    DriverType type = DriverType::Unknown;
    std::wstring value;
};

class MockVoicemeeterClient final : public IVoicemeeterClient {
public:
    bool loggedIn = true;
    bool running = true;
    int busCount = 5;
    std::array<BusAssignment, kMaxPhysicalBuses> buses{};
    std::vector<OutputDeviceEntry> outputs;
    std::vector<SetCall> setCalls;
    long nextSetResult = 0;

    bool EnsureLoggedIn() override { return loggedIn; }
    void Disconnect() override { loggedIn = false; }

    bool IsVoicemeeterRunning(int& outBusCount) override {
        outBusCount = running ? busCount : 0;
        return running;
    }

    int IsParametersDirty() override { return 0; }

    bool ReadBusAssignment(int busIndex, BusAssignment& outAssignment) override {
        if (busIndex < 0 || busIndex >= busCount) {
            return false;
        }
        outAssignment = buses[busIndex];
        return true;
    }

    std::vector<OutputDeviceEntry> EnumerateOutputDevices() override { return outputs; }

    long SetBusDevice(int busIndex, DriverType type, const std::wstring& deviceName) override {
        setCalls.push_back({busIndex, type, deviceName});
        if (busIndex >= 0 && busIndex < busCount) {
            buses[busIndex].deviceName = deviceName;
            if (!deviceName.empty()) {
                buses[busIndex].driverType = type;
            }
        }
        return deviceName.empty() ? 0 : nextSetResult;
    }
};

class MockAudioSnapshotProvider final : public IAudioSnapshotProvider {
public:
    CoreAudioSnapshot snapshot;
    CoreAudioSnapshot InspectActiveEndpoints() override { return snapshot; }
};

void TestWinUtils() {
    ASSERT_TRUE(TrimWide(L"  hello \t\n") == L"hello");
    ASSERT_TRUE(EqualsIgnoreCase(L"Headphones (Realtek(R) Audio)", L"headphones (realtek(r) audio)"));
    ASSERT_TRUE(
        NormalizeDeviceName(L"  Headphones   (Realtek) ") == L"headphones (realtek)");
    std::wstring original = L"Speakers (USB-C DAC) \u266A";
    ASSERT_TRUE(Utf8ToWide(WideToUtf8(original)) == original);
}

void TestConfigRoundTripAndClamping() {
    std::wstring ini =
        L"; sample\n"
        L"[Timing]\n"
        L"DebounceMs = 999999\n"
        L"BusCooldownMs = 100\n"
        L"MaxRetryAttempts = 5\n"
        L"[Drivers]\n"
        L"AllowWDM = true\n"
        L"AllowASIO = yes\n"
        L"[Behavior]\n"
        L"ToastNotifications = off\n";

    AppConfig parsed = ConfigStore::ParseIni(ini);
    ASSERT_EQ(parsed.debounceMs, 15000);
    ASSERT_EQ(parsed.busCooldownMs, 500);
    ASSERT_EQ(parsed.maxRetryAttempts, 5);
    ASSERT_TRUE(parsed.allowWdm);
    ASSERT_TRUE(parsed.allowAsio);
    ASSERT_TRUE(!parsed.toastNotifications);

    std::filesystem::path tmpFile =
        std::filesystem::temp_directory_path() / L"vm_auto_unit_test_config.ini";
    ASSERT_TRUE(ConfigStore::Save(tmpFile.wstring(), parsed));
    AppConfig loaded = ConfigStore::Load(tmpFile.wstring());
    std::error_code ec;
    std::filesystem::remove(tmpFile, ec);

    ASSERT_EQ(loaded.debounceMs, 15000);
    ASSERT_EQ(loaded.busCooldownMs, 500);
    ASSERT_EQ(loaded.maxRetryAttempts, 5);
    ASSERT_TRUE(loaded.allowAsio);
    ASSERT_TRUE(!loaded.toastNotifications);
}

void TestDriverMetadataAndMatching() {
    ASSERT_EQ(PhysicalBusCountForVmType(1), 2);
    ASSERT_EQ(PhysicalBusCountForVmType(2), 3);
    ASSERT_EQ(PhysicalBusCountForVmType(3), 5);
    ASSERT_TRUE(std::string(DriverTypeToParamSuffix(DriverType::Wdm)) == "wdm");
    ASSERT_TRUE(std::wstring(DriverTypeToLabel(DriverType::Ks)) == L"KS");

    std::vector<OutputDeviceEntry> devs = {
        {DriverType::Mme, L"Headphones (Realtek)"},
        {DriverType::Wdm, L"Headphones (Realtek)"},
    };
    ASSERT_EQ(Reconciler::InferDriverType(devs, L"headphones (realtek)"), DriverType::Wdm);

    std::wstring exact;
    ASSERT_TRUE(Reconciler::FindDeviceInOutputList(
        devs, L"HEADPHONES (REALTEK)", DriverType::Wdm, &exact));
    ASSERT_TRUE(exact == L"Headphones (Realtek)");
}

void TestDisconnectAndReconnectWorkflow() {
    MockVoicemeeterClient vm;
    MockAudioSnapshotProvider audio;
    Reconciler reconciler(vm, audio);

    AppConfig cfg;
    cfg.debounceMs = 1000;
    cfg.clearDelayMs = 10;

    vm.buses[0] = {L"Speakers (Focusrite)", DriverType::Ks};
    vm.outputs = {{DriverType::Ks, L"Speakers (Focusrite)"}};
    auto sleepOk = [](int) { return true; };

    std::vector<ReconcilerEventType> events;
    reconciler.SetEventCallback([&](const ReconcilerEvent& ev) { events.push_back(ev.type); });

    // 1. Initial healthy observation
    reconciler.Step(1000, cfg, false, sleepOk);
    ASSERT_EQ(vm.setCalls.size(), size_t(0));

    // 2. Device unplugged
    vm.outputs.clear();
    reconciler.Step(2000, cfg, false, sleepOk);
    ASSERT_EQ(events.size(), size_t(1));
    ASSERT_EQ(events[0], ReconcilerEventType::DeviceDisconnected);
    ASSERT_EQ(reconciler.Snapshot(false).activeIssueCount, 1);

    // 3. Device plugged back in -> enters debounce window, does not reconnect immediately
    vm.outputs = {{DriverType::Ks, L"Speakers (Focusrite)"}};
    reconciler.Step(3000, cfg, false, sleepOk);
    ASSERT_EQ(vm.setCalls.size(), size_t(0));

    // 4. After debounce settles -> clears and re-selects only bus A1
    reconciler.Step(4100, cfg, false, sleepOk);
    ASSERT_EQ(vm.setCalls.size(), size_t(2));
    ASSERT_EQ(vm.setCalls[0].busIndex, 0);
    ASSERT_TRUE(vm.setCalls[0].value.empty());
    ASSERT_EQ(vm.setCalls[1].busIndex, 0);
    ASSERT_TRUE(vm.setCalls[1].value == L"Speakers (Focusrite)");
    ASSERT_EQ(events.size(), size_t(2));
    ASSERT_EQ(events[1], ReconcilerEventType::DeviceReconnected);
    ASSERT_EQ(reconciler.Snapshot(false).activeIssueCount, 0);
}

void TestDeadWdmSessionRecoveryAndManualRespect() {
    MockVoicemeeterClient vm;
    MockAudioSnapshotProvider audio;
    Reconciler reconciler(vm, audio);

    AppConfig cfg;
    cfg.debounceMs = 500;
    cfg.clearDelayMs = 10;
    auto sleepOk = [](int) { return true; };

    vm.buses[0] = {L"Speakers (USB)", DriverType::Wdm};
    vm.buses[1] = {L"Headphones (Realtek(R) Audio)", DriverType::Wdm};
    vm.outputs = {
        {DriverType::Wdm, L"Speakers (USB)"},
        {DriverType::Wdm, L"Headphones (Realtek(R) Audio)"},
    };
    audio.snapshot.activeRenderNamesLower = {L"speakers (usb)", L"headphones (realtek(r) audio)"};
    audio.snapshot.anyActiveVmSession = true;
    audio.snapshot.activeVmSessionNamesLower = {L"speakers (usb)"};  // A2 missing live session!

    reconciler.Step(1000, cfg, false, sleepOk);
    reconciler.Step(2600, cfg, false, sleepOk);  // past startup grace
    reconciler.Step(3200, cfg, false, sleepOk);  // past debounce

    // Only bus index 1 (A2) should have been reconnected.
    ASSERT_EQ(vm.setCalls.size(), size_t(2));
    ASSERT_EQ(vm.setCalls[0].busIndex, 1);
    ASSERT_EQ(vm.setCalls[1].busIndex, 1);
    ASSERT_TRUE(vm.setCalls[1].value == L"Headphones (Realtek(R) Audio)");

    // Manual switch: user clears A2 and changes to another device while paused/normal.
    vm.setCalls.clear();
    vm.buses[1] = {L"", DriverType::Unknown};
    reconciler.Step(4000, cfg, false, sleepOk);
    ASSERT_TRUE(reconciler.Snapshot(false).buses[1].deviceName.empty());
    ASSERT_EQ(vm.setCalls.size(), size_t(0));
}

void TestPauseAndRetryLimit() {
    MockVoicemeeterClient vm;
    MockAudioSnapshotProvider audio;
    Reconciler reconciler(vm, audio);

    AppConfig cfg;
    cfg.debounceMs = 250;
    cfg.clearDelayMs = 10;
    cfg.busCooldownMs = 500;
    cfg.retryIntervalMs = 500;
    cfg.maxRetryAttempts = 2;
    cfg.paused = true;
    auto sleepOk = [](int) { return true; };

    vm.buses[0] = {L"Monitor DAC", DriverType::Ks};
    vm.outputs = {{DriverType::Ks, L"Monitor DAC"}};
    reconciler.Step(1000, cfg, false, sleepOk);

    // Disconnect then return while paused -> must NOT reconnect automatically
    vm.outputs.clear();
    reconciler.Step(1500, cfg, false, sleepOk);
    vm.outputs = {{DriverType::Ks, L"Monitor DAC"}};
    reconciler.Step(2000, cfg, false, sleepOk);
    reconciler.Step(3000, cfg, false, sleepOk);
    ASSERT_EQ(vm.setCalls.size(), size_t(0));

    // Unpause + simulate failing SetBusDevice -> hits retry cap of 2 and stops
    cfg.paused = false;
    vm.nextSetResult = -1;
    reconciler.Step(4000, cfg, false, sleepOk);
    reconciler.Step(4300, cfg, false, sleepOk);  // attempt 1
    reconciler.Step(4900, cfg, false, sleepOk);  // cooldown elapsed, starts debounce
    reconciler.Step(5200, cfg, false, sleepOk);  // attempt 2 (max)
    reconciler.Step(7000, cfg, false, sleepOk);  // must NOT attempt 3rd time

    ASSERT_EQ(vm.setCalls.size(), size_t(4));  // 2 clears + 2 failed sets
    ASSERT_EQ(reconciler.Snapshot(false).buses[0].health, BusHealth::Failed);
}

}  // namespace

int main() {
    TestWinUtils();
    TestConfigRoundTripAndClamping();
    TestDriverMetadataAndMatching();
    TestDisconnectAndReconnectWorkflow();
    TestDeadWdmSessionRecoveryAndManualRespect();
    TestPauseAndRetryLimit();

    if (g_failures == 0) {
        std::printf("ALL_TESTS_PASSED (6 test suites)\n");
        return 0;
    }
    std::printf("TESTS_FAILED: %d failure(s)\n", g_failures);
    return 1;
}
