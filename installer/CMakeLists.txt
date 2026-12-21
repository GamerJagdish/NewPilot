cmake_minimum_required(VERSION 3.15)
project(NewPilotSetup LANGUAGES CXX RC)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

add_executable(NewPilotSetup WIN32
    src/main.cpp
    src/resource.h
    src/resources.rc
    src/installer.manifest
)

include(../packaging/version.cmake)
target_include_directories(NewPilotSetup PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/generated")

set_target_properties(NewPilotSetup PROPERTIES
    OUTPUT_NAME "NewPilot-Setup"
)

if (MSVC)
    set_property(TARGET NewPilotSetup PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    # Size/speed optimizations for Release only (/O2 and /GL don't work with Debug's /RTC1 and /ZI)
    target_compile_options(NewPilotSetup PRIVATE "$<$<CONFIG:Release>:/O2;/GL;/Gw;/Gy>")
    target_link_options(NewPilotSetup PRIVATE
        "$<$<CONFIG:Release>:/LTCG;/OPT:REF;/OPT:ICF>"
        /MANIFESTUAC:NO
        # Load the installer's own DLL imports only from System32 (LOAD_LIBRARY_SEARCH_SYSTEM32),
        # so DLLs planted next to the installer (e.g. in Downloads) are never loaded.
        /DEPENDENTLOADFLAG:0x800
    )
endif()

target_link_libraries(NewPilotSetup PRIVATE
    crypt32
    shell32
    advapi32
    user32
)
