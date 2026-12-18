// =============================================================================
// ZHostPlugin.cpp -- ZHost ABI v0.1 骨架实现
// -----------------------------------------------------------------------------
// 规格：doc/plugin/ZHOST_ABI_SPEC.md
//
// ★ 这个 TU 是「能力切片」的实体：只依赖 C++ 标准库 + ZHostABI.h，
//   不 include 任何引擎系统头、不链接 ZRuntime、不创建 GPU device / 窗口 /
//   主循环 / 项目。ZPluginLoad 只建立接口注册表与宿主描述的最小状态。
//   这是 ZHOST_ABI_SPEC.md §10 A2 的链接期证据来源。
//
//   等 P1 需要真正的能力时，再按 ZRuntime_ToolInit() 的尺度
//   （Runtime/ZEngineApi/ZEngineToolApi.h）挂最小系统切片；不要把这个 TU
//   变成第二个 ZRuntime 入口。
// =============================================================================

#include "Runtime/Host/ZHostABI.h"

#include <atomic>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <new>
#include <string>
#include <unordered_set>
#include <vector>

// -----------------------------------------------------------------------------
// 实例状态。头里是 `typedef struct ZHostInstance* ZHandle`（不完整类型），
// 定义只在这个 TU 内可见，宿主永远拿不到布局。
//
// 接口条目单独定义：name_copy 是 std::string，短字符串走 SSO 时其缓冲就在
// 对象内部 —— 若把 `desc.name` 指进 name_copy，再 push_back/move 进 vector
// 会让指针悬垂。所以 desc.name 恒为 nullptr，ZHost_InterfaceAt 输出时才
// 从当前条目的 name_copy 取指针。
// -----------------------------------------------------------------------------
struct ZHostInterfaceEntry
{
    ZInterfaceDesc desc = {};
    const void* vtable = nullptr;
    std::string name_copy;
};

struct ZHostInstance
{
    std::mutex mutex;
    std::vector<ZHostInterfaceEntry> interfaces;
    std::string host_id;
    std::string host_version;
    std::string plugin_version;
    ZGraphicsAPI graphics_api = ZGraphics_None;
    int requested_tier = ZTier_Auto;
    int selected_tier = ZTier_C;
    ZCapabilities caps = {};
    uint64_t startup_audit_bits = ZStartup_None;
    void (*log_cb)(void*, int, const char*, const char*) = nullptr;
    void* log_userdata = nullptr;
    bool loaded = false;
    uint64_t dispatch_count = 0;
};

// 纹理视图：只保存宿主给的句柄描述，**不拥有**任何 GPU 资源。
struct ZTextureView
{
    ZTextureDesc desc;
};

namespace
{
    // 句柄表让已 Release 的 ZTextureHandle 得到明确的 BadArgument，
    // 而不是解引用野指针（外部宿主很容易误用旧句柄）。这是句柄注册表，
    // 不承载实例状态，不违反 §1.8。
    std::mutex g_texture_mutex;
    std::unordered_set<ZTextureView*> g_texture_views;
}

namespace
{
    // -------------------------------------------------------------------------
    // GUID：FNV-1a 64×2，沿用 AGENTS.md §2.1 的确定性方案（同一名字恒等）。
    // 两个不同的 basis 产生 high / low，避免 high 与 low 相同造成退化。
    // -------------------------------------------------------------------------
    constexpr uint64_t k_fnv_offset_basis  = 14695981039346656037ULL;
    constexpr uint64_t k_fnv_prime         = 1099511628211ULL;
    constexpr uint64_t k_second_basis_salt = 0x9E3779B97F4A7C15ULL;

    uint64_t fnv1a64(const char* in_text, uint64_t in_basis)
    {
        uint64_t hash = in_basis;
        const unsigned char* cursor = reinterpret_cast<const unsigned char*>(in_text);
        while (*cursor != 0)
        {
            hash ^= static_cast<uint64_t>(*cursor);
            hash *= k_fnv_prime;
            ++cursor;
        }
        return hash;
    }

    ZInterfaceGUID compute_guid(const char* in_name)
    {
        ZInterfaceGUID guid = {};
        guid.high = fnv1a64(in_name, k_fnv_offset_basis);
        guid.low  = fnv1a64(in_name, k_fnv_offset_basis ^ k_second_basis_salt);
        return guid;
    }

