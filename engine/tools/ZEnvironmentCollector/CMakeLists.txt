cmake_minimum_required(VERSION 3.19 FATAL_ERROR)

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    project(ZEnvironmentCollector VERSION 1.0.0 LANGUAGES CXX)
endif()

if(NOT WIN32)
    message(STATUS "ZEnvironmentCollector is Windows-only; target skipped")
    return()
endif()

# One executable ships now: the collector GUI, the GPU inspector GUI and the CLI
# merged into a single shell (EnvironmentCheckShell.cpp + EnvironmentCheckGui.cpp)
# that runs the GUI by default and the CLI under -batchmode. See README.md.
set(ENVIRONMENT_CHECK_TARGET ZEnvironmentCollector)

# CRT mode -- /MT (no VC redist needed on the machine it ships to) is only
# coherent when *every* static library this exe links is built inside this
# directory scope, because MSVC_RUNTIME_LIBRARY is baked into each object at
# compile time and a mix is LNK2038 ("RuntimeLibrary" mismatch) plus LNK2019 on
# the other side's `__imp_*` symbols.
#
# Standalone (`cmake -S engine/tools/ZEnvironmentCollector -B <dir>`) that is
# true: minizip-ng / zlib-ng / Zydis / BqLog are all added below and inherit /MT.
# In a full-tree configure they already exist with the *tree's* CRT (/MD by
# default) -- see the `if(NOT TARGET minizip-ng)` guard -- so forcing /MT here
# only buys the mismatch. Inherit the tree's choice instead; the full-tree build
# is CLI-only anyway (the GUI is deliberately built from its own configure, see
# ENVIRONMENT_CHECK_BUILD_GUI below).
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    set(ENVIRONMENT_CHECK_STANDALONE TRUE)
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
else()
    set(ENVIRONMENT_CHECK_STANDALONE FALSE)
endif()

include(FetchContent)

