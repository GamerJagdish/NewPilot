cmake_minimum_required(VERSION 3.15)
project(NewPilot LANGUAGES CXX RC)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

add_executable(NewPilot WIN32
    src/main.cpp
    src/config.h
    src/config.cpp
    src/action_runner.h
    src/action_runner.cpp
    src/app_enumerator.h
    src/app_enumerator.cpp
    src/settings_ui.h
    src/settings_ui.cpp
    src/tray_icon.h
    src/tray_icon.cpp
    src/resource.h
    src/resources.rc
)

include(packaging/version.cmake)
target_include_directories(NewPilot PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/generated")

if (MSVC)
    set_property(TARGET NewPilot PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    # Size/speed optimizations for Release only (/O2 and /GL don't work with Debug's /RTC1 and /ZI)
    target_compile_options(NewPilot PRIVATE "$<$<CONFIG:Release>:/O2;/GL;/Gw;/Gy>")
    target_link_options(NewPilot PRIVATE "$<$<CONFIG:Release>:/LTCG;/OPT:REF;/OPT:ICF>")
endif()

target_link_libraries(NewPilot PRIVATE
    comctl32
    ole32
    shell32
    user32
    advapi32
    dwmapi
    windowsapp  # C++/WinRT: Windows.ApplicationModel.StartupTask
)