    bool guid_equals(ZInterfaceGUID in_left, ZInterfaceGUID in_right)
    {
        return in_left.high == in_right.high && in_left.low == in_right.low;
    }

    // -------------------------------------------------------------------------
    // 线程局部错误串。返回指针归实现所有，调用方复制、不释放（§1.5）。
    // 用 char 数组而非 std::string，避免 TLS 析构顺序问题。
    // -------------------------------------------------------------------------
    thread_local char g_last_error[512] = {};

    void set_last_error(const char* in_format, ...)
    {
        va_list args;
        va_start(args, in_format);
        std::vsnprintf(g_last_error, sizeof(g_last_error), in_format, args);
        va_end(args);
        g_last_error[sizeof(g_last_error) - 1] = '\0';
    }

    void clear_last_error()
    {
        g_last_error[0] = '\0';
    }

    void emit_log(const ZHostInstance* in_host, int in_level,
                  const char* in_category, const char* in_format, ...)
    {
        if (in_host == nullptr || in_host->log_cb == nullptr)
        {
            return;
        }
        char buffer[512];
        va_list args;
        va_start(args, in_format);
        std::vsnprintf(buffer, sizeof(buffer), in_format, args);
        va_end(args);
        buffer[sizeof(buffer) - 1] = '\0';
        in_host->log_cb(in_host->log_userdata, in_level, in_category, buffer);
    }

    // 加载失败时还没有实例，直接借用 desc 的日志回调发一条归因消息。
    void emit_preload_log(const ZHostDesc* in_desc, int in_level,
                          const char* in_category, const char* in_message)
    {
        if (in_desc != nullptr && in_desc->log_cb != nullptr)
        {
            in_desc->log_cb(in_desc->log_userdata, in_level, in_category, in_message);
        }
    }

    std::atomic<uint32_t> g_live_instance_count{0};

    // -------------------------------------------------------------------------
    // 内置接口：让宿主一加载就能枚举到插件提供的能力。vtable 只承载描述
    // 信息，不做跨模块函数调用（避免 C/C++ linkage 细节泄漏到契约里）；
    // 渲染事件 handler 的 vtable 是唯一的回调例外。
    // -------------------------------------------------------------------------
    struct ZCoreInterfaceVTable
    {
        uint32_t    vtable_size;
        uint32_t    abi_version;
        const char* implementation;
    };

    const ZCoreInterfaceVTable g_core_vtable = {
        sizeof(ZCoreInterfaceVTable), ZHOST_ABI_VERSION, "ZHost ABI v0.1 skeleton"
    };

    struct ZCapabilitiesInterfaceVTable
    {
        uint32_t    vtable_size;
        uint32_t    abi_version;
        const char* provider;
    };

    const ZCapabilitiesInterfaceVTable g_capabilities_vtable = {
        sizeof(ZCapabilitiesInterfaceVTable), ZHOST_ABI_VERSION, "host-reported"
    };

    constexpr const char* k_core_interface_name         = "ZHost.Core";
    constexpr const char* k_capabilities_interface_name = "ZHost.Capabilities";
    constexpr const char* k_render_handler_name         = "ZHost.RenderEventHandler";

    bool is_valid_handle(ZHandle in_host)
    {
        if (in_host == nullptr || !in_host->loaded)
        {
            set_last_error("ZHost: no loaded plugin instance for this handle");
            return false;
        }
        return true;
    }

    // 注册内置接口。desc.name 故意留空，输出时再填（见文件头的 SSO 说明）。
    void register_builtin(ZHostInstance& in_host, const char* in_name,
                          ZThreadAffinity in_affinity, const void* in_vtable)
    {
        ZHostInterfaceEntry entry;
        entry.desc.struct_size = sizeof(ZInterfaceDesc);
        entry.desc.abi_version = ZHOST_ABI_VERSION;
        entry.desc.guid = compute_guid(in_name);
        entry.desc.revision = 1;
        entry.desc.affinity = in_affinity;
        entry.desc.name = nullptr;
        entry.name_copy = in_name;
        entry.vtable = in_vtable;
        in_host.interfaces.push_back(entry);
    }

