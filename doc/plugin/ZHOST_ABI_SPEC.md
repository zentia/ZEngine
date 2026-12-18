# ZHost ABI v0.1 规格（ZEngine ⇄ 宿主契约）

> **状态：草案 v0.1 —— 先定规格，再写代码。本文定义契约，不代表代码已落地。**
> 范式来源：`doc/GPU_SPINE_INTERCHANGE_FORMAT.md`（先定数据格式与 shader 数学，
> 再写两端实现）。
> 决策来源：`AGENTS.md §0`（2026-11-05 产品定位变更）。
>
> 参考源码（只读，已核实）：
> - `../unity2023.1/Runtime/PluginInterface/Headers/IUnityInterface.h`（GUID 接口注册表）
> - `../unity2023.1/Runtime/PluginInterface/Headers/IUnityGraphics.h`、`IUnityGraphicsD3D12.h`
> - `../unity2023.1/Runtime/PluginInterface/Headers/IUnityRenderingExtensions.h`
> - `../UnrealEngine/Engine/Source/Runtime/Projects/Public/ModuleDescriptor.h`
> - `../UnrealEngine/Engine/Source/Runtime/Core/Public/Modules/ModuleInterface.h`
> - `../UnrealEngine/Engine/Source/Runtime/Interchange/Core/Public/InterchangePipelineBase.h`

---

## 0. 为什么必须有这一层

ZEngine 转型后的身份是**插件**，宿主是 Unity / Godot / Unreal / Blender / Maya /
3ds Max / Substance Painter / AI 软件。当前 `ZRuntime` 是单体巨库
（`Runtime/CMakeLists.txt` 全量 `GLOB_RECURSE`），自带 RHI、主循环、窗口、场景、
资产系统与独立 exe 编辑器。把整个 `ZRuntime` `dlopen` 进宿主，等于两个引擎
抢方向盘：两套 GPU device、两套主循环、两套窗口消息泵、两套资源管理器。

**本文定义的是「能力切片」的边界契约**：交付物是一个个能力（效果、格式转换、
推理、诊断），不是引擎本体。

### 0.1 现状（已核实，可直接复用）

| 现有资产 | 位置 | 本规格中的角色 |
|---|---|---|
| `EXPORT_RUNTIME` C ABI 宏 | `engine/Source/Runtime/ExportRuntime.h` | 导出符号 |
| 窄 seam 原则 + **能力切片先例** | `engine/Source/Runtime/ZEngineApi/ZEngineToolApi.h` | §1 硬约束的原型；`ZRuntime_ToolInit()` 只起 Log/Type/FileSystem/Object/Asset，**明确不起** Application/WindowSystem/RHI/Scripting/ProjectInfo |
| host-driven 生命周期 + `native_window` | `engine/Source/Player/PlayerShell.h` | §4 生命周期原型 |
| std-only core + adapter，与 Unity 侧共用同一份代码 | `engine/Libraries/GPUSpine`、`engine/Libraries/GPUParticle`（`AGENTS.md §2.44`） | L2 Core 的组织范式 |
| `RHI::supports*` 四查询 | `engine/Source/Runtime/Function/Render/Interface/RHI.h:677-680` | §6 能力查询的语义来源（"ask before you record"） |
| `supportsBindlessTextures` / `maxBindlessSampledImages` / `maxBindlessStorageBuffers` | 同上 `:637-639` | §6 数量型能力 |
| 反射 → `zengine.d.ts` 代码生成 | `ZHeaderTool`（`cmake/ZHeaderTool.cmake`） | §9 绑定生成 |
| 176B `.zasset` header | `engine/Source/Runtime/Asset/AssetFile.h:47-59` | 配套 `EFFECT_PACKAGE_SPEC.md` 的数据容器 |

**尚未实现**（v0.1 要新建的）：`ZHost_*` 全部符号、接口注册表、能力协商、
设备借用、跨进程共享纹理、宿主侧绑定生成器。本文不谎称它们存在。

---

## 1. 八条硬约束

1. **只跨 C ABI**。边界上只允许 POD 结构体、`const char*`、整数、浮点、函数指针、
   opaque `void*` 句柄。禁止 `std::string` / EASTL 容器 / 异常 / allocator /
   `Object*` / C++ 类跨边界。理由与 `ZEngineToolApi.h:6-12` 一致（不同 CRT、
   不同编译器、甚至不同语言的宿主都要能链接）。
2. **L2 Core 不含宿主头**。`#include <unity/...>`、`<godot/...>`、`maya/...`、
   `<MaxSDK/...>` 只允许出现在 L3 Bridge。CI 加一条 grep 门禁：L2 目录下出现
   宿主头即构建失败。
3. **L2 不拥有主循环、窗口、GPU device**。这三者由宿主提供。对应
   `PlayerShell.h:9-14` 的既有约定。
4. **结构体带 `struct_size`**。每个输入/输出结构体首字段是
   `uint32_t struct_size`。调用方填 `sizeof(T)`；实现方按 min(自己版本, 传入值)
   读取，字段尾部追加即为 minor 兼容。所有结构体还要带 `uint32_t abi_version`。
5. **字符串 UTF-8 `const char*`**。所有权恒归提供方；返回指针有效到匹配的
   `Unload`/`Shutdown`，调用方**复制、不释放**（`ZEngineToolApi.h:23-26`）。