set(ZYDIS_BUILD_SHARED_LIB OFF CACHE BOOL "" FORCE)
set(ZYDIS_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(ZYDIS_BUILD_TOOLS OFF CACHE BOOL "" FORCE)
set(ZYDIS_BUILD_MAN OFF CACHE BOOL "" FORCE)
set(ZYDIS_BUILD_DOXYGEN OFF CACHE BOOL "" FORCE)
set(ZYDIS_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(ZYDIS_FEATURE_DECODER ON CACHE BOOL "" FORCE)
set(ZYDIS_FEATURE_FORMATTER ON CACHE BOOL "" FORCE)
set(ZYDIS_FEATURE_ENCODER OFF CACHE BOOL "" FORCE)
set(ZYDIS_FEATURE_AVX512 ON CACHE BOOL "" FORCE)
set(ZYDIS_FEATURE_KNC OFF CACHE BOOL "" FORCE)

FetchContent_Declare(
    zycore
    URL https://github.com/zyantific/zycore-c/archive/0b2432ced0884fd152b471d97ecf0258ff4d859f.tar.gz
    URL_HASH SHA256=698e4623e661db312eb9da327519f53f0a9dd7fbbfacf02159687bca62369467
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE
    SOURCE_SUBDIR _populate_only
)
FetchContent_MakeAvailable(zycore)
set(ZYAN_ZYCORE_PATH "${zycore_SOURCE_DIR}" CACHE PATH "" FORCE)

FetchContent_Declare(
    zydis
    URL https://github.com/zyantific/zydis/archive/refs/tags/v4.1.1.tar.gz
    URL_HASH SHA256=45c6d4d499a1cc80780f7834747c637509777c01dca1e98c5e7c0bfaccdb1514
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE
)
FetchContent_MakeAvailable(zydis)

# ZIP container: minizip-ng from the engine's own 3rdparty tree -- the same
# submodule the editor's XlsxImporter links. `../..` is engine/, so (unlike the
# old arrangement, which read miniz out of the root tools/renderdoc submodule
# and patched it with miniz-zip64.patch at configure time) this stays inside
# the engine tree and needs no patching: minizip-ng speaks ZIP64 natively.
#
# In a full-tree configure engine/3rdparty/CMakeLists.txt has already added it
# (it is not Emscripten-gated), hence the target guard -- same pattern as the
# ZSlate guard below. Standalone, the options below strip it to deflate-only
# and let it FetchContent zlib (WEC already fetches zydis, so a network
# configure was already required).
# minizip-ng force-sets BUILD_TESTING OFF in the cache (that is how it silences
# zlib-ng's own tests). It is added before `include(CTest)` below, so without
# saving and restoring the option this project's tests would silently vanish
# from a standalone configure.
if(DEFINED BUILD_TESTING)
    set(_environment_check_build_testing "${BUILD_TESTING}")
else()
    set(_environment_check_build_testing ON)
endif()

if(NOT TARGET minizip-ng)
    set(MZ_COMPAT OFF CACHE BOOL "" FORCE)
    set(MZ_ZLIB ON CACHE BOOL "" FORCE)
    set(MZ_BZIP2 OFF CACHE BOOL "" FORCE)
    set(MZ_LZMA OFF CACHE BOOL "" FORCE)
    set(MZ_PPMD OFF CACHE BOOL "" FORCE)
    set(MZ_ZSTD OFF CACHE BOOL "" FORCE)
    set(MZ_LIBCOMP OFF CACHE BOOL "" FORCE)
    set(MZ_PKCRYPT OFF CACHE BOOL "" FORCE)
    set(MZ_WZAES OFF CACHE BOOL "" FORCE)
    set(MZ_OPENSSL OFF CACHE BOOL "" FORCE)
    set(MZ_LIBBSD OFF CACHE BOOL "" FORCE)
    set(MZ_ICONV OFF CACHE BOOL "" FORCE)
    set(MZ_FETCH_LIBS ON CACHE BOOL "" FORCE)
    # When minizip-ng fetches zlib itself it links the *shared* zlib-ng target
    # (its CMake appends plain `zlib` whenever the fetched tree is zlib-ng),
    # which leaves ZEnvironmentCollector.exe importing zlib-ng2.dll. This tool
    # ships /MT to machines with no VC redist and must be a self-contained
    # directory, so the deflate backend has to be static. zlib-ng honours
    # BUILD_SHARED_LIBS, so turning it off before the fetch is what makes
    # minizip-ng pick up the static archive.
    set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
    set(MZ_BUILD_TESTS OFF CACHE BOOL "" FORCE)
    set(MZ_BUILD_UNIT_TESTS OFF CACHE BOOL "" FORCE)
    set(MZ_BUILD_FUZZ_TESTS OFF CACHE BOOL "" FORCE)
    set(SKIP_INSTALL_ALL ON CACHE BOOL "" FORCE)
    add_subdirectory("${CMAKE_CURRENT_SOURCE_DIR}/../../3rdparty/minizip-ng"
                     "${CMAKE_CURRENT_BINARY_DIR}/minizip-ng")
    set(BUILD_TESTING "${_environment_check_build_testing}" CACHE BOOL "" FORCE)
endif()

# ------------------------------------------------------------------------------
# ZRuntimeShared -- the engine slice the collector uses (full-tree configures)
# ------------------------------------------------------------------------------
# Two capabilities the tool needs and the engine already owns:
#
#   * logging -- bqlog through LogSystem, reached over the C ABI in
#     Runtime/ZEngineApi/ZEngineToolApi.h. The tool is a WINDOWS-subsystem
#     binary, so stderr goes nowhere when it is double-clicked, and the failures
#     it exists to report are exactly the ones a player cannot describe.
#   * localised UI strings -- as a real engine DataTable
#     (Runtime/Resource/Asset/Data/LocalizationTable.h) cooked from
#     resource/ui_strings_zh-CN.csv, instead of string literals compiled into
#     UiLocalization.cpp.
#
# Both are reached through `extern "C"` entry points only, which is what lets an
# /MT tool consume a DLL whose CRT choice differs -- nothing that needs an
# allocator ever crosses the boundary.
#
# Guarded on the target existing rather than on WIN32: a standalone configure of
# this directory cannot produce ZRuntimeShared (it would have to pull in all of
# engine/Source/Runtime and its dependency tree), so standalone keeps the
# self-contained bqlog + compiled-in table path. Both builds stay buildable;
# only the full-tree one is engine-backed.
#
# NOTE: the shipped configuration is the full-tree one built with
# -DZENGINE_STATIC_CRT=ON, so the DLL is /MT and the whole directory still ships
# to machines with no VC redist. Without that option the DLL is /MD and the
# output directory needs the redist beside it.
set(ENVIRONMENT_CHECK_WITH_ZRUNTIME OFF)
if(TARGET ZRuntimeShared)
    set(ENVIRONMENT_CHECK_WITH_ZRUNTIME ON)
endif()

# ------------------------------------------------------------------------------
# 扁鹊 (BqLog) -- the tool's diagnostics go through it, see EnvCheckLog.h
# ------------------------------------------------------------------------------
# Only when the engine DLL is NOT in play: with ZRuntimeShared, bqlog lives
# inside the DLL (LogSystem owns it) and linking a second copy here would create
# two log instances writing to two different files.
#
# Otherwise same guard as minizip-ng: in a full-tree configure BqLog already
# exists from engine/3rdparty; standalone we add it here so it picks up this
# directory's /MT. The cache variables mirror engine/3rdparty/CMakeLists.txt
# exactly -- without TARGET_PLATFORM=win64 bqlog configures for the wrong host,
# and without BUILD_TYPE=static_lib it produces a DLL that a /MT tool cannot
# import.
if(NOT ENVIRONMENT_CHECK_WITH_ZRUNTIME AND NOT TARGET BqLog)
    option(BQLOG_BUILD_EXAMPLE "" OFF)
    option(BQLOG_INSTALL "" OFF)
    set(TARGET_PLATFORM "win64" CACHE STRING "" FORCE)
    set(BUILD_TYPE "static_lib" CACHE STRING "" FORCE)
    add_subdirectory("${CMAKE_CURRENT_SOURCE_DIR}/../../3rdparty/bqlog/src"
                     "${CMAKE_CURRENT_BINARY_DIR}/bqlog")
endif()

add_library(ZEnvironmentCheckCore STATIC
    AttributionRules.cpp
    Diagnosis.cpp
    DiagnosisUtil.cpp
    EnvCheckLog.cpp
    EnvCheckLog.h
    DiagnosisReport.cpp
    DiagnosisUtil.cpp
    EventLogReader.cpp
    Collection.cpp
    EnvironmentCheckCommand.cpp
    EnvironmentCheckCommand.h
    FirmwareProbe.cpp
    ReportArchive.cpp
    EvidenceFiles.cpp
    CapturePackage.cpp
    WerRegistry.cpp
    WerCapture.cpp
    DllProbe.cpp
    DllProbe.h
    DllProbeProtocol.h
    EnvironmentProbe.cpp
    EnvironmentProbe.h
    GpuSelectionProbe.cpp
    GpuSelectionProbe.h
    HardwareProbe.cpp
    HardwareProbe.h
    PeInspector.cpp
    PeInspector.h
    ReportWriter.cpp
    ReportWriter.h
    Preflight.cpp
    Preflight.h
    JsonEscape.h
)
target_include_directories(ZEnvironmentCheckCore PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
# bqlog headers (<bq_log/bq_log.h>) and the generated category wrapper
# (Runtime/Core/Log/generated/engine_log.h). Both live in the engine tree;
# engine/Source is added narrowly - only EnvCheckLog.cpp includes from it.
target_include_directories(ZEnvironmentCheckCore PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/../../3rdparty/bqlog/include"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../Source"
)
target_compile_features(ZEnvironmentCheckCore PUBLIC cxx_std_20)
target_compile_definitions(ZEnvironmentCheckCore PUBLIC WIN32_LEAN_AND_MEAN NOMINMAX UNICODE _UNICODE)
# minizip-ng exports both include dirs it needs as PUBLIC BUILD_INTERFACE
# entries (submodule root for mz_zip.h / mz_zip_rw.h, its own binary dir for
# the generated mz_config.h mz.h includes), so linking it is enough -- do not
# hand-roll the paths here, they differ between a full-tree and a standalone
# configure.
target_link_libraries(ZEnvironmentCheckCore PUBLIC Zydis minizip-ng dxgi setupapi wevtapi advapi32 shell32 ole32 bcrypt comdlg32)
if(ENVIRONMENT_CHECK_WITH_ZRUNTIME)
    # PUBLIC: the definition has to reach the executable too -- UiLocalization.cpp
    # lives in the exe's source list, not in this library's.
    #
    # ZRuntimeShared carries ZRUNTIME_SHARED_IMPORTS as an INTERFACE compile
    # definition, so linking it is also what turns EXPORT_RUNTIME into
    # __declspec(dllimport) on the tool side. No manual macro needed.
    target_link_libraries(ZEnvironmentCheckCore PUBLIC ZRuntimeShared)
    target_compile_definitions(ZEnvironmentCheckCore PUBLIC ZENVCHECK_USE_ZRUNTIME)
else()
    target_link_libraries(ZEnvironmentCheckCore PUBLIC BqLog)
endif()
if(MSVC)
    target_compile_options(ZEnvironmentCheckCore PRIVATE /W4 /permissive- /EHsc /utf-8)
endif()
set(DLL_PROBE_TARGET ZDllLoadProbe)
# CMake parses the /RTC1 of the default Debug flags into the vcxproj's
# BasicRuntimeChecks property, and MSBuild emits that AFTER AdditionalOptions --
# so the /RTC- below loses on its own, and CMake reads the flag at generate time
# (not at add_executable time), so a save/restore around the target does not
# work either. Stripping it from the directory variable is what it takes.
#
# Scope is this directory only: Debug builds of the collector and its core lose
# MSVC runtime stack checks, Release (what ships) is untouched -- Release flags
# never contained /RTC1. That is the right trade, because until now a Debug
# build of this directory could not link at all: the probe failed with LNK2019
# on _RTC_CheckStackVars / _RTC_InitBase, so no Debug artefact existed.
string(REPLACE "/RTC1" "" CMAKE_CXX_FLAGS_DEBUG "${CMAKE_CXX_FLAGS_DEBUG}")
add_executable(${DLL_PROBE_TARGET}
    DllProbeMain.cpp
    DllProbeProtocol.h
)
set_target_properties(${DLL_PROBE_TARGET} PROPERTIES
    CXX_STANDARD 20
    CXX_STANDARD_REQUIRED ON
    CXX_EXTENSIONS OFF
    OUTPUT_NAME "ZDllLoadProbe"
    # Both executables belong INSIDE Tools/ZEnvironmentCollector, not beside it
    # -- see the FOLDER note on ENVIRONMENT_CHECK_TARGET below.
    FOLDER "Tools/ZEnvironmentCollector"
)
# /NODEFAULTLIB + a raw entry point: the probe links no CRT at all, so its CRT
# choice is irrelevant -- and pinning it keeps the probe identical between a
# standalone and a full-tree configure (it is re-launched as a child process by
# whichever exe the tree happens to be building).
set_target_properties(${DLL_PROBE_TARGET} PROPERTIES
    MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>"
)
target_compile_definitions(${DLL_PROBE_TARGET} PRIVATE
    WIN32_LEAN_AND_MEAN
    NOMINMAX
    UNICODE
    _UNICODE
)
target_link_libraries(${DLL_PROBE_TARGET} PRIVATE kernel32 shell32)
if(MSVC)
    # /RTC- as well: MSVC's Debug defaults add /RTC1, and the _RTC_CheckStackVars
    # / _RTC_InitBase / _RTC_Shutdown it emits live in the CRT -- which this
    # target does not link (/NODEFAULTLIB). Debug therefore failed with LNK2019
    # before any probe code ran. Debug is not the shipped configuration, but a
    # target that cannot be built Debug is a target nobody can debug.
    target_compile_options(${DLL_PROBE_TARGET} PRIVATE /GS- /GR- /RTC-)
    target_link_options(${DLL_PROBE_TARGET} PRIVATE
        /NODEFAULTLIB
        /ENTRY:ProbeEntry
        /SUBSYSTEM:CONSOLE
    )
endif()
# ------------------------------------------------------------------------------
# ZSlate front-end (optional)
# ------------------------------------------------------------------------------
# OFF in a full-tree configure, and that default is deliberate -- do not "fix"
# it:
#
# This directory sets CMAKE_MSVC_RUNTIME_LIBRARY to /MT because the tool ships to
# machines with no VC redist. Standalone, ZSlate is added inside that scope and
# inherits /MT. In a full tree ZSlate already exists as /MD (engine default), so
# linking it into a /MT executable fails with LNK2038 (RuntimeLibrary mismatch).
# One ZSlate instance cannot be both. Build the GUI from its own configure:
#     cmake -S engine/tools/ZEnvironmentCollector -B <dir>
#
# The executable itself is built either way: without ZSlate it is CLI-only
# (EnvironmentCheckGuiFallback.cpp), which is what a full-tree configure wants.
set(_collector_default OFF)
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    set(_collector_default ON)
endif()
option(ENVIRONMENT_CHECK_BUILD_GUI "Build the ZSlate front-end of ZEnvironmentCollector" ${_collector_default})
set(ENVIRONMENT_CHECK_WITH_ZSLATE OFF)
if(ENVIRONMENT_CHECK_BUILD_GUI)
    if(NOT TARGET ZSlate)
        set(ZSLATE_SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../../Libraries/ZSlate" CACHE PATH "ZSlate source directory")
        add_subdirectory("${ZSLATE_SOURCE_DIR}" "${CMAKE_CURRENT_BINARY_DIR}/zslate")
    endif()
    set(ENVIRONMENT_CHECK_WITH_ZSLATE ON)
endif()

# ------------------------------------------------------------------------------
# The one executable
# ------------------------------------------------------------------------------
if(ENVIRONMENT_CHECK_WITH_ZSLATE)
    # No .manifest beside the sources: DPI awareness now comes from
    # z_embed_app_manifest() below, which shares one manifest across every
    # ZEngine GUI instead of each tool carrying a copy.
    set(_shell_sources
        EnvironmentCheckShell.cpp
        EnvironmentCheckGui.cpp
        EnvironmentCheckGui.h
        UiLocalization.cpp
        UiLocalization.h
    )
else()
    set(_shell_sources
        EnvironmentCheckShell.cpp
        EnvironmentCheckGuiFallback.cpp
    )
endif()
# WINDOWS subsystem: the loader creates no console, so a double-clicked GUI never
# flashes a black window. It used to be CONSOLE + FreeConsole(), but that console
# always existed before any of our code ran, so it could only be closed *after*
# it had already flashed. -batchmode is unaffected: it attaches to the caller's
# console (see EnvironmentCheckShell.cpp), so stdout and the exit code survive.
# cmd.exe still waits for it in a .bat (checked, see the shell's header comment),
# so `exe && next` keeps working.
add_executable(${ENVIRONMENT_CHECK_TARGET} WIN32 ${_shell_sources})
target_link_libraries(${ENVIRONMENT_CHECK_TARGET} PRIVATE ZEnvironmentCheckCore)
if(ENVIRONMENT_CHECK_WITH_ZSLATE)
    target_link_libraries(${ENVIRONMENT_CHECK_TARGET} PRIVATE ZSlate d3d11 dxgi d3dcompiler)
endif()
add_dependencies(${ENVIRONMENT_CHECK_TARGET} ${DLL_PROBE_TARGET})

# In a full-tree configure TargetFolders.cmake derives
# Tools/ZEnvironmentCollector from this source directory and creates a VS
# solution folder with that exact name. Keep the collector inside it: leaving
# it at FOLDER "Tools" puts a project named ZEnvironmentCollector *next to* a
# folder named ZEnvironmentCollector, and Visual Studio then refuses to load
# the .sln ("The solution already contains an item named ..."). Parent and
# child sharing a name (as ZSlate, BqLog, ... already do) is fine; siblings
# are not. Standalone configures do not enable USE_FOLDERS, so this is a no-op
# there.
set_target_properties(${ENVIRONMENT_CHECK_TARGET} PROPERTIES
    CXX_STANDARD 20
    CXX_STANDARD_REQUIRED ON
    CXX_EXTENSIONS OFF
    OUTPUT_NAME "ZEnvironmentCollector"
    FOLDER "Tools/ZEnvironmentCollector"
)
if(ENVIRONMENT_CHECK_STANDALONE)
    # Only the shipped, self-contained build is /MT -- see the CRT block above.
    set_target_properties(${ENVIRONMENT_CHECK_TARGET} PROPERTIES
        MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>"
    )
endif()

# App icon. The GUI path registers its own WNDCLASSEX (EnvironmentCheckGui.cpp)
# instead of ZSlate::FSlateStandaloneApp, so it loads IDI_ICON1 itself; the .rc
# alone would only give Explorer an icon. After set_target_properties so
# OUTPUT_NAME is what the .ico is named after.
include("${CMAKE_CURRENT_SOURCE_DIR}/../../cmake/AppIcon.cmake")
z_embed_app_icon(${ENVIRONMENT_CHECK_TARGET})

# Per-monitor DPI v2. This one is not optional: the GUI registers its own
# WNDCLASSEX (EnvironmentCheckGui.cpp) instead of using
# ZSlate::FSlateStandaloneApp, so DeclareDpiAwareness() never runs on its path
# and the manifest is its only declaration -- without it the whole window is
# bitmap-stretched on a scaled display.
include("${CMAKE_CURRENT_SOURCE_DIR}/../../cmake/AppManifest.cmake")
z_embed_app_manifest(${ENVIRONMENT_CHECK_TARGET})

# ZAppShell: header-only, so the /MT collector can use it even though it cannot
# link the /MD ZSlate. Provides the command-line split and the console attach
# that the CLI path needs.
target_include_directories(${ENVIRONMENT_CHECK_TARGET} PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/../../Libraries/ZAppShell/include")

source_group(TREE "${CMAKE_CURRENT_SOURCE_DIR}" FILES
    DllProbe.cpp
    DllProbe.h
    DllProbeProtocol.h
    EnvironmentCheckShell.cpp
    EnvironmentCheckGui.h
    EnvironmentCheckGui.cpp
    EnvironmentCheckCommand.cpp
    EnvironmentCheckCommand.h
    EnvironmentProbe.cpp
    EnvironmentProbe.h
    GpuSelectionProbe.cpp
    GpuSelectionProbe.h
    HardwareProbe.cpp
    HardwareProbe.h
    PeInspector.cpp
    PeInspector.h
    ReportWriter.cpp
    ReportWriter.h
)

target_compile_definitions(${ENVIRONMENT_CHECK_TARGET} PRIVATE
    WIN32_LEAN_AND_MEAN
    NOMINMAX
    UNICODE
    _UNICODE
)

target_link_libraries(${ENVIRONMENT_CHECK_TARGET} PRIVATE
    Zydis
    dxgi
    setupapi
)

# The table the UI reads at run time. Cooked here rather than shipped pre-baked
# so the CSV in resource/ stays the single source of truth and a stale .zasset
# can never outlive its source in the build tree.
if(ENVIRONMENT_CHECK_WITH_ZRUNTIME AND TARGET DataTableCook)
    add_custom_command(TARGET ${ENVIRONMENT_CHECK_TARGET} POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E make_directory
            "$<TARGET_FILE_DIR:${ENVIRONMENT_CHECK_TARGET}>/resource"
        COMMAND "$<TARGET_FILE:DataTableCook>"
            "${CMAKE_CURRENT_SOURCE_DIR}/resource/ui_strings_zh-CN.csv"
            "$<TARGET_FILE_DIR:${ENVIRONMENT_CHECK_TARGET}>/resource/ui_strings_zh-CN.zasset"
        COMMENT "Cooking localization table ui_strings_zh-CN.csv -> .zasset"
        VERBATIM
    )
    add_dependencies(${ENVIRONMENT_CHECK_TARGET} DataTableCook)
endif()

add_custom_command(TARGET ${ENVIRONMENT_CHECK_TARGET} POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${zydis_SOURCE_DIR}/LICENSE"
        "$<TARGET_FILE_DIR:${ENVIRONMENT_CHECK_TARGET}>/LICENSE-Zydis.txt"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${zycore_SOURCE_DIR}/LICENSE"
        "$<TARGET_FILE_DIR:${ENVIRONMENT_CHECK_TARGET}>/LICENSE-Zycore.txt"
    COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:${ENVIRONMENT_CHECK_TARGET}>/profiles"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "${CMAKE_CURRENT_SOURCE_DIR}/profiles/generic.ini" "$<TARGET_FILE_DIR:${ENVIRONMENT_CHECK_TARGET}>/profiles/default.ini"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "${CMAKE_CURRENT_SOURCE_DIR}/profiles/osgame.ini" "$<TARGET_FILE_DIR:${ENVIRONMENT_CHECK_TARGET}>/profiles/osgame.ini"
)

# ZRuntimeShared.dll has to sit beside the .exe: the collector links its import
# library, so a missing DLL is a failed process start, not a degraded feature.
# This is the one thing that makes the output directory no longer a single
# self-contained .exe -- the DLL is the price of using the engine's log and table
# pipeline, and with -DZENGINE_STATIC_CRT=ON it too is /MT, so the folder still
# runs on a machine with no VC redist installed.
if(ENVIRONMENT_CHECK_WITH_ZRUNTIME)
    add_custom_command(TARGET ${ENVIRONMENT_CHECK_TARGET} POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "$<TARGET_FILE:ZRuntimeShared>"
            "$<TARGET_FILE_DIR:${ENVIRONMENT_CHECK_TARGET}>"
        COMMENT "Copying ZRuntimeShared.dll next to ZEnvironmentCollector.exe"
        VERBATIM
    )
endif()

if(MSVC)
    target_compile_options(${ENVIRONMENT_CHECK_TARGET} PRIVATE
        /W4
        /permissive-
        /EHsc
        /utf-8
    )
    target_compile_options(${DLL_PROBE_TARGET} PRIVATE
        /W4
        /permissive-
        /EHsc
        /utf-8
    )
else()
    target_compile_options(${ENVIRONMENT_CHECK_TARGET} PRIVATE -Wall -Wextra -Wpedantic)
    target_compile_options(${DLL_PROBE_TARGET} PRIVATE -Wall -Wextra -Wpedantic)
endif()

# Output: <repo>/bin/Tools/<Config>/ZEnvironmentCollector/ -- its own level
# under the shared tools directory, because this tool is not one .exe: it is
# ZEnvironmentCollector.exe + ZDllLoadProbe.exe + profiles/ + LICENSE files, and
# dropping those straight into bin/Tools/<Config>/ leaves you unable to tell
# which of the four tools a stray .exe, .ini or LICENSE belongs to. The
# subdirectory is also the distribution unit: zip it and it runs.
#
# Standalone, BINARY_ROOT_DIR is undefined, so the helper derives the repo root
# by walking up to engine/CMakeLists.txt. ZDllLoadProbe goes to the SAME
# directory on purpose -- the collector re-launches it as a child process from
# its own executable directory (ToolExecutablePath()), and reads
# profiles/default.ini from there too.
#
# The name matches the source directory (engine/tools/ZEnvironmentCollector),
# not the executable, so bin/ and engine/tools/ line up one-to-one.
#
# This is the INSTALL layout -- the folder inside the archive -- so it is fixed:
# the shipped contract is "README.md + ZEnvironmentCollector\".
set(ENVIRONMENT_CHECK_OUTPUT_SUBDIR ZEnvironmentCollector)

# The BUILD layout is a separate decision, and it must NOT be one directory
# shared by every configuration. <repo>/bin/Tools/<Config>/ is common to every
# build tree of this repo, so a standalone tree and a full-tree one -- or two
# full trees differing only in CRT -- took turns overwriting the same exe, and
# `cmake --install` then faithfully shipped whichever one landed last. That is
# not a stale file: the packaged exe silently became a different build.
#
# Two axes, because either one alone still collides:
#   * backend -- engine-backed needs ZRuntimeShared.dll beside it; standalone
#                must not find one lying there;
#   * CRT     -- /MD and /MT engine-backed builds are different binaries
#                (this tool's whole point is shipping to machines with no
#                VC redist, so the two are not interchangeable).
set(_build_subdir_tag "")
if(ENVIRONMENT_CHECK_WITH_ZRUNTIME)
    set(_build_subdir_tag "-zruntime")
    if(CMAKE_MSVC_RUNTIME_LIBRARY MATCHES "DLL")
        string(APPEND _build_subdir_tag "-md")
    elseif(CMAKE_MSVC_RUNTIME_LIBRARY MATCHES "MultiThreaded")
        string(APPEND _build_subdir_tag "-mt")
    endif()
endif()
set(ENVIRONMENT_CHECK_BUILD_SUBDIR "ZEnvironmentCollector${_build_subdir_tag}")
include("${CMAKE_CURRENT_SOURCE_DIR}/../../cmake/ToolOutputDir.cmake")
z_set_tool_output_dir(${ENVIRONMENT_CHECK_TARGET} ${DLL_PROBE_TARGET}
    SUBDIR "${ENVIRONMENT_CHECK_BUILD_SUBDIR}")

# install() uses the fixed OUTPUT_SUBDIR, not the flavour-tagged build
# directory: --prefix <dir> always gives you the folder that ships, whichever
# configuration built it.
install(TARGETS ${ENVIRONMENT_CHECK_TARGET} ${DLL_PROBE_TARGET} RUNTIME
        DESTINATION "${ENVIRONMENT_CHECK_OUTPUT_SUBDIR}" COMPONENT EnvironmentCollector)
install(FILES "${zydis_SOURCE_DIR}/LICENSE" DESTINATION "${ENVIRONMENT_CHECK_OUTPUT_SUBDIR}"
        RENAME LICENSE-Zydis.txt COMPONENT EnvironmentCollector)
install(FILES "${zycore_SOURCE_DIR}/LICENSE" DESTINATION "${ENVIRONMENT_CHECK_OUTPUT_SUBDIR}"
        RENAME LICENSE-Zycore.txt COMPONENT EnvironmentCollector)
install(FILES profiles/generic.ini DESTINATION "${ENVIRONMENT_CHECK_OUTPUT_SUBDIR}/profiles"
        RENAME default.ini COMPONENT EnvironmentCollector)
install(FILES profiles/osgame.ini DESTINATION "${ENVIRONMENT_CHECK_OUTPUT_SUBDIR}/profiles"
        COMPONENT EnvironmentCollector)
# The README travels with the build: it is where the launcher contract
# (report file names, the four keys, the exit codes) is written down, and the
# person who ends up with the archive is usually not the person who cloned the
# repository.
install(FILES README.md DESTINATION "." COMPONENT EnvironmentCollector)
# Incident-side PowerShell helper: exports the FULL System/Application event
# logs and copies nearby LiveKernelReports dumps. The collector package itself
# only ships a redacted, rule-filtered subset, so this has to travel with the
# folder that a support engineer hands to the affected machine.
install(FILES collect_gpu_incident_winevents.ps1
        DESTINATION "${ENVIRONMENT_CHECK_OUTPUT_SUBDIR}" COMPONENT EnvironmentCollector)
install(FILES LICENSE-stb.txt DESTINATION "${ENVIRONMENT_CHECK_OUTPUT_SUBDIR}" COMPONENT EnvironmentCollector)
install(FILES "${CMAKE_CURRENT_SOURCE_DIR}/../../3rdparty/minizip-ng/LICENSE"
        DESTINATION "${ENVIRONMENT_CHECK_OUTPUT_SUBDIR}" RENAME LICENSE-minizip-ng.txt
        COMPONENT EnvironmentCollector)

# The engine-backed build ships two extra things: the DLL it imports, and the
# cooked localization table. The CSV goes along as well so a support engineer can
# see what the shipped table was generated from without a source checkout.
if(ENVIRONMENT_CHECK_WITH_ZRUNTIME)
    install(TARGETS ZRuntimeShared RUNTIME
            DESTINATION "${ENVIRONMENT_CHECK_OUTPUT_SUBDIR}" COMPONENT EnvironmentCollector)
    install(FILES "${CMAKE_CURRENT_SOURCE_DIR}/resource/ui_strings_zh-CN.csv"
            DESTINATION "${ENVIRONMENT_CHECK_OUTPUT_SUBDIR}/resource" COMPONENT EnvironmentCollector)
    install(FILES "$<TARGET_FILE_DIR:${ENVIRONMENT_CHECK_TARGET}>/resource/ui_strings_zh-CN.zasset"
            DESTINATION "${ENVIRONMENT_CHECK_OUTPUT_SUBDIR}/resource" COMPONENT EnvironmentCollector OPTIONAL)
endif()

# ------------------------------------------------------------------------------
# Tests
# ------------------------------------------------------------------------------
# BUILD_TESTING is the usual gate but it is unusable in a full-tree configure:
# minizip-ng force-sets it OFF in the cache to silence zlib-ng's own tests (see
# the save/restore above), and turning it back ON globally also switches on
# every 3rdparty suite (curl, Jolt, mimalloc, ...) -- none of which this build
# ever compiles, so ctest would report them all as "Unable to find executable".
# This option gates ONLY the collector's own tests.
option(ZENGINE_BUILD_ENVIRONMENT_CHECK_TESTS
       "Build the ZEnvironmentCollector test executables and register them with CTest"
       OFF)

include(CTest)
if(BUILD_TESTING OR ZENGINE_BUILD_ENVIRONMENT_CHECK_TESTS)
    add_executable(EnvironmentCollectorTests CollectionTests.cpp)
    target_link_libraries(EnvironmentCollectorTests PRIVATE ZEnvironmentCheckCore)
    if(MSVC)
        target_compile_options(EnvironmentCollectorTests PRIVATE /utf-8)
    endif()
    add_test(NAME environment_collector_core COMMAND EnvironmentCollectorTests)
    add_executable(EnvironmentPreflightTests PreflightTests.cpp)
    target_link_libraries(EnvironmentPreflightTests PRIVATE ZEnvironmentCheckCore)
    if(MSVC)
        target_compile_options(EnvironmentPreflightTests PRIVATE /utf-8)
    endif()
    add_test(NAME environment_preflight COMMAND EnvironmentPreflightTests)
    add_executable(EnvironmentCaptureTests CaptureTests.cpp)
    target_link_libraries(EnvironmentCaptureTests PRIVATE ZEnvironmentCheckCore)
    add_test(NAME environment_capture_safety COMMAND EnvironmentCaptureTests)
    add_executable(EnvironmentCaptureTestTarget CaptureTestTarget.cpp)
    add_executable(EnvironmentWerTests WerTests.cpp)
    target_link_libraries(EnvironmentWerTests PRIVATE ZEnvironmentCheckCore dbghelp)
    add_dependencies(EnvironmentWerTests EnvironmentCaptureTestTarget ${ENVIRONMENT_CHECK_TARGET})
    add_test(NAME environment_wer_safety COMMAND EnvironmentWerTests)
    foreach(testTarget EnvironmentCollectorTests EnvironmentCaptureTests EnvironmentCaptureTestTarget EnvironmentWerTests)
        # The tests live in ${CMAKE_BINARY_DIR}/bin, not beside the collector, so
        # a ZRuntimeShared import needs its own copy -- otherwise every test
        # process dies at startup with 0xc0000135 before main() runs.
        if(ENVIRONMENT_CHECK_WITH_ZRUNTIME)
            add_custom_command(TARGET ${testTarget} POST_BUILD
                COMMAND ${CMAKE_COMMAND} -E copy_if_different
                    "$<TARGET_FILE:ZRuntimeShared>"
                    "$<TARGET_FILE_DIR:${testTarget}>"
                VERBATIM
            )
        endif()
    endforeach()
    foreach(testTarget EnvironmentCaptureTests EnvironmentCaptureTestTarget EnvironmentWerTests)
        target_compile_features(${testTarget} PRIVATE cxx_std_20)
        target_compile_definitions(${testTarget} PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN UNICODE _UNICODE)
        if(MSVC)
            target_compile_options(${testTarget} PRIVATE /utf-8)
        endif()
        set_target_properties(${testTarget} PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
    endforeach()
    if(ENVIRONMENT_CHECK_WITH_ZSLATE)
        add_executable(EnvironmentCollectorUiTests CollectorUiTests.cpp)
        target_link_libraries(EnvironmentCollectorUiTests PRIVATE ZSlate)
        target_compile_features(EnvironmentCollectorUiTests PRIVATE cxx_std_20)
        target_compile_definitions(EnvironmentCollectorUiTests PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
        if(MSVC)
            target_compile_options(EnvironmentCollectorUiTests PRIVATE /utf-8)
        endif()
        add_test(NAME environment_collector_ui COMMAND EnvironmentCollectorUiTests)
    endif()
endif()
if(ENVIRONMENT_CHECK_WITH_ZSLATE)
    set(_shell_front_end "GUI + -batchmode CLI (ZSlate)")
else()
    set(_shell_front_end "-batchmode CLI only (no ZSlate)")
endif()
if(ENVIRONMENT_CHECK_WITH_ZRUNTIME)
    set(_shell_back_end "engine-backed (ZRuntimeShared: LogSystem + DataTable localization)")
else()
    set(_shell_back_end "self-contained (static bqlog + compiled-in table)")
endif()
# "no GameCore or AVX compile flags" stays true either way: ZRuntimeShared is
# linked, but no gameplay module and no -mavx/-march switch is involved.
message(STATUS "ZEnvironmentCollector configured: ${_shell_front_end}; ${_shell_back_end}; no GameCore or AVX compile flags")
if(ENVIRONMENT_CHECK_WITH_ZRUNTIME AND WIN32 AND NOT ZENGINE_STATIC_CRT)
    message(WARNING "ZEnvironmentCollector links ZRuntimeShared but the tree is not /MT "
                    "(ZENGINE_STATIC_CRT=OFF). The shipped directory will need the VC "
                    "redist present on the target machine. Reconfigure the distribution "
                    "build with -DZENGINE_STATIC_CRT=ON.")
endif()
