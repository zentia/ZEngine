#pragma once

// =============================================================================
// ZHostABI.h -- ZEngine ⇄ 宿主 的 C ABI 契约（v0.1 骨架表面）
// -----------------------------------------------------------------------------
// 规格：doc/plugin/ZHOST_ABI_SPEC.md（先定规格，再写代码）。
// 定位：AGENTS.md §0 —— ZEngine 是插件，宿主拥有主循环 / 窗口 / GPU device。
//
// 这个头是 **纯 C 可包含** 的：Unity 侧的 ObjC/Swift 壳、Blender 的 C
// extension、以及任何 C 编译器都必须能直接 include。因此这里刻意 **不**
// include "Runtime/ExportRuntime.h" —— 那个头的所有分支都写死了
// `extern "C"`，纯 C 编译器不认识。导出宏在下面自行定义，写法照
// "Player/PlayerShell.h" 的 #ifdef __cplusplus 处理。
//
// ★ 能力切片的证明方式（A2）：ZHostPlugin.cpp 只依赖 C++ 标准库 + 本头，
//   不 include 任何引擎系统头、不链接 ZRuntime。smoke test 与宿主探针 DLL
//   都只编译这一个 TU；只要有人往加载路径里塞进 RenderSystem / WindowSystem，
//   这两个 target 立刻链接失败。这是链接期证据，比运行时断言更强。
//
// v0.1 surface（本头声明的函数全部有实现，不存在"声明了却没导出的"符号）：
//   §3 GUID 注册表 / §4 生命周期 / §5 渲染事件(AndData) / §6 能力查询
//   §8 错误码 / 诊断
//   A3-render:  ZTexture_*（句柄借用）
//   A3-overlay: ZEffect_Dispatch / ZEffect_GetDispatchCount（叠加式派发）
// 尚未导出（契约已在规格里定义，属于 P1 及以后）：
//   ZRender_GetEventFunc（无 data 版本，需显式 host 绑定）
//   ZAsset_* / ZMcp_* / 效果包加载 / 多语言绑定生成
//   ★ 规格 §7 初稿的 ZEffect_Load/SetParam/Tick/Unload 仍未实现；初稿里
//     ZEffect_Dispatch 这个名字已被 A3-overlay 占用且签名不同，规格已把
//     初稿那个改名为 ZEffect_OnRenderEvent，避免未来 C ABI 符号冲突。
//   见 doc/plugin/ZHOST_ABI_SPEC.md §14 的实现状态表。
// =============================================================================

#include <stdint.h>

// ---- ZHT binding metadata (A6) ----------------------------------------------
// 由 `ZHeaderTool.py bindings` 解析；本头是 C#/Python/TS/GDScript/MCP 绑定的
// **唯一真源**。数组字段在 C# 里必须展开成显式字段（ByValArray 的
// marshalling 会让 Marshal.SizeOf 与 C sizeof 不一致），故在这里指定名字。
// 改结构体时同步改这里，否则 bindings --check 会失败。
// ZHT_ARRAY_NAMES(ZHostDeviceHandles.reserved): reserved_0, reserved_1, reserved_2, reserved_3
// ZHT_ARRAY_NAMES(ZEffectDispatchDesc.inputs): input_depth, input_normal, input_color, input_gbuffer
// ZHT_ARRAY_NAMES(ZEffectDispatchDesc.params): param_0, param_1, param_2, param_3, param_4, param_5, param_6, param_7
// -----------------------------------------------------------------------------

// ---- 导出宏（C / C++ 双兼容）-------------------------------------------------
#if defined(ZRUNTIME_SHARED_EXPORTS) && !defined(ZHOST_ABI_BUILD_SHARED)
    #define ZHOST_ABI_BUILD_SHARED
#endif

#if defined(__cplusplus)
    #define ZHOST_C_LINKAGE extern "C"
#else
    #define ZHOST_C_LINKAGE extern
#endif

#if defined(_WIN32)
    #if defined(ZHOST_ABI_BUILD_SHARED)
        #define ZHOST_API ZHOST_C_LINKAGE __declspec(dllexport)
    #elif defined(ZHOST_ABI_USE_SHARED)
        #define ZHOST_API ZHOST_C_LINKAGE __declspec(dllimport)
    #else
        #define ZHOST_API ZHOST_C_LINKAGE
    #endif
