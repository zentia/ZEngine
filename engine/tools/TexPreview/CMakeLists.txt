# =============================================================================
# TexPreview — ZSlate UI + D3D11 rendering, three CPU block decompressors
# =============================================================================
set(TEX_PREVIEW_TARGET TexPreview)

set(TEX_PREVIEW_SOURCES
    ${CMAKE_CURRENT_SOURCE_DIR}/main.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/TexPreviewWindow.cpp
)

set(TEX_PREVIEW_HEADERS
    ${CMAKE_CURRENT_SOURCE_DIR}/TexPreviewWindow.h
)

source_group(TREE "${CMAKE_CURRENT_SOURCE_DIR}" FILES ${TEX_PREVIEW_SOURCES} ${TEX_PREVIEW_HEADERS})

if(WIN32)
    add_executable(${TEX_PREVIEW_TARGET} WIN32 ${TEX_PREVIEW_SOURCES} ${TEX_PREVIEW_HEADERS})
else()
    add_executable(${TEX_PREVIEW_TARGET} ${TEX_PREVIEW_SOURCES} ${TEX_PREVIEW_HEADERS})
endif()

set_target_properties(${TEX_PREVIEW_TARGET} PROPERTIES
    CXX_STANDARD 23
    CXX_STANDARD_REQUIRED ON
    OUTPUT_NAME "TexPreview"
    FOLDER "Engine/Tools"
)

z_set_tool_output_dir(${TEX_PREVIEW_TARGET})

# App icon: embeds resource/TexPreview.ico as IDI_ICON1 and defines IDI_ICON1 for
# every TU. No-op off Windows / when RC is unavailable / before the .ico exists.
z_embed_app_icon(${TEX_PREVIEW_TARGET})

# Per-monitor DPI v2. FSlateStandaloneApp already declares it in code; the
# manifest makes it true before main() runs, so it cannot lose to a window
# created too early.
z_embed_app_manifest(${TEX_PREVIEW_TARGET})

target_include_directories(${TEX_PREVIEW_TARGET} PRIVATE
    ${ENGINE_ROOT_DIR}/Source
    ${ENGINE_ROOT_DIR}/Source/CommonPCH
    ${ENGINE_ROOT_DIR}/Source/Runtime
    ${ENGINE_ROOT_DIR}/Libraries/ZAppShell/include
    ${ENGINE_ROOT_DIR}/Libraries/ZSlate/include
    ${CMAKE_BINARY_DIR}/Generated/ZHT/ZRuntime/Inc
    ${ENGINE_ROOT_DIR}/3rdparty/bqlog/include
    ${ENGINE_ROOT_DIR}/3rdparty/puerts/unity/native/EASTL/include
)

# Linking ZRuntime here is not viable: it publishes /WHOLEARCHIVE to static
# consumers for reflection registration, which pulls the entire render backend
# into a tool that only decodes texture blocks -- d3d12.dll, vulkan-1.dll,
# dxcompiler.dll and dxgi.dll become load-time imports and the exe cannot start
# on a machine without a Vulkan runtime / DXC. Compile the three decompressors
# directly instead; they need only astcenc, the CRT and a few headers.
target_sources(${TEX_PREVIEW_TARGET} PRIVATE
    ${ENGINE_ROOT_DIR}/Source/Runtime/Function/Render/Texture/ASTCDecompressor.cpp
    ${ENGINE_ROOT_DIR}/Source/Runtime/Function/Render/Texture/BC7Decompressor.cpp
    ${ENGINE_ROOT_DIR}/Source/Runtime/Function/Render/Texture/bc7decomp.cpp
    ${ENGINE_ROOT_DIR}/Source/Runtime/Function/Render/Texture/ETC2Decompressor.cpp
)

# ZSlate: UI framework + D3D11 render backend
# astcenc: ASTC block decoding, CPU-only static library
target_link_libraries(${TEX_PREVIEW_TARGET} PRIVATE ZSlate astcenc)

# No ZEnginePCH — PCH may include windows.h which pollutes DrawText before
# ZSlate headers can #undef it.

if(WIN32)
    target_link_libraries(${TEX_PREVIEW_TARGET} PRIVATE comdlg32 shell32 d3d11)
endif()

message(STATUS "TexPreview: ZSlate (UI+D3D11) + astcenc + three CPU decompressor TUs (no ZRuntime)")
