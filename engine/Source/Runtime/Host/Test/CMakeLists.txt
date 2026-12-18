# =====================================================================
# ZHost ABI v0.1 smoke test + cross-language host probe.
#
# 规格：doc/plugin/ZHOST_ABI_SPEC.md §10（A1/A2）
#
# "own main()" / side-target pattern：ZHostAbiSmokeTest.cpp 拥有 main()，
# 必须从 ZRuntime 的 GLOB_RECURSE 里 carve out（Runtime/CMakeLists.txt），
# 否则 /WHOLEARCHIVE 会把 main() 拖进每个消费 exe（LNK2005）。
#
# ★ 这里两个 target 都只编译 ZHostPlugin.cpp，不链接 ZRuntime / ZSlate /
#   任何 3rdparty。这是 A2「ZPluginLoad 无引擎副作用」的链接期证据：
#   能力切片的实现若引用了任一引擎系统，这两个 target 立刻链接失败。
#
#   cmake -B build -DZENGINE_BUILD_HOST_ABI_SMOKE_TEST=ON
#   cmake --build build --config Debug --target ZHostAbiSmokeTest ZHostAbiProbe
#   ctest --test-dir build -C Debug -R ZHostAbi
# =====================================================================

option(ZENGINE_BUILD_HOST_ABI_SMOKE_TEST
       "Build the ZHost ABI smoke test and the Python ctypes host probe"
       OFF)

if(NOT ZENGINE_BUILD_HOST_ABI_SMOKE_TEST)
    return()
endif()

set(ZHOST_PLUGIN_SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/../ZHostPlugin.cpp")

# ---- Native contract test ----------------------------------------------------
add_executable(ZHostAbiSmokeTest
    ZHostAbiSmokeTest.cpp
    ${ZHOST_PLUGIN_SOURCE}
)
set_target_properties(ZHostAbiSmokeTest PROPERTIES
    CXX_STANDARD 23
    FOLDER "Engine/Tests"
)
target_include_directories(ZHostAbiSmokeTest PRIVATE
    ${ENGINE_ROOT_DIR}/Source
)
if(MSVC)
    target_compile_options(ZHostAbiSmokeTest PRIVATE /W4)
endif()
add_test(NAME ZHostAbiSmokeTest COMMAND ZHostAbiSmokeTest)

# ---- Cross-language host probe (P1 / Blender Python 线的最小验证) ------------
# 单独编一个只含 ZHostPlugin.cpp 的 SHARED 库，让 Python ctypes 在 **没有
# Unity / Blender / GPU** 的情况下证明「另一种语言只靠 C ABI 就能加载插件」。
# 不复用 ZRuntimeShared.dll 是为了保持 A2 的链接期证据：探针里只有一个 TU。
add_library(ZHostAbiProbe SHARED ${ZHOST_PLUGIN_SOURCE})
set_target_properties(ZHostAbiProbe PROPERTIES
    CXX_STANDARD 23
    FOLDER "Engine/Tests/Probes"
)
target_compile_definitions(ZHostAbiProbe PRIVATE ZHOST_ABI_BUILD_SHARED)
target_include_directories(ZHostAbiProbe PRIVATE
    ${ENGINE_ROOT_DIR}/Source
)
if(MSVC)
    target_compile_options(ZHostAbiProbe PRIVATE /W4)
endif()

# 没有 Python 解释器时降级为"不注册该测试"，而不是让 CI 失败
# （AGENTS.md §3：smoke test 缺条件时 degrade，不要 fail）。
find_package(Python3 COMPONENTS Interpreter QUIET)
if(Python3_Interpreter_FOUND)
    add_test(NAME ZHostAbiPythonProbe
             COMMAND ${Python3_EXECUTABLE}
                     ${CMAKE_CURRENT_SOURCE_DIR}/zhost_ctypes_probe.py
                     $<TARGET_FILE:ZHostAbiProbe>)
    message(STATUS "ZHost ABI: Python ctypes probe registered (${Python3_EXECUTABLE})")

    # ---- A6: generated bindings must be byte-identical to the header ----------
    # 真源只有一个（Runtime/Host/ZHostABI.h）。改了头却忘了重跑生成器，
    # 这个 test 会失败；改了生成物却没改头，同样失败。
    set(ZHT_TOOL_ROOT "${ENGINE_ROOT_DIR}/tools/ZHeaderTool")
    set(ZHT_REPO_ROOT "${ENGINE_ROOT_DIR}/..")
    add_test(NAME ZHostAbiBindingsCheck
             COMMAND ${Python3_EXECUTABLE} ${ZHT_TOOL_ROOT}/ZHeaderTool.py bindings
                 --header ${CMAKE_CURRENT_SOURCE_DIR}/../ZHostABI.h
                 --csharp ${ZHT_REPO_ROOT}/integration/unity/com.zengine.host/Runtime/ZHostABI.generated.cs
                 --python ${ZHT_REPO_ROOT}/integration/blender/zengine_host/zhost_abi_generated.py
                 --python ${CMAKE_CURRENT_SOURCE_DIR}/zhost_abi_generated.py
                 --typescript ${ZHT_REPO_ROOT}/integration/bindings/zhost_abi.d.ts
                 --gdscript ${ZHT_REPO_ROOT}/integration/bindings/zhost_abi.gd
                 --mcp ${ZHT_REPO_ROOT}/integration/bindings/zhost_abi.tools.json
                 --ir ${ZHT_REPO_ROOT}/integration/bindings/zhost_abi.ir.json
                 --check)
    # -p 只跑 A6 新增的测试：ZHeaderTool 的既有 codegen 测试有独立于本
    # 门禁的失败，不应让 ABI 绑定检查被它们污染。
    add_test(NAME ZHostAbiBindingsUnitTests
             COMMAND ${Python3_EXECUTABLE} -m unittest discover
                     -s ${ZHT_TOOL_ROOT}/tests -p test_abi_bindings.py -v)
else()
    message(STATUS "ZHost ABI: Python3 not found; ctypes probe skipped (degraded, not failed)")
endif()

message(STATUS "Configured ZHost ABI v0.1 smoke-test targets")
