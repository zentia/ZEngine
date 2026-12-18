// =============================================================================
// ZHostAbiSmokeTest -- ZHOST_ABI_SPEC.md §10 的 A1 / A2 与契约回归
// -----------------------------------------------------------------------------
// A1  ABI major 不匹配 → 拒绝加载、日志含双方版本、不产生任何实例
// A2  ZPluginLoad 无副作用：无 RHI / 窗口 / 主循环 / 项目 / 引擎系统初始化
//
// ★ A2 的主证据是 **链接期** 的：本 target 只编译 ZHostAbiSmokeTest.cpp +
//   ZHostPlugin.cpp，include root 只是 engine/Source，不链接 ZRuntime、
//   ZSlate 或任何 3rdparty。ZHostPlugin.cpp 里只要出现一次 RenderSystem /
//   WindowSystem / AssetManager 的引用，这个 exe 立刻 LNK2019。运行时
//   ZHost_GetDiagnostics 的 startup_audit_bits == 0 只是补充自证。
//
// 纯 CPU / 无 GPU / 无项目 / 无窗口，可在 headless CI 上跑。
// 拥有 main()；已在 Runtime/CMakeLists.txt 里从 GLOB_RECURSE 中 carve out。
// =============================================================================

#include "Runtime/Host/ZHostABI.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

namespace
{
    int         g_checks = 0;
    int         g_failures = 0;
    std::vector<std::string> g_log_lines;

    void Check(bool in_condition, const char* in_name)
    {
        ++g_checks;
        if (in_condition)
        {
            std::fprintf(stdout, "  [ ok ] %s\n", in_name);
        }
        else
        {
            std::fprintf(stderr, "  [FAIL] %s\n", in_name);
            ++g_failures;
        }
    }

    void CaptureLog(void*, int in_level, const char* in_category, const char* in_message)
    {
        (void)in_level;
        g_log_lines.push_back(std::string(in_category != nullptr ? in_category : "") + ": " +
                              (in_message != nullptr ? in_message : ""));
    }

    bool AnyLogContains(const char* in_needle)
    {
        for (const std::string& line : g_log_lines)
        {
            if (line.find(in_needle) != std::string::npos)
            {
                return true;
            }
        }
        return false;
    }

    ZHostDesc MakeDesc(uint32_t in_abi = ZHOST_ABI_VERSION,
                       uint64_t in_caps_bits = 0,
                       int in_tier = ZTier_Auto)
    {
        ZHostDesc desc = {};
        desc.struct_size = sizeof(ZHostDesc);
        desc.abi_version = in_abi;
        desc.host_id = "zhost-smoke-test";
        desc.host_version = "1.0.0";
        desc.plugin_version = "0.1.0";
        desc.graphics_api = ZGraphics_D3D12;
        desc.requested_tier = in_tier;
        desc.caps.struct_size = sizeof(ZCapabilities);
        desc.caps.abi_version = ZHOST_ABI_VERSION;
        desc.caps.bits = in_caps_bits;
        desc.caps.max_texture_size = 4096;
        desc.native_window = nullptr;
        desc.writable_dir_utf8 = nullptr;
        desc.log_cb = &CaptureLog;
        desc.log_userdata = nullptr;
        return desc;
    }

    ZHostDiag MakeDiagSlot()
    {
        ZHostDiag diag = {};
        diag.struct_size = sizeof(ZHostDiag);
        diag.abi_version = ZHOST_ABI_VERSION;
        return diag;
    }

    ZInterfaceGUID GuidFor(const char* in_name)
    {
        ZInterfaceGUID guid = {};
        const ZResult result = ZHost_ComputeInterfaceGUID(in_name, &guid);
        Check(result == ZResult_OK, "GuidFor: ComputeInterfaceGUID succeeds");
        return guid;
    }

    ZInterfaceDesc MakeInterfaceDesc(const char* in_name, ZThreadAffinity in_affinity)
    {
        ZInterfaceDesc desc = {};
        desc.struct_size = sizeof(ZInterfaceDesc);
        desc.abi_version = ZHOST_ABI_VERSION;
        desc.guid = GuidFor(in_name);
        desc.revision = 1;
        desc.affinity = in_affinity;
        desc.name = in_name;
        return desc;
    }

    int  g_event_count = 0;
    int  g_last_event_id = -1;
    void OnRenderEvent(void*, int in_event_id, void*)
    {
        ++g_event_count;
        g_last_event_id = in_event_id;
    }