6. **能力先查询、后使用**。任何 compute / bindless / 共享纹理 / 渲染注入之前
   必须走 §6；禁止"先试再捕获失败"作为唯一判断（沿用 `AGENTS.md §2.43`：
   能力为 true 也不保证该 SPIR-V 在当前后端可建管线，底层仍需失败兜底）。
7. **线程约束显式化**。渲染类接口只允许在宿主的渲染线程调用（Unity
   `IUnityGraphics.h` 明确 "Should only be used on the rendering thread"）。
   每个接口在注册表里声明 `ZThreadAffinity`，宿主在调用前自检。
8. **不抛异常、不用全局单例承载状态**。所有函数返回 `ZResult`；实例状态由
   `ZHandle` 显式传递，便于一个宿主进程内起多个 capability 实例（也便于跨
   宿主对拍测试）。`ZHost_GetDiagnostics` 里的 live-instance 计数是**诊断量**，
   不承载实例状态，不算例外。卸载后 handle 立即失效（同 `free()`），宿主
   不得再传入——这是外部宿主最容易踩的坑。

---

## 2. 三层与三档输出

```
L3 Bridge   每宿主一份薄壳：只做翻译，不写算法
            Unity(C# P/Invoke + asmdef) / UE(.uplugin + Build.cs) /
            Godot(GDExtension) / Blender·Maya(Python) / 3dsMax(.NET) /
            Substance(JS) / AI(MCP tool schema)
                ↕ ZHost ABI（本文）
L2 Core     std-only：效果求解、3DGS 数据与排序、格式 Translator、
            推理 provider 抽象、参数 schema、诊断
                ↕
L1 Presentation
   Tier A  同进程：借宿主 GPU device 直接提交命令（最低延迟）
   Tier B  独立进程：渲染到共享纹理，宿主合成（宿主无关，一次适配全宿主）
   Tier C  纯数据：mesh / 材质 / 贴图 / splat 写回宿主资产系统（DCC 与 AI 主路径）
```

**选型规则**：游戏引擎优先 A→B→C 降级；DCC 优先 C（不需要实时渲染）；
AI 软件优先 C + MCP；WebGL2 / 无 compute 设备强制降 C 或效果内部降级
（见 `EFFECT_PACKAGE_SPEC.md §7`）。

---

## 3. 接口发现：GUID 注册表

仿 Unity `IUnityInterface.h:44-108`：`UnityInterfaceGUID` 是两个 `uint64`，
`IUnityInterfaces` 只提供 `GetInterface/RegisterInterface`，C++ 侧用模板
`Get<T>()` 把类型映射到 GUID。Unity 侧宿主按符号名解析插件入口
（`Runtime/Misc/Plugins.cpp:483-487`）。

本文定义（v0.1 新增）：

```c
typedef struct ZInterfaceGUID { uint64_t high; uint64_t low; } ZInterfaceGUID;

/* GUID 生成规则：沿用 AGENTS.md §2.1 的 FNV-1a 64x2 路径确定性方案，
   输入为接口全名的 lowercase UTF-8。GUID 一经发布即冻结，改名必须换 GUID。 */
#define Z_DECLARE_INTERFACE_GUID(name, high, low) /* 编译期 name -> GUID */

typedef enum ZThreadAffinity {
    ZThread_Any          = 0,
    ZThread_Main         = 1,  /* 宿主主线程 */
    ZThread_Render       = 2,  /* 宿主渲染线程 */
    ZThread_Worker       = 3
} ZThreadAffinity;

typedef struct ZInterfaceDesc {
    uint32_t        struct_size;
    uint32_t        abi_version;
    ZInterfaceGUID  guid;
    uint32_t        revision;         /* 同一 GUID 内的接口演进 */
    ZThreadAffinity affinity;
    const char*     name;             /* UTF-8，调试/日志用 */
} ZInterfaceDesc;

/* GUID 由名字确定性派生（FNV-1a 64x2）；宿主与插件调同一个函数算，
   避免两边各存一份硬编码常量而漂移。 */
EXPORT_RUNTIME ZResult ZHost_ComputeInterfaceGUID(const char* name_utf8,
                                                  ZInterfaceGUID* out_guid);

/* 双向注册表：宿主注册自己提供的能力，插件注册自己提供的能力 */
EXPORT_RUNTIME const void* ZHost_GetInterface   (ZHandle host, ZInterfaceGUID guid);
EXPORT_RUNTIME ZResult     ZHost_RegisterInterface(ZHandle host,
                                                   const ZInterfaceDesc* desc,
                                                   const void* vtable);
EXPORT_RUNTIME unsigned    ZHost_InterfaceCount  (ZHandle host);
EXPORT_RUNTIME ZResult     ZHost_InterfaceAt     (ZHandle host, unsigned index,
                                                  ZInterfaceDesc* out_desc);
```

**规则**：
- `ZHost_GetInterface` 返回 `nullptr` 表示宿主不提供该能力，调用方**必须**有降级路径，
  不得当作错误崩溃。
- vtable 是函数指针表（第一个字段 `uint32_t vtable_size`），只增不改不删。
- 双向注册让宿主也能暴露能力（例如 Unity 把 `GetNativeTexturePtr` 封成
  `ZHostTextureBridge` 注册进来），这是 Unity `RegisterInterface` 的用法。

