cmake_minimum_required(VERSION 3.20)
project(ClientProjBranches LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# ZSlate: the engine's canonical copy, built as a static library. Vendored
# in-tree since 2026-10-29 (it used to be a git submodule), so a plain checkout
# already has it -- there is no submodule to initialise.
set(ZSLATE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/../../Libraries/ZSlate")
if(NOT EXISTS "${ZSLATE_PATH}/CMakeLists.txt")
    message(FATAL_ERROR "ZSlate not found at ${ZSLATE_PATH} - the tree is incomplete")
endif()
# Guarded so this project can also be added to a full-tree configure, where
# add_subdirectory(engine) has already created the ZSlate target. Adding it a
# second time is a hard CMake error ("another target with the same name
# already exists"), not a silent no-op.
if(NOT TARGET ZSlate)
    add_subdirectory("${ZSLATE_PATH}" "${CMAKE_CURRENT_BINARY_DIR}/ZSlate")
endif()

# Our source files
set(SOURCES
    src/main.cpp
    src/StackTraceApp.cpp
    src/Services/JsonConfig.cpp
    src/UI/MainApp.cpp
    src/Svn/SvnProbe.cpp
)

# Create main executable (Win32 GUI, not console)
add_executable(ClientProjBranches WIN32 ${SOURCES})

# App icon: embeds resource/ClientProjBranches.ico as IDI_ICON1 and defines
# IDI_ICON1 for every TU. No-op off Windows / when RC is unavailable.
include("${CMAKE_CURRENT_SOURCE_DIR}/../../cmake/AppIcon.cmake")
z_embed_app_icon(ClientProjBranches)

# Per-monitor DPI v2. FSlateStandaloneApp already declares it in code; the
# manifest makes it true before main() runs, so it cannot lose to a window
# created too early.
include("${CMAKE_CURRENT_SOURCE_DIR}/../../cmake/AppManifest.cmake")
z_embed_app_manifest(ClientProjBranches)

# Output: <repo>/bin/Tools/<Config>/, same as the other standalone GUI tools.
# Without it the exe lands in <build>/<Config>/, i.e. wherever -B happened to
# point.
include("${CMAKE_CURRENT_SOURCE_DIR}/../../cmake/ToolOutputDir.cmake")
z_set_tool_output_dir(ClientProjBranches)

if(MSVC)
    target_compile_options(ClientProjBranches PRIVATE /utf-8)
endif()

# Link libraries
target_link_libraries(ClientProjBranches PRIVATE
    ZSlate
    d3d11
    dxgi
    d3dcompiler
    ole32
    advapi32
    user32
    gdi32
    comdlg32
    shell32
)

# Copy settings directory on build
add_custom_command(TARGET ClientProjBranches POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E make_directory
        "$ENV{LOCALAPPDATA}/ClientProjBranches"
)

# Re-apply the integrity label after every link.
#
# This repo root carries an inheritable "Mandatory Label\Low Mandatory
# Level:(OI)(CI)(NW)" ACE, so a freshly linked exe inherits a low-integrity
# label and Windows launches the tool with a low-integrity token. UIPI then
# blocks DDE/COM to the desktop's Explorer (medium/high integrity): every
# ShellExecute / SHOpenFolderAndSelectItems call fails with ACCESS_DENIED (5 /
# 0x80070005), and an explorer.exe child fails DLL init with 0xc0000142.
# Setting the exe to High keeps it at the user's normal integrity level.
# Do NOT relabel the directory: a higher label would make NO_WRITE_UP reject
# writes from low-integrity build/agent processes.
#
# icacls is part of Windows (System32). Needs SeRelabelPrivilege; the build
# fails loudly if it is unavailable, which is preferable to a silently broken
# Explorer integration.
add_custom_command(TARGET ClientProjBranches POST_BUILD
    COMMAND icacls "$<TARGET_FILE:ClientProjBranches>" /setintegritylevel H
    COMMENT "Setting High mandatory integrity label on ClientProjBranches.exe"
    VERBATIM
)