    // 宿主能力求交集 → Tier。v0.1 骨架没有渲染实现，A/B 一律降到 C，
    // 并把原因写进日志，避免"声明支持却什么都不画"（§7 降级规则）。
    int select_tier(const ZHostDesc* in_desc, ZHostInstance& in_host)
    {
        const int requested = in_desc->requested_tier == ZTier_Auto
                                  ? ZTier_A
                                  : in_desc->requested_tier;
        int chosen = requested;
        if (chosen == ZTier_A && (in_desc->caps.bits & ZCap_RenderPassInjection) == 0)
        {
            chosen = ZTier_B;
            emit_log(&in_host, 2, "ZHost",
                     "Tier A unavailable (host lacks RenderPassInjection); falling back to Tier B");
        }
        if (chosen == ZTier_B && (in_desc->caps.bits & ZCap_SharedTexture) == 0)
        {
            chosen = ZTier_C;
            emit_log(&in_host, 2, "ZHost",
                     "Tier B unavailable (host lacks SharedTexture); falling back to Tier C");
        }
        if (chosen == ZTier_A || chosen == ZTier_B)
        {
            chosen = ZTier_C;
            emit_log(&in_host, 2, "ZHost",
                     "v0.1 skeleton has no render submission yet; selecting Tier C");
        }
        return chosen;
    }

    // 渲染事件分发：data 即 ZHandle。没有注册 handler 时明确记录错误，
    // 不静默吞掉事件（静默吞掉正是 AGENTS.md §2.43 反复警告的形态）。
    void zhost_render_event_and_data(int in_event_id, void* in_data)
    {
        ZHandle host = static_cast<ZHandle>(in_data);
        if (!is_valid_handle(host))
        {
            return;
        }
        const ZInterfaceGUID wanted = compute_guid(k_render_handler_name);
        const void* vtable = ZHost_GetInterface(host, wanted);
        if (vtable == nullptr)
        {
            set_last_error("ZHost: render event %d dropped; no RenderEventHandler registered",
                           in_event_id);
            return;
        }
        const auto* handler = static_cast<const ZRenderEventHandlerVTable*>(vtable);
        if (handler->vtable_size < sizeof(ZRenderEventHandlerVTable) ||
            handler->on_event == nullptr)
        {
            set_last_error("ZHost: RenderEventHandler vtable is malformed");
            return;
        }
        handler->on_event(handler->userdata, in_event_id, in_data);
        clear_last_error();
    }

    const ZRenderEventAndDataFunc g_render_event_and_data = &zhost_render_event_and_data;
}  // namespace

// =============================================================================
// 导出实现
// =============================================================================

ZHOST_API uint32_t ZPlugin_GetAbiVersion(void)
{
    return ZHOST_ABI_VERSION;
}

ZHOST_API const char* ZPlugin_GetInfo(void)
{
    // 静态字符串，归 DLL 所有，调用方复制不释放（§1.5）。
    return "{\"spec\":\"ZHost ABI\",\"abi\":\"0.1.0\","
           "\"implementation\":\"v0.1 skeleton\","
           "\"systems_initialized\":[],\"render_event\":\"IssuePluginEventAndData only\","
           "\"tiers_available\":[\"C\"]}";
}