---

## 4. 生命周期

```c
typedef enum ZGraphicsAPI {
    ZGraphics_None = 0, ZGraphics_D3D12 = 1, ZGraphics_Vulkan = 2,
    ZGraphics_Metal = 3, ZGraphics_WebGL2 = 4, ZGraphics_OpenGL = 5
} ZGraphicsAPI;

typedef struct ZHostDeviceHandles {
    /* 按 graphics_api 解释，未用字段置 nullptr；句柄由宿主拥有，插件不得释放 */
    void* device;          /* ID3D12Device* / VkDevice / id<MTLDevice> */
    void* command_queue;   /* ID3D12CommandQueue* / VkQueue / MTLCommandQueue */
    void* command_list;    /* ID3D12GraphicsCommandList* / VkCommandBuffer */
    void* instance;        /* VkInstance（Vulkan） */
    void* physical_device; /* VkPhysicalDevice（Vulkan） */
    void* reserved[4];
} ZHostDeviceHandles;

typedef struct ZHostDesc {
    uint32_t struct_size;
    uint32_t abi_version;          /* 宿主声明的 ABI major.minor */
    const char* host_id;           /* "unity" / "godot" / "unreal" / "blender" ... */
    const char* host_version;      /* 宿主版本，进兼容矩阵 */
    const char* plugin_version;    /* 便于日志与崩溃归因 */
    ZGraphicsAPI graphics_api;
    int         requested_tier;    /* ZTier_A/B/C，见 §2 */
    /* ★ P0 落地时补的字段：宿主自报能力，ZHost_QueryCapabilities 从这里取值。
       初稿漏了它，见 §14.3。省略会让 struct_size 校验直接拒绝加载。 */
    ZCapabilities caps;
    ZHostDeviceHandles device;
    void*       native_window;     /* 可空；沿用 PlayerShell.h 语义，宿主拥有 */
    const char* writable_dir_utf8; /* 可空；日志/缓存目录 */
    /* 回调：插件不得直接写 stderr（GUI 宿主没有控制台） */
    void (*log_cb)(void* userdata, int level, const char* category, const char* msg);
    void* log_userdata;
} ZHostDesc;

EXPORT_RUNTIME uint32_t ZPlugin_GetAbiVersion(void);   /* 编译期常量 */
EXPORT_RUNTIME const char* ZPlugin_GetInfo(void);      /* JSON，UTF-8，DLL 拥有 */
EXPORT_RUNTIME ZResult  ZPluginLoad   (const ZHostDesc* desc, ZHandle* out_host);
EXPORT_RUNTIME ZResult  ZPluginUnload (ZHandle host);
/* 卸载后 handle 立即失效（与 free() 同契约），不得再传给任何 ZHost_* 接口。 */
```

**状态机**：`Unloaded → Loaded → (Ready | Degraded) → Unloaded`

`ZPluginLoad` 必须做的事：校验 `struct_size`/ABI、登记接口、查询宿主能力、
选定 Tier。**禁止**在 `ZPluginLoad` 里创建 GPU device、开窗口、起主循环、
加载项目。v0.1 骨架连引擎系统切片都**没有**初始化（只建注册表与宿主描述，
`startup_audit_bits == 0`）；将来 P1 要挂系统时照
`ZRuntime_ToolInit()` 的尺度来，不要把它变成第二个引擎入口。

**版本协商**：
- ABI `major` 不等 → `ZResult_AbiMismatch`，拒绝加载，写日志；不静默降级。
- 插件 `major` 相同、`minor` ≥ 宿主 → 正常。
- 宿主 `minor` 更新（提供插件不认识的新字段）→ 靠 `struct_size` 截断读取。
- 拒绝加载必须给出 `host_id` + 双方版本号，便于线上归因。

---

## 5. 渲染提交契约

### Tier A：借宿主 device（同进程）

仿 Unity `GL.IssuePluginEvent` / `CommandBuffer.IssuePluginEventAndData`：

```c
typedef void (*ZRenderEventFunc)(int event_id);
typedef void (*ZRenderEventAndDataFunc)(int event_id, void* data);

/* v0.1 已导出 */
EXPORT_RUNTIME ZRenderEventAndDataFunc ZRender_GetEventAndDataFunc(void); /* data = ZHandle */
/* v0.1 尚未导出：无 data 版本需要显式 host 绑定，见 §14.3 */
/* EXPORT_RUNTIME ZRenderEventFunc ZRender_GetEventFunc(void); */
```

- 事件 ID 从宿主保留的区间分配，仿 `IUnityGraphics::ReserveEventIDRange`；
  自定义事件从 `kZRenderUserEventsStart` 起，仿
  `IUnityRenderingExtensions.h:88`。
- 插件在回调里**只向宿主给的 command list/queue 追加命令**，不自行 `Present`、
  不自行创建 swapchain、不改宿主 render pass 状态而不恢复。
- 设备能力只暴露 Unity `IUnityGraphicsD3D12.h` 那一档：
  `GetDevice / GetCommandQueue / ExecuteCommandList / TextureFromNativeTexture /
  ConfigureEvent`。ZEngine 四个 RHI 后端的差异收进 `ZRenderAPI` 后端
  （Unity `CreateRenderAPI(s_DeviceType)` 范式），不泄漏给宿主。

