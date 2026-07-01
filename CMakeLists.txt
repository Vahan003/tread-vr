# TreadVR — CMake build
#
# Requirements:
#   - CMake 3.15+
#   - Visual Studio 2022 (or 2019 with C++ build tools)
#   - Windows SDK (any recent version)
#   - ViGEmClient SDK installed at one of:
#       C:/Program Files/ViGEm Client/SDK/
#       %USERPROFILE%/ViGEmClient/
#       OR set VIGEM_CLIENT_SDK env var to its root
#
# Quick build:
#   mkdir build && cd build
#   cmake -G "Visual Studio 17 2022" -A x64 ..
#   cmake --build . --config Release
#
cmake_minimum_required(VERSION 3.15)
project(TreadVR C)

set(CMAKE_C_STANDARD 99)
set(CMAKE_C_STANDARD_REQUIRED ON)
# We use Win32 Interlocked functions (InterlockedExchange, InterlockedExchangeAdd)
# instead of <stdatomic.h>. This avoids MSVC's flaky C11 atomics support across
# versions (VS 2019 needs /std:c11, VS 2022 added /Zc:stdC11atomics, VS 17/18
# Preview changed the rules again). Interlocked works on every MSVC since 2005.

# ---- Find ViGEmClient SDK ----
# Tries these locations in order:
#   1. VIGEM_CLIENT_SDK environment variable
#   2. C:/Program Files/ViGEm Client/SDK
#   3. C:/ViGEm
#   4. ${CMAKE_SOURCE_DIR}/deps/ViGEmClient
set(VIGEM_SEARCH_PATHS
    "$ENV{VIGEM_CLIENT_SDK}"
    "C:/Program Files/ViGEm Client/SDK"
    "C:/Program Files (x86)/ViGEm Client/SDK"
    "C:/ViGEm"
    "${CMAKE_SOURCE_DIR}/deps/ViGEmClient"
)

find_path(VIGEM_INCLUDE_DIR
    NAMES ViGEm/ViGEmClient.h
    PATHS ${VIGEM_SEARCH_PATHS}
    PATH_SUFFIXES include
    REQUIRED
)

find_library(VIGEM_LIBRARY
    NAMES ViGEmClient
    PATHS ${VIGEM_SEARCH_PATHS}
    PATH_SUFFIXES lib/x64 lib lib64
    REQUIRED
)

if(NOT VIGEM_INCLUDE_DIR OR NOT VIGEM_LIBRARY)
    message(FATAL_ERROR
        "ViGEmClient SDK not found.\n"
        "Install it from https://github.com/nefarius/ViGEmClient/releases\n"
        "Or set VIGEM_CLIENT_SDK env var to its install location.\n"
        "Expected layout:\n"
        "  <root>/include/ViGEm/ViGEmClient.h\n"
        "  <root>/lib/x64/ViGEmClient.lib\n")
endif()

message(STATUS "ViGEm include: ${VIGEM_INCLUDE_DIR}")
message(STATUS "ViGEm library: ${VIGEM_LIBRARY}")

# ---- Sources ----
set(TREADVR_SOURCES
    src/main.c
    src/mouse_input.c
    src/kinematics.c
    src/vigem_output.c
    src/modes.c
)

add_executable(TreadVR WIN32 ${TREADVR_SOURCES})

# Still need a console for our printf logging — use /SUBSYSTEM:CONSOLE
# (WIN32 flag above creates a windowed app, so we override)
set_target_properties(TreadVR PROPERTIES
    WIN32_EXECUTABLE FALSE
    LINK_FLAGS "/SUBSYSTEM:CONSOLE"
)

target_include_directories(TreadVR PRIVATE
    ${CMAKE_SOURCE_DIR}/include
    ${VIGEM_INCLUDE_DIR}
)

target_link_libraries(TreadVR PRIVATE
    ${VIGEM_LIBRARY}
    user32
    hid
    setupapi
)

# Static CRT for portability (no vcredist install needed on target PC)
set_property(TARGET TreadVR PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded")
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded")

# Output binary directly into build/ root for easy access
set_target_properties(TreadVR PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}
)

# ---- configure_hidhide tool (optional, for HidHide integration) ----
add_executable(configure_hidhide tools/configure_hidhide.c)
set_target_properties(configure_hidhide PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}
    MSVC_RUNTIME_LIBRARY "MultiThreaded"
)
target_link_libraries(configure_hidhide PRIVATE user32)