ZHOST_API ZResult ZPluginLoad(const ZHostDesc* in_desc, ZHandle* out_host)
{
    clear_last_error();
    if (out_host != nullptr)
    {
        *out_host = nullptr;
    }
    if (in_desc == nullptr || out_host == nullptr)
    {
        set_last_error("ZPluginLoad: desc and out_host must both be non-null");
        return ZResult_BadArgument;
    }
    // 尾部追加即兼容：宿主 struct 更大时只读前 sizeof(ZHostDesc) 字节；
    // 更小时拒绝，绝不越界读（§1.4）。
    if (in_desc->struct_size < sizeof(ZHostDesc))
    {
        set_last_error("ZPluginLoad: struct_size=%u is smaller than v0.1 (%zu)",
                       in_desc->struct_size, sizeof(ZHostDesc));
        return ZResult_BadArgument;
    }
    if (in_desc->host_id == nullptr || in_desc->host_id[0] == '\0')
    {
        set_last_error("ZPluginLoad: host_id is required for attribution");
        return ZResult_BadArgument;
    }

    const uint32_t host_major = ZHOST_ABI_GET_MAJOR(in_desc->abi_version);
    if (host_major != ZHOST_ABI_MAJOR)
    {
        char message[512];
        std::snprintf(message, sizeof(message),
                      "ZHost ABI mismatch: host_id=%s host_version=%s "
                      "host_abi_major=%u plugin_abi_major=%u (plugin abi code=%u); load refused",
                      in_desc->host_id,
                      in_desc->host_version != nullptr ? in_desc->host_version : "(unknown)",
                      host_major, ZHOST_ABI_MAJOR, ZHOST_ABI_VERSION);
        message[sizeof(message) - 1] = '\0';
        set_last_error("%s", message);
        emit_preload_log(in_desc, 3, "ZHost", message);
        return ZResult_AbiMismatch;
    }

    ZHostInstance* host = new (std::nothrow) ZHostInstance();
    if (host == nullptr)
    {
        set_last_error("ZPluginLoad: out of memory");
        return ZResult_Internal;
    }

    host->host_id = in_desc->host_id;
    host->host_version = in_desc->host_version != nullptr ? in_desc->host_version : "";
    host->plugin_version = in_desc->plugin_version != nullptr ? in_desc->plugin_version : "";
    host->graphics_api = in_desc->graphics_api;
    host->requested_tier = in_desc->requested_tier;
    host->caps = in_desc->caps;
    host->log_cb = in_desc->log_cb;
    host->log_userdata = in_desc->log_userdata;
    host->startup_audit_bits = ZStartup_None;  // v0.1：没有初始化任何引擎系统
    host->loaded = true;

    register_builtin(*host, k_core_interface_name, ZThread_Any, &g_core_vtable);
    register_builtin(*host, k_capabilities_interface_name, ZThread_Any,
                     &g_capabilities_vtable);
    host->selected_tier = select_tier(in_desc, *host);

    if (ZHOST_ABI_GET_MINOR(in_desc->abi_version) > ZHOST_ABI_MINOR)
    {
        emit_log(host, 1, "ZHost",
                 "host ABI minor is newer than the plugin; trailing struct fields ignored");
    }

    g_live_instance_count.fetch_add(1, std::memory_order_relaxed);
    *out_host = host;
    return ZResult_OK;
}

ZHOST_API ZResult ZPluginUnload(ZHandle in_host)
{
    // 与 free() 同一契约：卸载后该 handle 立即失效，宿主不得再传给任何
    // ZHost_* 接口（这是外部宿主最容易踩的坑，见 ZHOST_ABI_SPEC.md §4）。
    clear_last_error();
    if (!is_valid_handle(in_host))
    {
        return ZResult_NotLoaded;
    }
    in_host->loaded = false;
    g_live_instance_count.fetch_sub(1, std::memory_order_relaxed);
    delete in_host;
    return ZResult_OK;
}

ZHOST_API ZResult ZHost_ComputeInterfaceGUID(const char* in_name_utf8,
                                              ZInterfaceGUID* out_guid)
{
    clear_last_error();
    if (in_name_utf8 == nullptr || out_guid == nullptr || in_name_utf8[0] == '\0')
    {
        set_last_error("ZHost_ComputeInterfaceGUID: name_utf8 and out_guid are required");
        return ZResult_BadArgument;
    }
    *out_guid = compute_guid(in_name_utf8);
    return ZResult_OK;
}

ZHOST_API const void* ZHost_GetInterface(ZHandle in_host, ZInterfaceGUID in_guid)
{
    if (!is_valid_handle(in_host))
    {
        return nullptr;
    }
    std::lock_guard<std::mutex> guard(in_host->mutex);
    for (const ZHostInterfaceEntry& entry : in_host->interfaces)
    {
        if (guid_equals(entry.desc.guid, in_guid))
        {
            clear_last_error();
            return entry.vtable;
        }
    }
    set_last_error("ZHost_GetInterface: no interface registered for GUID %016llx:%016llx",
                   static_cast<unsigned long long>(in_guid.high),
                   static_cast<unsigned long long>(in_guid.low));
    return nullptr;
}