### 资源互操作（零拷贝）

```c
typedef enum ZSharedHandleKind {
    ZShared_None = 0,
    ZShared_DXGI = 1,        /* Windows NT HANDLE / DXGI shared */
    ZShared_VkExternalMemory = 2, /* VK_KHR_external_memory fd / handle */
    ZShared_IOSurface = 3,
    ZShared_Metal = 4
} ZSharedHandleKind;

typedef struct ZTextureDesc {
    uint32_t struct_size; uint32_t abi_version;
    uint32_t width, height, mips, layers;
    int      format;              /* ZTextureFormat */
    ZSharedHandleKind share_kind;
    void*    native_handle;       /* 宿主侧原生指针或 OS handle */
    uint64_t row_pitch;           /* 可选，0 = 由实现推 */
} ZTextureDesc;

/* A3-render 已实现（句柄借用层）。out_tex / tex 用独立的 ZTextureHandle，
   不是宿主会话的 ZHandle —— 见 §14.3。导出宏是 ZHOST_API，不是
   EXPORT_RUNTIME（§14.3 说明纯 C 可包含的原因）。 */
ZHOST_API ZResult ZTexture_FromNative(const ZTextureDesc* in_desc,
                                      ZTextureHandle* out_tex);
ZHOST_API ZResult ZTexture_GetNative (ZTextureHandle tex, ZTextureDesc* out_desc);
ZHOST_API void    ZTexture_Release  (ZTextureHandle tex);
```

参考：Unity `Texture.GetNativeTexturePtr` / `CreateExternalTexture`、
`IUnityGraphicsD3D12.h:86 TextureFromNativeTexture`；UE
`RHIDefinitions.h:1214 TexCreate_Shared`。**所有权规则**：`FromNative` 只借用，
`Release` 释放的是插件侧的视图/包装，不释放宿主纹理。

### Tier B：独立进程 + 共享纹理

仿 UE `Engine/Plugins/VirtualProduction/TextureShare/TextureShare.uplugin` 与
`PixelStreaming`。契约必须包含：`frame_id`、宿主→插件的输入纹理（depth / normal /
color）、插件→宿主的输出纹理、fence / semaphore、超时与掉帧策略。
**帧延迟是 Tier B 的固有成本**，规格里要明确"允许落后 1 帧"，并禁止把 Tier B
用于对拍数值测试（应走 Tier A 或 Tier C）。

### Tier C：纯数据写回

仿 UE Interchange 的 **Translator → Node → Pipeline → Factory**，其中
`EInterchangePipelineTask` 天然含 `Export`（双向）。契约：

```c
typedef struct ZAssetNode {
    uint32_t struct_size; uint32_t abi_version;
    const char* node_type;   /* "mesh" | "material" | "texture" | "splat" | "light" */
    const char* node_id;     /* 稳定 ID，宿主去重用 */
    const void* payload;     /* POD，布局按 node_type 查 EFFECT_PACKAGE_SPEC */
    uint64_t    payload_size;
    const char* parent_id;   /* 可空 */
} ZAssetNode;

EXPORT_RUNTIME ZResult ZAsset_Translate(const char* src_path_utf8,
                                        const char* src_format,
                                        ZAssetNode** out_nodes,
                                        unsigned* out_count);
EXPORT_RUNTIME void    ZAsset_FreeNodes(ZAssetNode* nodes, unsigned count);
```

**注意**：`ZAsset_*` 是插件侧写回宿主资产库的通道，不是让 ZEngine 接管宿主
资产数据库。对应 UE `UFactory`/`IAssetTools` 与 Unity `ScriptedImporter` +
`AssetPostprocessor`（带 `Version`/`Priority` 参与依赖哈希）的职责。

---

## 6. 能力查询

```c
typedef enum ZCapabilityBit {
    ZCap_ComputeShaders      = 1u << 0,  /* RHI::supportsComputeShaders */
    ZCap_StorageBuffers      = 1u << 1,  /* supportsStorageBuffers */
    ZCap_IndirectDispatch    = 1u << 2,  /* supportsIndirectDispatch */
    ZCap_FloatRenderTargets  = 1u << 3,  /* supportsFloatRenderTargets */
    ZCap_BindlessTextures    = 1u << 4,  /* supportsBindlessTextures */
    ZCap_SharedTexture       = 1u << 5,  /* 宿主允许 shared handle */
    ZCap_DepthNormalInput    = 1u << 6,  /* 宿主能给出 depth/normal */
    ZCap_RenderPassInjection = 1u << 7,  /* 宿主允许注入 pass */
    ZCap_DataWriteBack       = 1u << 8   /* 宿主允许写回资产 */
} ZCapabilityBit;

typedef struct ZCapabilities {
    uint32_t struct_size; uint32_t abi_version;
    uint64_t bits;
    uint32_t max_bindless_sampled_images;   /* RHI::maxBindless* */
    uint32_t max_bindless_storage_buffers;
    uint32_t max_texture_size;
} ZCapabilities;

EXPORT_RUNTIME ZResult ZHost_QueryCapabilities(ZHandle host, ZCapabilities* out_caps);
EXPORT_RUNTIME ZResult ZPlugin_QueryRequirements(const char* effect_id_utf8,
                                                 ZCapabilities* out_required,
                                                 ZCapabilities* out_optional);
```

