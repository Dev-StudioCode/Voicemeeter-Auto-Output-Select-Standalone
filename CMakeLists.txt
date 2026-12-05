cmake_minimum_required(VERSION 3.20)
project(VoicemeeterAutoOutputSelect VERSION 1.0.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

add_library(vm_auto_core STATIC
    src/core/logger.cpp
    src/core/win_utils.cpp
    src/config/config.cpp
    src/voicemeeter/voicemeeter_client.cpp
    src/audio/audio_monitor.cpp
    src/engine/reconciler.cpp
    src/win32/startup.cpp
    src/win32/device_window.cpp
)

target_include_directories(vm_auto_core PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/include
    ${CMAKE_CURRENT_SOURCE_DIR}/resources
)

target_compile_definitions(vm_auto_core PUBLIC
    UNICODE
    _UNICODE
    WINVER=0x0A00
    _WIN32_WINNT=0x0A00
    NTDDI_VERSION=0x0A000008
    NOMINMAX
    WIN32_LEAN_AND_MEAN
)

if(MSVC)
    target_compile_definitions(vm_auto_core PUBLIC _CRT_SECURE_NO_WARNINGS)
    target_compile_options(vm_auto_core PRIVATE /W4 /WX /utf-8)
else()
    target_compile_options(vm_auto_core PRIVATE -Wall -Wextra -Werror)
endif()

target_link_libraries(vm_auto_core PUBLIC
    advapi32
    ole32
    shell32
    user32
    gdi32
    comctl32
    uuid
)

add_executable(VoicemeeterAutoOutputSelect WIN32
    src/main.cpp
    src/ui/tray_ui.cpp
    src/ui/settings_dialog.cpp
    resources/app.rc
)

target_link_libraries(VoicemeeterAutoOutputSelect PRIVATE vm_auto_core)

if(MSVC)
    target_link_options(VoicemeeterAutoOutputSelect PRIVATE /MANIFEST:NO)
elseif(MINGW)
    target_link_options(VoicemeeterAutoOutputSelect PRIVATE -municode -static -mwindows)
endif()

enable_testing()
add_executable(vm_auto_tests
    tests/test_main.cpp
)
target_link_libraries(vm_auto_tests PRIVATE vm_auto_core)
if(MINGW)
    target_link_options(vm_auto_tests PRIVATE -static)
endif()
add_test(NAME unit_tests COMMAND vm_auto_tests)
