param(
    [ValidateSet("x64", "arm64", "all")]
    [string]$Target = "x64",
    [switch]$RunTests
)

$ErrorActionPreference = "Stop"
$Root = Split-Path -Parent $PSScriptRoot
$Clang = "C:\Program Files\Windhawk\Compiler\bin\clang++.exe"

if (-not (Test-Path $Clang)) {
    $ClangCmd = Get-Command clang++ -ErrorAction SilentlyContinue
    if ($ClangCmd) {
        $Clang = $ClangCmd.Source
    } else {
        throw "clang++ not found. Install LLVM/MinGW or Windhawk Compiler."
    }
}

$CoreSources = @(
    "src/core/logger.cpp",
    "src/core/win_utils.cpp",
    "src/config/config.cpp",
    "src/voicemeeter/voicemeeter_client.cpp",
    "src/audio/audio_monitor.cpp",
    "src/engine/reconciler.cpp",
    "src/win32/startup.cpp",
    "src/win32/device_window.cpp"
) | ForEach-Object { Join-Path $Root $_ }

$AppSources = @(
    "src/main.cpp",
    "src/ui/tray_ui.cpp",
    "src/ui/settings_dialog.cpp"
) | ForEach-Object { Join-Path $Root $_ }

$CommonFlags = @(
    "-std=c++23",
    "-O2",
    "-Wall",
    "-Wextra",
    "-Werror",
    "-DUNICODE",
    "-D_UNICODE",
    "-DWINVER=0x0A00",
    "-D_WIN32_WINNT=0x0A00",
    "-DNTDDI_VERSION=0x0A000008",
    "-DNOMINMAX",
    "-DWIN32_LEAN_AND_MEAN",
    "-D__USE_MINGW_ANSI_STDIO=0",
    "-I", (Join-Path $Root "include"),
    "-I", (Join-Path $Root "resources")
)

$Libs = @("-ladvapi32", "-lole32", "-lshell32", "-luser32", "-lgdi32", "-lcomctl32", "-luuid")

function Build-Arch([string]$ArchName, [string]$Triple) {
    $OutDir = Join-Path $Root "build\$ArchName"
    New-Item -ItemType Directory -Force -Path $OutDir | Out-Null

    $RsrcObj = Join-Path $OutDir "app_rsrc.o"
    python (Join-Path $Root "scripts\build_rsrc.py") --arch $ArchName --out $RsrcObj
    if ($LASTEXITCODE -ne 0) { throw "Resource build failed for $ArchName" }

    $OutExe = Join-Path $OutDir "VoicemeeterAutoOutputSelect.exe"
    $Args = @("-target", $Triple) + $CommonFlags + @("-municode", "-static", "-mwindows", "-s") + $CoreSources + $AppSources + @($RsrcObj) + $Libs + @("-o", $OutExe)
    Write-Host "Building $OutExe ($Triple)..."
    & $Clang @Args
    if ($LASTEXITCODE -ne 0) { throw "Build failed for $ArchName" }
    Get-Item $OutExe | Select-Object Name, Length
}

if ($Target -eq "x64" -or $Target -eq "all") {
    Build-Arch "x64" "x86_64-w64-mingw32"
}
if ($Target -eq "arm64" -or $Target -eq "all") {
    Build-Arch "arm64" "aarch64-w64-mingw32"
}

if ($RunTests) {
    $TestDir = Join-Path $Root "build\tests"
    New-Item -ItemType Directory -Force -Path $TestDir | Out-Null
    $TestExe = Join-Path $TestDir "vm_auto_tests.exe"
    $TestArgs = @("-target", "x86_64-w64-mingw32") + $CommonFlags + @("-static") + $CoreSources + @(Join-Path $Root "tests\test_main.cpp") + $Libs + @("-o", $TestExe)
    Write-Host "Building unit tests..."
    & $Clang @TestArgs
    if ($LASTEXITCODE -ne 0) { throw "Test build failed" }
    Write-Host "Running unit tests..."
    & $TestExe
    if ($LASTEXITCODE -ne 0) { throw "Unit tests failed" }
}