**交集规则**：实际可用 = `host.bits & ~unsupported` 与效果 `required` 比较；
`required` 有缺失 → 该效果在此宿主/此 Tier 上**不注册**（不是加载后运行时失败）。
`optional` 缺失 → 走 `EFFECT_PACKAGE_SPEC.md §7` 的降级矩阵。

WebGL2 是这条规则的现实检验：`WebGL2RHI.h:100-103` 把四个 supports 全部
override 成 false，3DGS 的 GPU radix sort 必须能降级为 CPU 排序。

---

## 7. 效果与 AI 接口（薄层，细节在各能力的规格里）

```c
EXPORT_RUNTIME ZResult ZEffect_Load    (ZHandle host, const char* package_path_utf8,
                                        ZHandle* out_effect);
EXPORT_RUNTIME ZResult ZEffect_SetParam(ZHandle effect, const char* key_utf8,
                                        const char* value_utf8);
EXPORT_RUNTIME ZResult ZEffect_GetParamSchema(ZHandle effect, const char** out_json);
EXPORT_RUNTIME ZResult ZEffect_Tick    (ZHandle effect, float delta_seconds);
EXPORT_RUNTIME ZResult ZEffect_OnRenderEvent(ZHandle effect, int event_id, void* data);
EXPORT_RUNTIME void    ZEffect_Unload (ZHandle effect);
```

**签名修订（A3-overlay 之后）**：初稿把「效果实例的渲染事件入口」也叫
`ZEffect_Dispatch`，但 A3-overlay 已导出同名、不同签名的
`ZEffect_Dispatch(ZHandle host, const ZEffectDispatchDesc*, void* command_list)`
（见 §5、§14.1）。C ABI 不允许两个同名符号，故初稿这个改名为
`ZEffect_OnRenderEvent`。两者语义也不同：前者是效果实例的生命周期事件，
后者是一次叠加式 pass 的派发。本节其余函数均**尚未实现**。

参数一律 `key/value` 字符串（`ZEngineToolApi.h` 的窄 seam 原则），类型信息由
反射生成的 schema 描述，避免为每种参数扩 ABI。

**AI 通道**：`engine-mcp`（当前 `agentkit/README.md:44` 标记为待建）以 MCP
tool schema 暴露 `ZEffect_*` / `ZAsset_*` / 抓帧 / 读状态 / 注入故障。
`IInferenceProvider` 三档：本地 ONNX Runtime / 云端 API / 外部进程（ComfyUI）。
**ZEngine 不训模型**，只定义 provider 抽象与统一输出（mesh+材质 或 `.splat`）。
现有可复用的只有 `tools/renderdoc-mcp`（42 工具）与 `agentkit` 的 verify/eval
四层；引擎进程内目前没有 RPC / HTTP server / 命名管道，这部分是新增。

---

## 8. 错误码

| 值 | 名称 | 语义与宿主应做的动作 |
|---|---|---|
| 0 | `ZResult_OK` | 成功 |
| 1 | `ZResult_NotLoaded` | 未 `ZPluginLoad`，先加载 |
| 2 | `ZResult_AbiMismatch` | **拒绝加载**，日志带双方版本，禁止静默降级 |
| 3 | `ZResult_BadArgument` | `struct_size` / 指针 / UTF-8 非法 |
| 4 | `ZResult_InterfaceNotFound` | 宿主能力缺失 → 走 §6 降级或换 Tier |
| 5 | `ZResult_CapabilityMissing` | 效果 required 不满足 → 不注册该效果 |
| 6 | `ZResult_WrongThread` | 违反 `ZThreadAffinity`，宿主调用方有 bug |
| 7 | `ZResult_GraphicsDeviceLost` | 设备丢失 → 停 Tier A，等宿主重建后重新协商 |
| 8 | `ZResult_Timeout` | Tier B 同步超时 → 掉这一帧，不阻塞宿主主循环 |
| 9 | `ZResult_FormatUnsupported` | Tier C 格式不支持 → 换 translator |
| 10 | `ZResult_Internal` | 内部错误，附带 `ZPlugin_GetLastError()` UTF-8 细节 |

`EXPORT_RUNTIME const char* ZPlugin_GetLastError(ZHandle host);` 返回线程局部
错误串，所有权归插件。

---

## 9. 绑定生成与分发

**绑定生成**：扩展 `ZHeaderTool`，从同一份反射元数据生成
C# P/Invoke、Python ctypes、GDScript、TypeScript 声明，以及 MCP tool schema。
禁止为每个宿主手写一份胶水（现在 `zengine.d.ts` 已经是这个模式的成功先例）。

**实现状态（A6，2026-11-05）**：已落地。真源是
`Runtime/Host/ZHostABI.h`（纯 C，不属于 ZCLASS 反射体系）——
`ZHeaderTool.py bindings` 用 `zht/abi_ir.py` 解析出 JSON IR，再由
`zht/abi_bindings.py` 生成 C# / Python(ctypes) / TypeScript / GDScript /
MCP tool schema 共 7 个产物；手写文件已收缩为宿主专属胶水，
`bindings --check` 作为 CTest 门禁阻止漂移。见 `doc/plugin/BINDINGS_A6.md`。
**仍未实现**：`ZEffect_GetParamSchema` 与效果参数 `schema.json`，因此 §10 A6
中「参数与效果 schema 一致」这半句尚未验收。

