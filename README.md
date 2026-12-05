<p align="center">
  <img width="144" src="media/icon.svg" alt="Voicemeeter Auto Output Select logo">
</p>

<h1 align="center">Voicemeeter Auto Output Select</h1>

<p align="center">
  A tiny, native C++ Windows tray utility that automatically reconnects disconnected Voicemeeter hardware outputs (<code>A1</code>-<code>A5</code>) without restarting the audio engine.
</p>

<p align="center">
  <a href="https://github.com/Dev-StudioCode/Voicemeeter-Auto-Output-Select-Standalone/actions/workflows/ci.yml">
    <img src="https://github.com/Dev-StudioCode/Voicemeeter-Auto-Output-Select-Standalone/actions/workflows/ci.yml/badge.svg" alt="CI Status">
  </a>
  <a href="https://github.com/Dev-StudioCode/Voicemeeter-Auto-Output-Select-Standalone/releases/latest">
    <img src="https://img.shields.io/github/v/release/Dev-StudioCode/Voicemeeter-Auto-Output-Select-Standalone" alt="Latest Release">
  </a>
  <a href="LICENSE">
    <img src="https://img.shields.io/badge/license-MIT-blue.svg" alt="MIT License">
  </a>
</p>

---

## Why This Exists

When a USB DAC, Bluetooth headset, HDMI monitor audio device, or onboard jack disconnects briefly and reconnects in Windows, Voicemeeter often leaves that hardware output bus (`A1`-`A5`) silent even after the device comes back online.

Normally, you either:
1. Open Voicemeeter, inspect which `A1`-`A5` slot went silent, click it, clear/wait, and manually re-select the exact same device, or
2. Use Voicemeeter's **Auto Restart Audio Engine**, which tears down and restarts **every** strip and bus (interrupting Discord, OBS, DAWs, and active recordings).

**Voicemeeter Auto Output Select** automates only step 1, restoring strictly the affected bus without restarting the Voicemeeter audio engine.

---

## Key Features

- **Event-Driven, Zero Idle CPU**: Uses Windows Core Audio `IMMNotificationClient` callbacks and `WM_DEVICECHANGE` (`KSCATEGORY_AUDIO`) PnP events instead of polling loops.
- **Windows Efficiency Mode (EcoQoS)**: Runs in low-power background scheduling (`ProcessPowerThrottling`) with a ~1 MB standalone binary.
- **No Full Engine Restart**: Clears and re-binds only the disconnected `Bus[i].device.<driver>` slot via Voicemeeter Remote API.
- **Supports Standard, Banana & Potato**: Automatically detects active physical buses (`A1`-`A2`, `A1`-`A3`, or `A1`-`A5`) across **WDM**, **KS**, **MME**, and **ASIO**.
- **WASAPI Dead-Session Recovery**: Probes `IAudioSessionManager2` so WDM outputs that already came back in Windows before monitoring started are also recovered cleanly.
- **Respects Manual Edits**: If you clear or switch a hardware output yourself in Voicemeeter, it updates its baseline immediately instead of overwriting your choice.
- **Live System Tray Menu & Settings UI**:
  - View real-time `A1`-`A5` connection health from the taskbar tray icon
  - Dynamic tray icon states (Healthy / Disconnected Output / Paused or Standby)
  - Optional silent Windows toast notifications on disconnect and recovery
  - One-click **Start with Windows** toggle and native Windows **Settings** dialog
- **Clean Standby & Shutdown**: Waits quietly if Voicemeeter is closed and calls `VBVMR_Logout()` on exit.

> Prefer a Windhawk mod instead of a standalone executable? Check out the companion repository:
> [Dev-StudioCode/Voicemeeter-Auto-Output-Select](https://github.com/Dev-StudioCode/Voicemeeter-Auto-Output-Select)

---

## Architecture

```text
Windows Audio & PnP Events
  |- IMMNotificationClient (OnDeviceStateChanged / OnDeviceAdded / OnDeviceRemoved)
  |- WM_DEVICECHANGE (DBT_DEVICEARRIVAL / DBT_DEVICEREMOVECOMPLETE on KSCATEGORY_AUDIO)
  v
Event-Driven Worker Loop (0% idle CPU, EcoQoS)
  |- VoicemeeterRemote64.dll (Bus[i].device.name / .type, Output_GetDeviceDescW)
  |- IAudioSessionManager2 (verifies live WASAPI stream for WDM outputs)
  |- Debounce & anti-flap state machine -> Reconnects ONLY affected Bus[i]
  v
Win32 System Tray UI (NotifyIcon + live A1-A5 status + Settings dialog + HKCU Run startup)
```

---

## Installation (Portable)

1. Download the `.zip` archive for your architecture (`x86_64` for Intel/AMD or `aarch64` for Windows on ARM) from [Releases](https://github.com/Dev-StudioCode/Voicemeeter-Auto-Output-Select-Standalone/releases/latest).
2. Extract `VoicemeeterAutoOutputSelect.exe` to any permanent folder.
3. Double-click `VoicemeeterAutoOutputSelect.exe`. It sits quietly in the system tray.
4. Right-click the tray icon and check **Start with Windows** (or copy a shortcut into `shell:startup`).

### Troubleshooting Logs

- Right-click the tray icon -> **Open Log File** (stored in `%LOCALAPPDATA%\VoicemeeterAutoOutputSelect\logs\app.log`), or
- Exit the tray app and launch `VoicemeeterAutoOutputSelect.exe` directly from PowerShell/Command Prompt to see live console output.
- Settings are stored cleanly in `%APPDATA%\VoicemeeterAutoOutputSelect\config.ini`.

---

## Building From Source

### Option A: PowerShell + Clang/MinGW

```powershell
# Builds x64 executable and runs all 6 C++ unit test suites
.\scripts\build.ps1 -Target x64 -RunTests

# Or build both x64 and ARM64 binaries
.\scripts\build.ps1 -Target all
```

### Option B: CMake + Visual Studio / MSVC

```powershell
cmake -B build -A x64
cmake --build build --config Release
ctest --test-dir build -C Release --output-on-failure
```

---

## License

Released under the [MIT License](LICENSE).