#else
    #if defined(ZHOST_ABI_BUILD_SHARED)
        #define ZHOST_API ZHOST_C_LINKAGE __attribute__((visibility("default")))
    #else
        #define ZHOST_API ZHOST_C_LINKAGE
    #endif
#endif

// ---- 版本协商 ---------------------------------------------------------------
// 32 位编码：major << 16 | minor << 8 | patch。major 不等必须拒绝加载，
// 不允许静默降级（ZHOST_ABI_SPEC.md §4）。
#define ZHOST_ABI_MAJOR 0u
#define ZHOST_ABI_MINOR 1u
#define ZHOST_ABI_PATCH 0u
#define ZHOST_ABI_ENCODE(in_major, in_minor, in_patch) \
    (((uint32_t)(in_major) << 16) | ((uint32_t)(in_minor) << 8) | (uint32_t)(in_patch))
#define ZHOST_ABI_VERSION ZHOST_ABI_ENCODE(ZHOST_ABI_MAJOR, ZHOST_ABI_MINOR, ZHOST_ABI_PATCH)
#define ZHOST_ABI_GET_MAJOR(in_version) ((uint32_t)(in_version) >> 16)
#define ZHOST_ABI_GET_MINOR(in_version) (((uint32_t)(in_version) >> 8) & 0xFFu)

// ---- 基础类型 ---------------------------------------------------------------
// 不透明句柄。实例状态由它显式传递，不用全局单例承载（§1.8）。
typedef struct ZHostInstance* ZHandle;

typedef enum ZResult
{
    ZResult_OK                  = 0,
    ZResult_NotLoaded           = 1,
    ZResult_AbiMismatch         = 2,
    ZResult_BadArgument         = 3,
    ZResult_InterfaceNotFound   = 4,
    ZResult_CapabilityMissing   = 5,
    ZResult_WrongThread         = 6,
    ZResult_GraphicsDeviceLost  = 7,
    ZResult_Timeout             = 8,
    ZResult_FormatUnsupported   = 9,
    ZResult_Internal            = 10
} ZResult;

typedef enum ZGraphicsAPI
{
    ZGraphics_None   = 0,
    ZGraphics_D3D12  = 1,
    ZGraphics_Vulkan = 2,
    ZGraphics_Metal  = 3,
    ZGraphics_WebGL2 = 4,
    ZGraphics_OpenGL = 5
} ZGraphicsAPI;

typedef enum ZTier
{
    ZTier_Auto = 0,  ///< 由宿主能力求交集决定
    ZTier_A    = 1,  ///< 同进程：借宿主 device 提交命令
    ZTier_B    = 2,  ///< 独立进程 + 共享纹理
    ZTier_C    = 3   ///< 纯数据写回（DCC / AI 主路径）
} ZTier;

typedef enum ZThreadAffinity
{
    ZThread_Any    = 0,
    ZThread_Main   = 1,
    ZThread_Render = 2,
    ZThread_Worker = 3
} ZThreadAffinity;

// ---- §3 GUID 接口注册表 -----------------------------------------------------
typedef struct ZInterfaceGUID
{
    uint64_t high;
    uint64_t low;
} ZInterfaceGUID;

typedef struct ZInterfaceDesc
{
    uint32_t        struct_size;
    uint32_t        abi_version;
    ZInterfaceGUID  guid;
    uint32_t        revision;
    ZThreadAffinity affinity;
    const char*     name;  ///< UTF-8，提供方拥有；实现内部会复制
} ZInterfaceDesc;

// 渲染事件分发：宿主注册这个 vtable，ZRender_GetEventAndDataFunc 的回调查表后调用。
// data 参数即 ZHandle（Unity CommandBuffer.IssuePluginEventAndData 的 data）。
typedef struct ZRenderEventHandlerVTable
{
    uint32_t vtable_size;
    uint32_t revision;
    void (*on_event)(void* userdata, int event_id, void* data);
    void*    userdata;
} ZRenderEventHandlerVTable;