    // ---- A1 -----------------------------------------------------------------
    void TestAbiMismatch()
    {
        std::fprintf(stdout, "\n[A1] ABI major mismatch is refused\n");
        g_log_lines.clear();

        ZHostDesc desc = MakeDesc(ZHOST_ABI_ENCODE(1, 0, 0));
        ZHandle host = reinterpret_cast<ZHandle>(static_cast<uintptr_t>(0x1));  // 哨兵
        const ZResult result = ZPluginLoad(&desc, &host);

        Check(result == ZResult_AbiMismatch, "A1.1 load returns ZResult_AbiMismatch");
        Check(host == nullptr, "A1.2 out_host is cleared on rejection");

        const char* error = ZPlugin_GetLastError(nullptr);
        Check(std::strstr(error, "zhost-smoke-test") != nullptr,
              "A1.3 error string carries host_id for attribution");
        Check(std::strstr(error, "host_abi_major=1") != nullptr &&
                  std::strstr(error, "plugin_abi_major=0") != nullptr,
              "A1.4 error string carries both ABI majors");
        Check(AnyLogContains("ABI mismatch"), "A1.5 host log callback got the rejection");

        ZHostDiag diag = MakeDiagSlot();
        Check(ZHost_GetDiagnostics(nullptr, &diag) == ZResult_OK &&
                  diag.live_instance_count == 0,
              "A1.6 rejection created no plugin instance (no GPU resources created)");
    }

    // ---- A2 -----------------------------------------------------------------
    // in_host 由调用方持有，本函数不卸载。
    void TestNoSideEffects(ZHandle in_host, const ZHostDesc& in_desc)
    {
        std::fprintf(stdout, "\n[A2] ZPluginLoad has no engine side effects\n");

        ZHostDiag diag = MakeDiagSlot();
        Check(ZHost_GetDiagnostics(in_host, &diag) == ZResult_OK,
              "A2.1 diagnostics readable");
        Check(diag.startup_audit_bits == ZStartup_None,
              "A2.2 startup_audit_bits == 0 (no RHI/window/main loop/project/scripting/assets/log)");
        Check(diag.live_instance_count == 1, "A2.3 exactly one live instance");
        Check(diag.interface_count >= 2, "A2.4 built-in interfaces registered");
        Check(diag.selected_tier == ZTier_C,
              "A2.5 skeleton degrades to Tier C instead of claiming GPU rendering");

        const ZInterfaceGUID device_guid = GuidFor("ZHost.GraphicsDevice");
        Check(ZHost_GetInterface(in_host, device_guid) == nullptr,
              "A2.6 no graphics-device interface was created or borrowed");

        ZCapabilities caps = {};
        caps.struct_size = sizeof(ZCapabilities);
        Check(ZHost_QueryCapabilities(in_host, &caps) == ZResult_OK &&
                  caps.bits == in_desc.caps.bits,
              "A2.7 capabilities are exactly what the host reported (we invented none)");
        Check(caps.max_texture_size == 4096, "A2.8 numeric capability round-trips");

        const char* info = ZPlugin_GetInfo();
        Check(std::strstr(info, "\"systems_initialized\":[]") != nullptr,
              "A2.9 GetInfo self-reports an empty system slice");
    }

    // ---- B: contract regressions -------------------------------------------
    void TestVersionsAndGuids()
    {
        std::fprintf(stdout, "\n[B1] ABI version and GUID registry\n");
        Check(ZPlugin_GetAbiVersion() == ZHOST_ABI_VERSION, "B1.1 GetAbiVersion matches header");
        Check(ZHOST_ABI_GET_MAJOR(ZHOST_ABI_VERSION) == 0 &&
                  ZHOST_ABI_GET_MINOR(ZHOST_ABI_VERSION) == 1,
              "B1.2 major/minor decoding");

        const ZInterfaceGUID first = GuidFor("ZHost.Core");
        const ZInterfaceGUID again = GuidFor("ZHost.Core");
        const ZInterfaceGUID other = GuidFor("ZHost.Different");
        Check(first.high == again.high && first.low == again.low,
              "B1.3 GUID is deterministic for the same name");
        Check(!(first.high == other.high && first.low == other.low),
              "B1.4 different names produce different GUIDs");
        Check(first.high != 0 || first.low != 0, "B1.5 GUID is non-zero");
        Check(ZHost_ComputeInterfaceGUID(nullptr, nullptr) == ZResult_BadArgument,
              "B1.6 null GUID arguments are rejected");
    }