ZHOST_API ZResult ZHost_RegisterInterface(ZHandle in_host,
                                           const ZInterfaceDesc* in_desc,
                                           const void* in_vtable)
{
    clear_last_error();
    if (!is_valid_handle(in_host))
    {
        return ZResult_NotLoaded;
    }
    if (in_desc == nullptr || in_vtable == nullptr ||
        in_desc->struct_size < sizeof(ZInterfaceDesc) || in_desc->name == nullptr)
    {
        set_last_error("ZHost_RegisterInterface: desc / vtable / name invalid");
        return ZResult_BadArgument;
    }

    bool promoted_to_tier_a = false;
    {
        std::lock_guard<std::mutex> guard(in_host->mutex);
        // 同 GUID 覆盖并保留原始顺序（Unity IUnityInterfaces::RegisterInterface 语义），
        // 避免重复注册让 InterfaceCount 无限增长。
        bool found = false;
        for (ZHostInterfaceEntry& entry : in_host->interfaces)
        {
            if (guid_equals(entry.desc.guid, in_desc->guid))
            {
                entry.name_copy = in_desc->name;
                entry.desc.revision = in_desc->revision;
                entry.desc.affinity = in_desc->affinity;
                entry.vtable = in_vtable;
                found = true;
                break;
            }
        }
        if (!found)
        {
            ZHostInterfaceEntry entry;
            entry.desc = *in_desc;
            entry.desc.name = nullptr;  // 见文件头 SSO 说明
            entry.name_copy = in_desc->name;
            entry.vtable = in_vtable;
            in_host->interfaces.push_back(entry);
        }

        // ★ A3-render：Tier A 必须有「能力兑现」的实证 —— 宿主确实注册了
        //   RenderEventHandler 且声明了注入能力，才从 C 升到 A。
        //   ZPluginLoad 时一律是 C（那时还没有渲染实现），见 select_tier。
        const ZInterfaceGUID render_handler_guid = compute_guid("ZHost.RenderEventHandler");
        const uint64_t needed = static_cast<uint64_t>(ZCap_RenderPassInjection) |
                                static_cast<uint64_t>(ZCap_DepthNormalInput);
        if (guid_equals(in_desc->guid, render_handler_guid) &&
            (in_host->caps.bits & needed) == needed &&
            in_host->selected_tier == ZTier_C)
        {
            in_host->selected_tier = ZTier_A;
            promoted_to_tier_a = true;
        }
    }

    // 日志回调在锁外调用，避免宿主回调重入注册表时死锁。
    if (promoted_to_tier_a)
    {
        emit_log(in_host, 1, "ZHost",
                 "RenderEventHandler registered with injection capabilities; promoting to Tier A");
    }
    return ZResult_OK;
}

ZHOST_API unsigned ZHost_InterfaceCount(ZHandle in_host)
{
    if (!is_valid_handle(in_host))
    {
        return 0;
    }
    std::lock_guard<std::mutex> guard(in_host->mutex);
    return static_cast<unsigned>(in_host->interfaces.size());
}

ZHOST_API ZResult ZHost_InterfaceAt(ZHandle in_host, unsigned in_index,
                                     ZInterfaceDesc* out_desc)
{
    clear_last_error();
    if (!is_valid_handle(in_host))
    {
        return ZResult_NotLoaded;
    }
    if (out_desc == nullptr || out_desc->struct_size < sizeof(ZInterfaceDesc))
    {
        set_last_error("ZHost_InterfaceAt: out_desc invalid or too small");
        return ZResult_BadArgument;
    }
    std::lock_guard<std::mutex> guard(in_host->mutex);
    if (in_index >= in_host->interfaces.size())
    {
        set_last_error("ZHost_InterfaceAt: index %u out of range (count=%zu)",
                       in_index, in_host->interfaces.size());
        return ZResult_BadArgument;
    }
    const ZHostInterfaceEntry& entry = in_host->interfaces[in_index];
    *out_desc = entry.desc;
    // 指针只在锁内、且到下次 vector 修改前有效；归实现所有，调用方复制不释放。
    out_desc->name = entry.name_copy.c_str();
    return ZResult_OK;
}

ZHOST_API ZResult ZHost_QueryCapabilities(ZHandle in_host, ZCapabilities* out_caps)
{
    clear_last_error();
    if (!is_valid_handle(in_host))
    {
        return ZResult_NotLoaded;
    }
    if (out_caps == nullptr || out_caps->struct_size < sizeof(ZCapabilities))
    {
        set_last_error("ZHost_QueryCapabilities: out_caps invalid or too small");
        return ZResult_BadArgument;
    }
    *out_caps = in_host->caps;
    out_caps->struct_size = sizeof(ZCapabilities);
    out_caps->abi_version = ZHOST_ABI_VERSION;
    return ZResult_OK;
}