// ---- §6 能力查询 ------------------------------------------------------------
// 位名与 RHI.h:637-639 / :677-680 的 supports* 一一对应，语义为
// "ask before you record"（AGENTS.md §2.43）。
typedef enum ZCapabilityBit
{
    ZCap_ComputeShaders      = 1u << 0,
    ZCap_StorageBuffers      = 1u << 1,
    ZCap_IndirectDispatch    = 1u << 2,
    ZCap_FloatRenderTargets  = 1u << 3,
    ZCap_BindlessTextures    = 1u << 4,
    ZCap_SharedTexture       = 1u << 5,
    ZCap_DepthNormalInput    = 1u << 6,
    ZCap_RenderPassInjection = 1u << 7,
    ZCap_DataWriteBack       = 1u << 8
} ZCapabilityBit;

typedef struct ZCapabilities
{
    uint32_t struct_size;
    uint32_t abi_version;
    uint64_t bits;
    uint32_t max_bindless_sampled_images;
    uint32_t max_bindless_storage_buffers;
    uint32_t max_texture_size;
} ZCapabilities;

// ---- §4 生命周期 ------------------------------------------------------------
typedef struct ZHostDeviceHandles
{
    // 按 graphics_api 解释；未用字段置 nullptr。句柄由宿主拥有，插件不得释放。
    void* device;
    void* command_queue;
    void* command_list;
    void* instance;
    void* physical_device;
    void* reserved[4];
} ZHostDeviceHandles;

typedef struct ZHostDesc
{
    uint32_t struct_size;
    uint32_t abi_version;
    const char* host_id;           // 必填（"unity" / "blender" / ...），用于归因
    const char* host_version;
    const char* plugin_version;
    ZGraphicsAPI graphics_api;
    int          requested_tier;   // ZTier
    // ★ v0.1 实现细化：宿主自报能力。规格初稿漏了这一字段，导致
    //   ZHost_QueryCapabilities 无处取值。见 ZHOST_ABI_SPEC.md §4 修订说明。
    ZCapabilities caps;
    ZHostDeviceHandles device;
    void*       native_window;      // 宿主拥有；沿用 PlayerShell.h 语义
    const char* writable_dir_utf8;
    void (*log_cb)(void* userdata, int level, const char* category, const char* msg);
    void* log_userdata;
} ZHostDesc;

// ---- 诊断（v0.1 新增，供 A1/A2 验收与线上归因）------------------------------
// 这些位是"ZPluginLoad 期间实际初始化了哪些系统"的自证。v0.1 骨架恒为 0。
// 结合链接期证据（本文件顶部注释）构成 A2 副作用审计。
typedef enum ZStartupAuditBit
{
    ZStartup_None        = 0,
    ZStartup_RHI         = 1u << 0,
    ZStartup_Window      = 1u << 1,
    ZStartup_MainLoop    = 1u << 2,
    ZStartup_Project     = 1u << 3,
    ZStartup_Scripting   = 1u << 4,
    ZStartup_AssetSystem = 1u << 5,
    ZStartup_LogSystem   = 1u << 6
} ZStartupAuditBit;

typedef struct ZHostDiag
{
    uint32_t struct_size;
    uint32_t abi_version;
    uint64_t startup_audit_bits;
    uint32_t live_instance_count;
    int      selected_tier;
    uint32_t interface_count;
} ZHostDiag;

// ---- §5 资源互操作（A3-render 追加；只借用宿主句柄，不创建 GPU 资源）---------
typedef enum ZSharedHandleKind
{
    ZShared_None = 0,
    ZShared_DXGI = 1,
    ZShared_VkExternalMemory = 2,
    ZShared_IOSurface = 3,
    ZShared_Metal = 4
} ZSharedHandleKind;

typedef enum ZTextureFormat
{
    ZTextureFormat_Unknown = 0,
    ZTextureFormat_RGBA8_UNORM = 1,
    ZTextureFormat_RGBA16_FLOAT = 2,
    ZTextureFormat_R32_FLOAT = 3,
    ZTextureFormat_D24S8 = 4,
    ZTextureFormat_D32_FLOAT = 5
} ZTextureFormat;

typedef struct ZTextureDesc
{
    uint32_t struct_size;
    uint32_t abi_version;
    uint32_t width, height, mips, layers;
    int      format;                // ZTextureFormat
    ZSharedHandleKind share_kind;
    void*    native_handle;         // 宿主拥有；插件只借用
    uint64_t row_pitch;             // 0 = 由实现推
} ZTextureDesc;