    void TestInterfaceRegistry(ZHandle in_host)
    {
        std::fprintf(stdout, "\n[B2] bidirectional interface registry\n");
        const unsigned before = ZHost_InterfaceCount(in_host);

        static const uint32_t sentinel[2] = {sizeof(uint32_t) * 2, 0xCAFEBABEu};
        ZInterfaceDesc desc = MakeInterfaceDesc("ZHost.TestCustom", ZThread_Render);
        Check(ZHost_RegisterInterface(in_host, &desc, sentinel) == ZResult_OK,
              "B2.1 host can register an interface");
        Check(ZHost_InterfaceCount(in_host) == before + 1,
              "B2.2 interface count grows by one");
        Check(ZHost_GetInterface(in_host, GuidFor("ZHost.TestCustom")) == sentinel,
              "B2.3 GetInterface returns the exact registered vtable");

        // 同 GUID 覆盖：count 不应重复增长（Unity RegisterInterface 语义）。
        static const uint32_t replacement[2] = {sizeof(uint32_t) * 2, 0x12345678u};
        Check(ZHost_RegisterInterface(in_host, &desc, replacement) == ZResult_OK,
              "B2.4 re-registering the same GUID succeeds");
        Check(ZHost_InterfaceCount(in_host) == before + 1,
              "B2.5 re-registration overwrites instead of duplicating");
        Check(ZHost_GetInterface(in_host, GuidFor("ZHost.TestCustom")) == replacement,
              "B2.6 replaced vtable is visible");

        ZInterfaceDesc out = {};
        out.struct_size = sizeof(ZInterfaceDesc);
        const ZResult at_result = ZHost_InterfaceAt(in_host, before, &out);
        Check(at_result == ZResult_OK && out.affinity == ZThread_Render &&
                  std::strcmp(out.name, "ZHost.TestCustom") == 0,
              "B2.7 InterfaceAt round-trips affinity and a copied UTF-8 name");
        Check(ZHost_InterfaceAt(in_host, 9999, &out) == ZResult_BadArgument,
              "B2.8 out-of-range index is a clean error");
        Check(ZHost_GetInterface(in_host, GuidFor("ZHost.NotRegistered")) == nullptr,
              "B2.9 unknown GUID returns nullptr (host must degrade, not crash)");
    }

    void TestStructSizeAndMinor()
    {
        std::fprintf(stdout, "\n[B3] struct_size / minor version negotiation\n");
        ZHostDesc desc = MakeDesc();
        desc.struct_size = 8;  // 明显过小
        ZHandle host = nullptr;
        Check(ZPluginLoad(&desc, &host) == ZResult_BadArgument && host == nullptr,
              "B3.1 undersized struct_size is rejected before any field is read");

        // 模拟"未来宿主"：尾部追加字段 + minor 更新，仍应成功。
        struct ZFutureHostDesc
        {
            ZHostDesc base;
            uint64_t future_field[4];
        };
        ZFutureHostDesc future = {};
        future.base = MakeDesc(ZHOST_ABI_ENCODE(0, 9, 0));
        future.base.struct_size = sizeof(ZFutureHostDesc);
        Check(ZPluginLoad(&future.base, &host) == ZResult_OK && host != nullptr,
              "B3.2 larger struct_size + newer minor still loads (trailing fields ignored)");
        Check(ZPluginUnload(host) == ZResult_OK, "B3.3 future host unloads cleanly");
    }

    void TestRenderEventDispatch(ZHandle in_host)
    {
        std::fprintf(stdout, "\n[B4] render event dispatch via the GUID registry\n");
        g_event_count = 0;
        g_last_event_id = -1;

        ZRenderEventHandlerVTable handler = {};
        handler.vtable_size = sizeof(ZRenderEventHandlerVTable);
        handler.revision = 1;
        handler.on_event = &OnRenderEvent;
        handler.userdata = nullptr;
        ZInterfaceDesc desc = MakeInterfaceDesc("ZHost.RenderEventHandler", ZThread_Render);
        Check(ZHost_RegisterInterface(in_host, &desc, &handler) == ZResult_OK,
              "B4.1 render handler registered");

        const ZRenderEventAndDataFunc event_func = ZRender_GetEventAndDataFunc();
        Check(event_func != nullptr, "B4.2 GetEventAndDataFunc is exported");
        event_func(42, in_host);
        Check(g_event_count == 1 && g_last_event_id == 42,
              "B4.3 event reaches the handler with the right id and the host handle");

        // 未注册 handler 的实例：事件必须被明确丢弃并留下可查的错误，不能静默。
        ZHostDesc second = MakeDesc();
        ZHandle bare_host = nullptr;
        Check(ZPluginLoad(&second, &bare_host) == ZResult_OK,
              "B4.4 second instance created");
        event_func(7, bare_host);
        Check(std::strstr(ZPlugin_GetLastError(nullptr), "dropped") != nullptr,
              "B4.5 dropped event is reported, not silently swallowed");
        Check(ZPluginUnload(bare_host) == ZResult_OK, "B4.6 second instance unloads");
    }