**分发形态与兼容矩阵**（产品化必须项，随 ABI 版本一起发布）：

| 宿主 | 分发形态 | 入口 | 生命周期参考 |
|---|---|---|---|
| Unity | UPM `package.json` + `asmdef` + native binary + `PluginImporter` | `ZPluginLoad` via `[DllImport]`；`GL.IssuePluginEvent` | `IUnityInterface.h` |
| Unreal | `.uplugin` + `Build.cs` + `IMPLEMENT_MODULE` | `StartupModule` 调 `ZPluginLoad` | `ModuleInterface.h`，translator 用 `LoadingPhase: PreDefault` |
| Godot | GDExtension / `EditorPlugin` | GDExtension 初始化 | — |
| Blender | Python add-on + manifest | `ctypes` / C extension | — |
| Maya | module + plug-in（C++ / Python） | `initializePlugin` | — |
| 3ds Max | .NET / C++ SDK 包 | — | — |
| Substance Painter | JavaScript(QML) plugin | — | — |
| AI 软件 | MCP server（stdio / HTTP） | tool discovery | `tools/renderdoc-mcp` |

矩阵字段：`host_id` × `host_version_min` × `graphics_api` × `tier` ×
`abi_version` × `capabilities` × `known_limitations`。每次发版自动生成。

---

## 10. 验收（P0 → P1 的门禁）

| # | 用例 | 通过标准 |
|---|---|---|
| A1 | ABI major 不匹配的宿主加载 | 返回 `ZResult_AbiMismatch`，日志含双方版本，**没有**创建任何 GPU 资源 — **P0 已通过** |
| A2 | `ZPluginLoad` 副作用审计 | 无窗口、无 device、无主循环、无项目加载；只起最小系统切片 — **P0 已通过**（链接期证据 + 运行时审计位） |
| A3 | Unity(D3D12) 渲染线 | `GL.IssuePluginEvent` 画出 ZEngine 三角形，宿主帧率不掉、无 device 冲突 |
| A4 | Blender(Python) 数据线 | Tier C 读 `.splat` / 写回 mesh+材质，无需 C++ 编译、无需 GPU |
| A5 | 能力降级 | 宿主把 `ZCap_ComputeShaders` 关掉 → 3DGS 效果自动不注册 GPU 档，改 CPU 档或明确报错 |
| A6 | 绑定一致性 | C#/Python/TS 声明由同一份元数据生成，参数个数与类型与 `ZEffect_GetParamSchema` 一致（前半句已达成，达成/未达成拆分见 §14.4） |
| A7 | 跨宿主对拍 | 同一效果包在 Unity 与 ZEngine standalone 渲染，误差在 `EFFECT_PACKAGE_SPEC.md §10` 阈值内 |

A3 与 A4 是两条**并行验证线**：一条验渲染/性能，一条验数据/AI/绑定，
跑通即证明三层架构成立，之后才铺 P2/P3 的宿主。

---

## 11. v0.1 明确不做（防止范围蔓延）

- 不把 `ZEditor.exe` 嵌入宿主（那是独立的窗口/主循环重构项目）。
- 不替换宿主的光照/渲染管线；效果一律叠加式，见 `EFFECT_PACKAGE_SPEC.md §8`。
- 不接管宿主的资产数据库、场景图、Undo、序列化格式。
- 不在 ABI 里塞网络服务、账号、License（产品层另立）。
- 不定义 3DGS / 海浪 / 2D转3D 的算法细节（在各自规格与效果包规格里）。
- 不承诺 Tier B 的跨进程实现在 v0.1 落地；v0.1 只定契约与同步语义。

---

## 12. 事实来源与已知偏差

- 本文"现状"一节的每条路径均在 2026-11-05 核实。**P0 已落地部分见 §14**：
  v0.1 骨架符号已存在于 `engine/Source/Runtime/Host/`，不要按"尚未实现"
  去理解全文；§14 明确列出了哪些仍只是契约。
- `doc/MULTI_API_RHI_GUIDE.md` 只列 3 个 RHI 后端、已过时（实际 4 个，见
  `engine/CMakeLists.txt`）；不要用它推断 Tier 支持范围。
- `doc/PHASE1_FOUNDATION_PLAN.md` / `PHASE2_PLAN.md` 是历史引擎建设规划，
  按 `AGENTS.md §0` 不再是当前路线图。
- Unity / UE 源码树中未找到 DLSS / Streamline / NGX / Simplygon / Enlighten
  的插件声明，第三方中间件以**外部插件**分发；ZEngine 亦按此形态设计，
  不把可选能力硬编码进核心。

---

## 13. P0 落地记录（2026-11-05）

**文件**

| 文件 | 作用 |
|---|---|
| `engine/Source/Runtime/Host/ZHostABI.h` | 纯 C 可包含的契约头，定义 v0.1 surface |
| `engine/Source/Runtime/Host/ZHostPlugin.cpp` | std-only 实现，**不链接 ZRuntime** |
| `engine/Source/Runtime/Host/Test/ZHostAbiSmokeTest.cpp` | A1/A2 + 契约回归，63 项检查 |
| `engine/Source/Runtime/Host/Test/zhost_ctypes_probe.py` | Python ctypes 宿主探针，20 项检查 |
| `engine/Source/Runtime/Host/Test/CMakeLists.txt` | 测试 + 探针 DLL target |