ZHOST_API ZResult ZPlugin_QueryRequirements(const char* in_effect_id_utf8,
                                             ZCapabilities* out_required,
                                             ZCapabilities* out_optional)
{
    clear_last_error();
    if (in_effect_id_utf8 == nullptr || out_required == nullptr || out_optional == nullptr ||
        out_required->struct_size < sizeof(ZCapabilities) ||
        out_optional->struct_size < sizeof(ZCapabilities))
    {
        set_last_error("ZPlugin_QueryRequirements: bad arguments");
        return ZResult_BadArgument;
    }
    // 清零后再返回：宿主不应读到未初始化内存。v0.1 没有注册任何效果包，
    // 这是明确的"未注册"信号，调用方据此不注册该效果（§6 交集规则）。
    std::memset(out_required, 0, sizeof(ZCapabilities));
    std::memset(out_optional, 0, sizeof(ZCapabilities));
    out_required->struct_size = sizeof(ZCapabilities);
    out_required->abi_version = ZHOST_ABI_VERSION;
    out_optional->struct_size = sizeof(ZCapabilities);
    out_optional->abi_version = ZHOST_ABI_VERSION;
    set_last_error("ZPlugin_QueryRequirements: no effect packages registered in v0.1 skeleton (requested '%s')",
                   in_effect_id_utf8);
    return ZResult_InterfaceNotFound;
}

ZHOST_API ZRenderEventAndDataFunc ZRender_GetEventAndDataFunc(void)
{
    return g_render_event_and_data;
}

ZHOST_API ZResult ZHost_GetDiagnostics(ZHandle in_host, ZHostDiag* out_diag)
{
    clear_last_error();
    if (out_diag == nullptr || out_diag->struct_size < sizeof(ZHostDiag))
    {
        set_last_error("ZHost_GetDiagnostics: out_diag invalid or too small");
        return ZResult_BadArgument;
    }
    if (in_host == nullptr)
    {
        // 允许 nullptr：加载失败时也能读到全局 live count（A1 用）。
        std::memset(out_diag, 0, sizeof(ZHostDiag));
        out_diag->struct_size = sizeof(ZHostDiag);
        out_diag->abi_version = ZHOST_ABI_VERSION;
        out_diag->live_instance_count = g_live_instance_count.load(std::memory_order_relaxed);
        return ZResult_OK;
    }
    if (!is_valid_handle(in_host))
    {
        return ZResult_NotLoaded;
    }
    out_diag->startup_audit_bits = in_host->startup_audit_bits;
    out_diag->live_instance_count = g_live_instance_count.load(std::memory_order_relaxed);
    out_diag->selected_tier = in_host->selected_tier;
    out_diag->interface_count = ZHost_InterfaceCount(in_host);
    out_diag->struct_size = sizeof(ZHostDiag);
    out_diag->abi_version = ZHOST_ABI_VERSION;
    return ZResult_OK;
}

ZHOST_API const char* ZPlugin_GetLastError(ZHandle in_host)
{
    (void)in_host;  // 错误串是线程局部的，与实例无关（§8）
    return g_last_error;
}

// =============================================================================
// §5 资源互操作：只借用宿主句柄，不创建、不释放 GPU 资源。
// 真正把 native_handle 转成 ID3D12Resource* 是宿主适配层的事；内核只负责
// 句柄的所有权与生命周期（ZHOST_ABI_SPEC.md §5）。
// =============================================================================
ZHOST_API ZResult ZTexture_FromNative(const ZTextureDesc* in_desc,
                                       ZTextureHandle* out_tex)
{
    clear_last_error();
    if (out_tex != nullptr)
    {
        *out_tex = nullptr;
    }
    if (in_desc == nullptr || out_tex == nullptr ||
        in_desc->struct_size < sizeof(ZTextureDesc) || in_desc->native_handle == nullptr)
    {
        set_last_error("ZTexture_FromNative: desc / native_handle / out_tex invalid");
        return ZResult_BadArgument;
    }

    ZTextureView* view = new (std::nothrow) ZTextureView();
    if (view == nullptr)
    {
        set_last_error("ZTexture_FromNative: out of memory");
        return ZResult_Internal;
    }
    view->desc = *in_desc;
    view->desc.struct_size = sizeof(ZTextureDesc);
    view->desc.abi_version = ZHOST_ABI_VERSION;
    {
        std::lock_guard<std::mutex> guard(g_texture_mutex);
        g_texture_views.insert(view);
    }
    *out_tex = view;
    return ZResult_OK;
}