    void TestRequirementsAndErrors()
    {
        std::fprintf(stdout, "\n[B5] requirements, error codes, thread-local errors\n");
        ZCapabilities required = {};
        required.struct_size = sizeof(ZCapabilities);
        ZCapabilities optional = {};
        optional.struct_size = sizeof(ZCapabilities);
        required.bits = 0xFFFFFFFFFFFFFFFFULL;
        optional.bits = 0xFFFFFFFFFFFFFFFFULL;
        Check(ZPlugin_QueryRequirements("zengine.ocean", &required, &optional) ==
                  ZResult_InterfaceNotFound,
              "B5.1 v0.1 has no registered effects (explicit 'not registered')");
        Check(required.bits == 0 && optional.bits == 0,
              "B5.2 out params are zeroed on failure (no uninitialised memory)");
        Check(ZPlugin_QueryRequirements(nullptr, &required, &optional) == ZResult_BadArgument,
              "B5.3 null effect id is rejected");

        Check(ZPluginUnload(nullptr) == ZResult_NotLoaded, "B5.4 Unload(nullptr) is safe");
        ZHostDiag diag = MakeDiagSlot();
        Check(ZHost_GetDiagnostics(nullptr, &diag) == ZResult_OK,
              "B5.5 diagnostics work without a handle (used by A1)");

        // 错误串必须是 thread_local：子线程的错误不能覆盖主线程的。
        ZHandle unused = nullptr;
        (void)ZPluginLoad(nullptr, &unused);
        const std::string main_error = ZPlugin_GetLastError(nullptr);
        std::string child_error;
        std::thread worker([&child_error]()
        {
            ZHandle local = nullptr;
            (void)ZPlugin_QueryRequirements(nullptr, nullptr, nullptr);
            child_error = ZPlugin_GetLastError(nullptr);
            (void)local;
        });
        worker.join();
        Check(std::strstr(ZPlugin_GetLastError(nullptr), "ZPluginLoad") != nullptr,
              "B5.6 main-thread error survives a worker thread's error");
        Check(child_error.find("QueryRequirements") != std::string::npos,
              "B5.7 worker thread has its own error string");
        Check(main_error.find("ZPluginLoad") != std::string::npos,
              "B5.8 main error was captured before the worker ran");
    }

    void TestLifecycle(ZHandle in_host)
    {
        std::fprintf(stdout, "\n[B6] multi-instance lifecycle\n");
        ZHostDesc desc = MakeDesc();
        ZHandle extra = nullptr;
        Check(ZPluginLoad(&desc, &extra) == ZResult_OK && extra != nullptr && extra != in_host,
              "B6.1 a second independent instance can be loaded (no global singleton)");
        ZHostDiag diag = MakeDiagSlot();
        (void)ZHost_GetDiagnostics(in_host, &diag);
        Check(diag.live_instance_count == 2, "B6.2 live instance count is 2");
        Check(ZPluginUnload(extra) == ZResult_OK, "B6.3 extra instance unloads");
        (void)ZHost_GetDiagnostics(in_host, &diag);
        Check(diag.live_instance_count == 1, "B6.4 live instance count returns to 1");
    }
}  // namespace

int main()
{
    std::fprintf(stdout, "ZHostAbiSmokeTest -- doc/plugin/ZHOST_ABI_SPEC.md §10\n");

    TestAbiMismatch();
    TestVersionsAndGuids();

    ZHostDesc desc = MakeDesc();
    ZHandle host = nullptr;
    const ZResult load_result = ZPluginLoad(&desc, &host);
    Check(load_result == ZResult_OK && host != nullptr, "setup: ZPluginLoad succeeds");
    if (load_result != ZResult_OK || host == nullptr)
    {
        std::fprintf(stderr, "aborting: cannot load plugin, last error = %s\n",
                     ZPlugin_GetLastError(nullptr));
        return EXIT_FAILURE;
    }

    TestNoSideEffects(host, desc);
    TestInterfaceRegistry(host);
    TestStructSizeAndMinor();
    TestRenderEventDispatch(host);
    TestRequirementsAndErrors();
    TestLifecycle(host);

    Check(ZPluginUnload(host) == ZResult_OK, "teardown: primary instance unloads");
    ZHostDiag final_diag = MakeDiagSlot();
    (void)ZHost_GetDiagnostics(nullptr, &final_diag);
    Check(final_diag.live_instance_count == 0, "teardown: no leaked instances");

    std::fprintf(stdout, "\n%d checks, %d failures\n", g_checks, g_failures);
    return g_failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
