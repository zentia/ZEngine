# =====================================================================
# ZEngineHost.dll -- Unity UPM 包的 native 二进制（A3）
#
# 独立 CMake 工程，不挂进主构建树：源码放在 integration/ 下，避免被
# engine/Source/Runtime/CMakeLists.txt 的 GLOB_RECURSE 扫进 ZRuntime。
#
#   cmake -S integration/unity/native -B build/unity-host
#   cmake --build build/unity-host --config Release
#   ctest --test-dir build/unity-host -C Release --output-on-failure
#
# 构建后 POST_BUILD 把 DLL 拷进
# ../com.zengine.host/Plugins/Windows/x86_64/ZEngineHost.dll，
# Unity 导入 UPM 包时即可直接 [DllImport("ZEngineHost")]。
#
# ★ DLL 是二进制产物，不提交到仓库；包内 Plugins 目录只放 README 说明，
#   使用者需先跑上面的构建命令。
# =====================================================================

cmake_minimum_required(VERSION 3.20)
project(ZUnityHost LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
enable_testing()

get_filename_component(ZENGINE_ROOT
    "${CMAKE_CURRENT_SOURCE_DIR}/../../.." ABSOLUTE)
set(ZHOST_PLUGIN_CPP
    "${ZENGINE_ROOT}/engine/Source/Runtime/Host/ZHostPlugin.cpp")
set(ZENGINE_SOURCE_ROOT "${ZENGINE_ROOT}/engine/Source")
set(UPM_PLUGIN_DIR
    "${CMAKE_CURRENT_SOURCE_DIR}/../com.zengine.host/Plugins/Windows/x86_64")

if(NOT EXISTS "${ZHOST_PLUGIN_CPP}")
    message(FATAL_ERROR "ZHostPlugin.cpp not found at ${ZHOST_PLUGIN_CPP}")
endif()

# ---- Unity 宿主 DLL ----------------------------------------------------------
add_library(ZEngineHost SHARED
    ZUnityBridge.cpp
    ${ZHOST_PLUGIN_CPP}
)
target_include_directories(ZEngineHost PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}"
    "${ZENGINE_SOURCE_ROOT}"
)
target_compile_definitions(ZEngineHost PRIVATE
    ZHOST_ABI_BUILD_SHARED     # 导出 ZHost_* / ZPlugin*
    ZUNITY_BRIDGE_EXPORTS      # 导出 UnityPluginLoad/Unload + ZUnityBridge_*
)
set_target_properties(ZEngineHost PROPERTIES
    OUTPUT_NAME "ZEngineHost"
    CXX_STANDARD 23
)
if(MSVC)
    target_compile_options(ZEngineHost PRIVATE /W4)
endif()

# 不管 Debug/Release/多配置 generator，都把 DLL 拷到 Unity 期望的固定路径。
add_custom_command(TARGET ZEngineHost POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E make_directory "${UPM_PLUGIN_DIR}"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "$<TARGET_FILE:ZEngineHost>" "${UPM_PLUGIN_DIR}/ZEngineHost.dll"
    COMMENT "Copying ZEngineHost.dll into the UPM package Plugins folder"
)

# ---- 离线 smoke test（模拟 Unity 加载 + CommandBuffer 事件序列）---------------
add_executable(ZUnityBridgeSmokeTest
    ZUnityBridgeSmokeTest.cpp
    ZUnityBridge.cpp
    ${ZHOST_PLUGIN_CPP}
)
target_include_directories(ZUnityBridgeSmokeTest PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}"
    "${ZENGINE_SOURCE_ROOT}"
)
set_target_properties(ZUnityBridgeSmokeTest PROPERTIES CXX_STANDARD 23)
if(MSVC)
    target_compile_options(ZUnityBridgeSmokeTest PRIVATE /W4)
endif()
add_test(NAME ZUnityBridgeSmokeTest COMMAND ZUnityBridgeSmokeTest)

# ---- A3-render：WARP D3D12 离线验证 ------------------------------------------
# 假 IUnityInterfaces + 真实 WARP 设备，验证「向宿主当前 command list 追加
# 绘制命令」并读回像素。测试内部在没有 WARP 适配器时打印 SKIP 并降级通过，
# 纯 CPU 的 GUID / Tier A / 纹理借用 / 回调计数检查仍然执行。
if(MSVC)
    add_executable(ZUnityRenderSmokeTest
        ZUnityRenderSmokeTest.cpp
        ZUnityBridge.cpp
        ${ZHOST_PLUGIN_CPP}
    )
    target_include_directories(ZUnityRenderSmokeTest PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}"
        "${ZENGINE_SOURCE_ROOT}"
    )
    target_link_libraries(ZUnityRenderSmokeTest PRIVATE d3d12.lib dxgi.lib)
    set_target_properties(ZUnityRenderSmokeTest PROPERTIES CXX_STANDARD 23)
    target_compile_options(ZUnityRenderSmokeTest PRIVATE /W4)
    add_test(NAME ZUnityRenderSmokeTest COMMAND ZUnityRenderSmokeTest)

    # 叠加式输出：借宿主 depth/normal/color -> 独立 output RT -> 读回验证
    # 宿主输入纹理未被修改（EFFECT_PACKAGE_SPEC.md §8）。
    add_executable(ZUnityOverlaySmokeTest
        ZUnityOverlaySmokeTest.cpp
        ZUnityBridge.cpp
        ${ZHOST_PLUGIN_CPP}
    )
    target_include_directories(ZUnityOverlaySmokeTest PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}"
        "${ZENGINE_SOURCE_ROOT}"
    )
    target_link_libraries(ZUnityOverlaySmokeTest PRIVATE d3d12.lib dxgi.lib)
    set_target_properties(ZUnityOverlaySmokeTest PROPERTIES CXX_STANDARD 23)
    target_compile_options(ZUnityOverlaySmokeTest PRIVATE /W4)
    add_test(NAME ZUnityOverlaySmokeTest COMMAND ZUnityOverlaySmokeTest)
else()
    message(STATUS "ZUnityHost: WARP render smoke tests skipped (MSVC/Windows only)")
endif()

message(STATUS "ZUnityHost: UPM plugin dir = ${UPM_PLUGIN_DIR}")