ZHOST_API ZResult ZTexture_GetNative(ZTextureHandle in_tex, ZTextureDesc* out_desc)
{
    clear_last_error();
    if (in_tex == nullptr || out_desc == nullptr ||
        out_desc->struct_size < sizeof(ZTextureDesc))
    {
        set_last_error("ZTexture_GetNative: handle / out_desc invalid");
        return ZResult_BadArgument;
    }
    std::lock_guard<std::mutex> guard(g_texture_mutex);
    if (g_texture_views.find(in_tex) == g_texture_views.end())
    {
        set_last_error("ZTexture_GetNative: handle is not a live texture view");
        return ZResult_BadArgument;
    }
    *out_desc = in_tex->desc;
    return ZResult_OK;
}

ZHOST_API void ZTexture_Release(ZTextureHandle in_tex)
{
    if (in_tex == nullptr)
    {
        return;
    }
    bool removed = false;
    {
        std::lock_guard<std::mutex> guard(g_texture_mutex);
        removed = g_texture_views.erase(in_tex) != 0;
    }
    if (removed)
    {
        delete in_tex;  // 只释放插件侧视图；宿主纹理由宿主自己 Release
    }
}

// =============================================================================
// §8 叠加式效果派发：内核只做契约校验 + 注册表查找 + 透传，不碰 GPU。
// 真正把 native_handle 转成 ID3D12Resource* 并提交命令，是宿主适配层
// （ZUnityBridge）注入的 ZHost.EffectBackend 的职责。
// =============================================================================
ZHOST_API ZResult ZEffect_Dispatch(ZHandle in_host, const ZEffectDispatchDesc* in_desc,
                                    void* in_command_list)
{
    clear_last_error();
    if (!is_valid_handle(in_host))
    {
        return ZResult_NotLoaded;
    }
    if (in_desc == nullptr || in_desc->struct_size < sizeof(ZEffectDispatchDesc) ||
        in_desc->effect_id == nullptr || in_command_list == nullptr)
    {
        set_last_error("ZEffect_Dispatch: desc / effect_id / command_list invalid");
        return ZResult_BadArgument;
    }
    if (in_desc->width == 0 || in_desc->height == 0)
    {
        set_last_error("ZEffect_Dispatch: width/height must be non-zero");
        return ZResult_BadArgument;
    }

    // 所有纹理句柄必须是活的插件侧视图；output 不得与任何 input 别名，
    // 否则效果就会写回宿主资源，违背「叠加式、不替换宿主管线」。
    {
        std::lock_guard<std::mutex> guard(g_texture_mutex);
        if (g_texture_views.find(in_desc->output) == g_texture_views.end())
        {
            set_last_error("ZEffect_Dispatch: output is not a live texture view");
            return ZResult_BadArgument;
        }
        for (uint32_t index = 0; index < ZEffectInput_Count; ++index)
        {
            const ZTextureHandle input = in_desc->inputs[index];
            if (input == nullptr)
            {
                continue;
            }
            if (g_texture_views.find(input) == g_texture_views.end())
            {
                set_last_error("ZEffect_Dispatch: input[%u] is not a live texture view", index);
                return ZResult_BadArgument;
            }
            if (input == in_desc->output)
            {
                set_last_error("ZEffect_Dispatch: input[%u] aliases output; overlay must "
                               "never write into a host texture", index);
                return ZResult_BadArgument;
            }
        }
    }

    const ZInterfaceGUID backend_guid = compute_guid("ZHost.EffectBackend");
    const void* vtable = ZHost_GetInterface(in_host, backend_guid);
    if (vtable == nullptr)
    {
        set_last_error("ZEffect_Dispatch: no ZHost.EffectBackend registered; "
                       "the host must install an effect backend first");
        return ZResult_InterfaceNotFound;
    }
    const auto* backend = static_cast<const ZEffectBackendVTable*>(vtable);
    if (backend->vtable_size < sizeof(ZEffectBackendVTable) || backend->dispatch == nullptr)
    {
        set_last_error("ZEffect_Dispatch: EffectBackend vtable is malformed");
        return ZResult_BadArgument;
    }

    const ZResult result = backend->dispatch(in_host, in_desc, in_command_list);
    if (result == ZResult_OK)
    {
        ++in_host->dispatch_count;
    }
    return result;
}

ZHOST_API uint64_t ZEffect_GetDispatchCount(ZHandle in_host)
{
    if (!is_valid_handle(in_host))
    {
        return 0;
    }
    return in_host->dispatch_count;
}