`ZHostPlugin.cpp` 被 `Runtime/CMakeLists.txt` 的 `GLOB_RECURSE` 收进
`ZRuntime` 与 `ZRuntimeShared`，宿主实际从 `ZRuntimeShared.dll` 取符号。

**构建与验证**（VS 2022 generator，已实测通过）

```
cmake -S . -B build -DZENGINE_BUILD_HOST_ABI_SMOKE_TEST=ON
cmake --build build --config Debug --target ZHostAbiSmokeTest ZHostAbiProbe
ctest --test-dir build -C Debug -R ZHostAbi
```

结果：`ZHostAbiSmokeTest` 63 checks / 0 failures，
`ZHostAbiPythonProbe` 20 checks / 0 failures；`ZRuntime` 与
`ZRuntimeShared` 增量构建通过；`ctypes.CDLL(bin/Debug/ZRuntimeShared.dll)`
取到 `ZPlugin_GetAbiVersion() == 0x100`。

**A2 的真正证据是链接期**：两个测试 target 都只编译 `ZHostPlugin.cpp`，
include root 只是 `engine/Source`，不链接 ZRuntime / ZSlate / 任何 3rdparty。
加载路径里一旦出现 `RenderSystem` / `WindowSystem` / `AssetManager` 的引用，
链接立刻失败。运行时的 `startup_audit_bits == 0` 只是补充自证。

---

## 14. 实现状态与规格修订（v0.1）

### 14.1 已导出（宿主现在就可以调用）

P0 surface：`ZPlugin_GetAbiVersion`、`ZPlugin_GetInfo`、`ZPluginLoad`、
`ZPluginUnload`、`ZHost_ComputeInterfaceGUID`、`ZHost_GetInterface`、
`ZHost_RegisterInterface`、`ZHost_InterfaceCount`、`ZHost_InterfaceAt`、
`ZHost_QueryCapabilities`、`ZPlugin_QueryRequirements`、
`ZRender_GetEventAndDataFunc`、`ZHost_GetDiagnostics`、
`ZPlugin_GetLastError`。

A3-render 追加：`ZTexture_FromNative` / `ZTexture_GetNative` /
`ZTexture_Release`（句柄借用层）。

A3-overlay 追加：`ZEffect_Dispatch` / `ZEffect_GetDispatchCount`，以及
`ZEffectInputRole` / `ZEffectDispatchDesc` / `ZEffectBackendVTable` 三个类型。
内核只做校验与透传：所有纹理句柄必须是活视图、**任何 input 不得与 output
别名**（否则会写回宿主资源）、必须已注册 `ZHost.EffectBackend`；只有成功才
递增 per-host 派发计数。**ABI 仍为 0.1.0** —— 两次都只追加导出与新类型，
不改动任何已有结构体布局或函数签名，属 minor 兼容，不触发 §4 的 major 拒绝。

### 14.2 契约已定义但**尚未导出**（不要按已有代码去搜）

`ZRender_GetEventFunc`（无 data 版本，需显式 host 绑定）、`ZAsset_*`、
§7 初稿的 `ZEffect_Load` / `ZEffect_SetParam` / `ZEffect_GetParamSchema` /
`ZEffect_Tick` / `ZEffect_OnRenderEvent` / `ZEffect_Unload`、`ZMcp_*`、
Tier B 跨进程实现、`engine-mcp`、`IInferenceProvider`、效果包加载、
效果参数 `schema.json` 生成。
（C ABI 的**多语言绑定生成已由 A6 落地**，见 §9 / §14.4；这里剩下的是
效果参数 schema，不是 ABI 声明。）

`ZTexture_*` 仍只做**句柄借用与所有权**；把 `native_handle` 解释成
`ID3D12Resource*` 并绑描述符的职责在 L3 Bridge，A3-overlay 的 WARP harness
已在 Unity/D3D12 一侧验证过这条转换（`ZTexture_GetNative` →
`ID3D12Resource*`），其它图形 API 未实现。宿主的**最终合成 pass**由宿主自己
完成，插件不参与。`EFFECT_PACKAGE_SPEC.md` 除 §8 外仍是草案。

### 14.3 实现时对初稿的必要细化（这些以代码为准）