// 与 ZHandle 分开：纹理视图不是宿主会话，混用会让所有权语义模糊。
typedef struct ZTextureView* ZTextureHandle;

// ---- 函数指针 ---------------------------------------------------------------
typedef void (*ZRenderEventAndDataFunc)(int event_id, void* data);

// ---- 导出函数（v0.1 surface + A3-render 追加的 ZTexture_*）------------------
ZHOST_API uint32_t    ZPlugin_GetAbiVersion(void);
ZHOST_API const char* ZPlugin_GetInfo(void);
ZHOST_API ZResult     ZPluginLoad(const ZHostDesc* desc, ZHandle* out_host);
ZHOST_API ZResult     ZPluginUnload(ZHandle host);

ZHOST_API ZResult     ZHost_ComputeInterfaceGUID(const char* name_utf8,
                                                  ZInterfaceGUID* out_guid);
ZHOST_API const void* ZHost_GetInterface(ZHandle host, ZInterfaceGUID guid);
ZHOST_API ZResult     ZHost_RegisterInterface(ZHandle host,
                                              const ZInterfaceDesc* desc,
                                              const void* vtable);
ZHOST_API unsigned    ZHost_InterfaceCount(ZHandle host);
ZHOST_API ZResult     ZHost_InterfaceAt(ZHandle host, unsigned index,
                                         ZInterfaceDesc* out_desc);

ZHOST_API ZResult     ZHost_QueryCapabilities(ZHandle host, ZCapabilities* out_caps);
ZHOST_API ZResult     ZPlugin_QueryRequirements(const char* effect_id_utf8,
                                                ZCapabilities* out_required,
                                                ZCapabilities* out_optional);

ZHOST_API ZRenderEventAndDataFunc ZRender_GetEventAndDataFunc(void);

// ★ 所有权契约：FromNative 只借用，GetNative 取回同一句柄，
//   Release 释放的是插件侧视图，**绝不释放宿主纹理**（ZHOST_ABI_SPEC.md §5）。
ZHOST_API ZResult ZTexture_FromNative(const ZTextureDesc* in_desc,
                                       ZTextureHandle* out_tex);
ZHOST_API ZResult ZTexture_GetNative(ZTextureHandle in_tex, ZTextureDesc* out_desc);
ZHOST_API void    ZTexture_Release(ZTextureHandle in_tex);

// ---- §8 叠加式效果派发（A3-overlay 追加）----------------------------------
// inputs 按角色索引，可空；output 必须是**独立**的 RT，宿主拥有。
// 效果绝不写回任何 input —— 这是「叠加式、不替换宿主管线」的核心约束
// （EFFECT_PACKAGE_SPEC.md §8）。
typedef enum ZEffectInputRole
{
    ZEffectInput_Depth = 0,
    ZEffectInput_Normal = 1,
    ZEffectInput_Color = 2,
    ZEffectInput_GBuffer = 3,
    ZEffectInput_Count = 4
} ZEffectInputRole;

typedef struct ZEffectDispatchDesc
{
    uint32_t struct_size;
    uint32_t abi_version;
    const char* effect_id;                       // UTF-8，提供方拥有
    ZTextureHandle inputs[ZEffectInput_Count];   // 借用的宿主纹理，可空
    ZTextureHandle output;                       // 必填，独立输出 RT
    uint32_t width, height;
    float params[8];                             // 最小参数块
} ZEffectDispatchDesc;

// 宿主适配层注入的后端。command_list 是宿主原生句柄（void*），内核只透传。
typedef struct ZEffectBackendVTable
{
    uint32_t vtable_size;
    ZResult (*dispatch)(void* userdata, const ZEffectDispatchDesc* desc,
                        void* command_list);
} ZEffectBackendVTable;

ZHOST_API ZResult  ZEffect_Dispatch(ZHandle host, const ZEffectDispatchDesc* desc,
                                     void* command_list);
ZHOST_API uint64_t ZEffect_GetDispatchCount(ZHandle host);

ZHOST_API ZResult     ZHost_GetDiagnostics(ZHandle host, ZHostDiag* out_diag);
ZHOST_API const char* ZPlugin_GetLastError(ZHandle host);