| 项 | 初稿 | 落地 |
|---|---|---|
| `ZHostDesc.caps` | 漏了，`ZHost_QueryCapabilities` 无处取值 | 新增 `ZCapabilities caps`，宿主自报能力；插件不臆造 |
| `writable_dir_utf8` | `void*` | `const char*` |
| ABI 编码 | 只说 major/minor | `major<<16 \| minor<<8 \| patch`，`ZHOST_ABI_GET_MAJOR/MINOR` |
| 接口 GUID | 只说 FNV-1a 64×2 | 增加 `ZHost_ComputeInterfaceGUID(name, out)`，宿主与插件用同一函数算，避免硬编码常量漂移 |
| 头文件导出宏 | 沿用 `EXPORT_RUNTIME` | **改为自带 `ZHOST_API`**：`ExportRuntime.h` 所有分支写死 `extern "C"`，纯 C 宿主无法 include；改照 `PlayerShell.h` 的 `#ifdef __cplusplus` 写法 |
| 诊断 | 无 | 新增 `ZHost_GetDiagnostics` + `ZStartupAuditBit`（A1/A2 可测性）。全局 live-instance 计数是诊断量，**不承载实例状态**，不违反 §1.8 |
| 句柄失效 | 未说明 | `ZPluginUnload` 后 handle 立即失效（与 `free()` 同契约），宿主不得再传入；这是外部宿主最易踩的坑 |
| 重复注册同 GUID | 未说明 | 覆盖并保留原始顺序（Unity `RegisterInterface` 语义），`InterfaceCount` 不重复增长 |
| Tier 选择 | 只说求交集 | v0.1 骨架无渲染实现时，A/B **一律降到 C 并写日志**，绝不"声明支持却什么都不画" |
| `ZPlugin_QueryRequirements` | 未定义无效果时的行为 | 返回 `ZResult_InterfaceNotFound` 且把 out 参数清零，宿主据此不注册效果 |
| 渲染事件 | 声明了 `ZRender_GetEventFunc` | v0.1 只导出带 data 的版本（`data` 即 `ZHandle`），避免引入进程级默认实例；无 data 版本留到 P1 用显式 `ZRender_SetActiveHost` 绑定 |
| `ZTexture_*` 句柄类型 | `ZHandle* out_tex` | 改用独立的 `ZTextureHandle`（`ZTextureView*`），避免与宿主会话句柄混淆；句柄表让已释放句柄返回 `BadArgument` 而非解引用野指针 |
| Tier A 升级 | 只说"求交集" | `ZPluginLoad` 恒为 C —— 那时还没有渲染实现；只有宿主注册 `ZHost.RenderEventHandler` 且声明 `RenderPassInjection\|DepthNormalInput` 才升 A，这是「能力兑现」的实证 |
| 设备接入位置 | 未定义 | 属于 Unity L3 Bridge 的 `ZUnityBridge_*`，**不进通用 ABI**。只认 `IUnityGraphicsD3D12v7`（v2..v6 vtable 下标不同，查不到就降级不猜）；`GetDevice` 在首次渲染事件捕获（渲染线程约束）；`CommandRecordingState` 借宿主当前 command list |
| ABI 版本 | 0.1.0 | 追加 `ZTexture_*` / `ZEffect_*` 导出不改动任何已有结构体/签名，保持 0.1.0（minor 兼容） |
| §7 的 `ZEffect_Dispatch` | 效果实例的渲染事件入口 | A3-overlay 已占用同名但签名不同；初稿改名为 `ZEffect_OnRenderEvent`，避免 C ABI 符号冲突 |
| 叠加式派发 | 未定义 | `ZEffect_Dispatch(host, desc, command_list)`：内核校验活句柄 + **禁止 input/output 别名** + 查 `ZHost.EffectBackend` + 透传 `command_list`；GPU 操作全在 L3 Bridge。`ZEffectDispatchDesc` 的 `inputs` 按 `ZEffectInputRole` 索引，可空 |
| `effect_id` 所有权 | 未定义 | `ZUnityBridge_QueueEffect` 深拷贝 UTF-8 字符串，渲染事件内再拷出锁后取 `c_str()`，避免跨线程悬垂；队列一次性消费，失败保留到下帧 |

### 14.4 §10 验收状态

| # | 状态 |
|---|---|
| A1 | **已通过**（native A1.1–A1.6 + Python 跨语言 A1） |
| A2 | **已通过**（链接期证据 + `startup_audit_bits == 0` + Python 侧同样干净；A3-overlay 后 `ZHostAbiSmokeTest` / ctypes 探针仍 2/2 通过） |
| A3 | **三阶段均已落地**（`doc/plugin/UNITY_HOST_A3.md`）：Unity UPM 包 `com.zengine.host` + `ZEngineHost.dll`；control 13 native + 30 C# checks，render 的 WARP D3D12 harness 20 checks（含读回像素），overlay 的 WARP harness 22 checks（读回证明 output RT 正确且宿主 color 逐字节未变）。**仍未覆盖**：由 Unity 渲染线程触发回调、真实 Unity 管线里的三角形 PSO 与最终合成 pass —— 本机无 Unity 2023.1 编辑器 |
| A4 | **数据线已落地**（`doc/plugin/BLENDER_HOST_A4.md`）：`integration/blender/zengine_host/` 的 Python add-on + manifest、ZPLS / 社区 `.splat` / 官方 3DGS + 彩色点云 `.ply` Translator、代理 mesh + 顶点色材质写回；离线 **80 tests / 0 failures**，含「强制 DLL 缺失时导入仍成功」与 native Tier C / `startup_audit_bits == 0` 会话。**仍未覆盖**：真实 Blender 内导入（本机无 `bpy`） |
| A5 | 待 P1 之后 |
| A6 | **绑定生成已落地**（`doc/plugin/BINDINGS_A6.md`）：`ZHostABI.h` 为唯一真源，`ZHeaderTool.py bindings` 生成 C# / Python / TS / GDScript / MCP 共 7 个产物；CTest `ZHostAbiBindingsCheck` + `ZHostAbiBindingsUnitTests`（19 项）全过，五语言参数个数逐一与 IR 对拍，漂移返回 1。**未达成**：`ZEffect_GetParamSchema` / 效果参数 `schema.json` 仍无代码，§10 A6 的后半句待效果包落地 |
| A7 | 待 P1 之后 |
