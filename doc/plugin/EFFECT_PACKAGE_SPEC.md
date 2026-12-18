# Effect Package v0.1 规格（跨宿主效果包）

> **状态：草案 v0.1 —— 先定规格，再写代码。本文定义格式与契约，不代表代码已落地。**
> **例外（2026-11-05）**：两处已有代码与离线实证 ——
> ① §4.2 的 ZPLS 二进制读写、社区 `.splat` Translator、官方 3DGS /
> 彩色点云 `.ply` Translator、代理 mesh 在
> `integration/blender/zengine_host/{zpls.py,zply.py,proxy_mesh.py}` 落地
> （A4，80 unittest 全过）；② §8 的叠加式集成契约由 `ZHostABI.h` 的
> `ZEffectDispatchDesc` / `ZEffect_Dispatch`、`ZUnityBridge_*` 的一次性
> 效果队列与 `integration/unity/native/ZUnityOverlaySmokeTest.cpp`
> （WARP D3D12，22 checks / 0 failures，读回证明宿主输入纹理逐字节未变）落地。
> 其余章节（效果包打包格式、shader / 参数 schema、预览对拍、E1–E7）仍是草案。
> 范式来源：`doc/GPU_SPINE_INTERCHANGE_FORMAT.md`，`AGENTS.md §2.44`
> （"同一个子模块 = 同一份代码"，跨端一致性靠结构性保证，不靠对拍镜像）。
> 前置文档：`doc/plugin/ZHOST_ABI_SPEC.md`（能力查询 / Tier / 资源互操作）。
> 决策来源：`AGENTS.md §0`（2026-11-05 产品定位变更）。

---

## 0. 为什么要有这一层

新目标下，"内置各种演示效果"不是"ZEngine 里放几个 demo 场景"。当前
`projects/` 只有 `DeviceSmoke/`，海浪 / 水体 / 2D转3D 的**效果实现**全仓
0 命中；3DGS 目前只有 A4 的**数据层**（ZPLS / `.splat` / `.ply` Translator /
代理 mesh，见 §4.2），还没有渲染内核；
MegaLights 只有渲染内核 + `r.MegaLights.SpawnTestLights` 调试灯环
（`doc/rendering/MEGALIGHTS_DESIGN.md`），没有成品效果。

真正的产品是**一份效果包，能在 Unity / Godot / UE / Blender / Maya /
3ds Max / Substance / ZEngine standalone 上加载并得到一致的画面**。
没有包格式，每个宿主就得各写一份实现，跨宿主一致性立刻失守——这正是
`AGENTS.md §2.44` 记的教训：曾经有 C# 镜像，后来删掉，改成共享同一份
C++ 子模块。

---

## 1. 五条核心原则

1. **一份 core，N 份呈现**。算法与公式只有一份 std-only C++ 实现 + 一份
   shader 源；GLSL / HLSL / Metal 产物由它派生。禁止每宿主复制公式
   （`AGENTS.md §2.44`：`engine/shader/include/` 下只放转发头，公式在子模块里）。
2. **效果不拥有场景**。不持有相机、灯光列表、Actor、主循环。只消费宿主给的
   view / depth / normal / GBuffer，输出一张 RT 或一组 draw item 或一份资产数据。
3. **叠加式，不替换管线**。这是与 ZEngine 内部实现最大的差别，见 §8。
4. **能力声明 + 自动降级**。包必须声明 required / optional 能力与每个 Tier 的
   降级策略；加载时由 `ZHost_QueryCapabilities` 求交集决定档位，见 §7。
5. **数据 / 计算 / 呈现分离**。DCC 与 AI 软件可以只取数据（Tier C），完全
   不需要 GPU。

---

## 2. 包布局

```
<effect_id>.zeffect/                # 目录形态；发布可打成 .zbundle
├── effect.json                     # 清单（本文 §3），UTF-8，必需
├── schema.json                     # 参数 schema，由 ZHeaderTool 反射生成（§9）
├── core/                           # std-only 算法，编译产物/源码引用
│   ├── <effect_id>_core.h
│   └── <effect_id>_core.cpp        # 不含任何宿主头、不含 RHI 调用
├── shader/
│   ├── common/<effect_id>.h        # 单一公式源（跨语言共享的数学）
│   ├── glsl/<pass>.{vert,frag,comp}
│   ├── hlsl/<pass>.{vert,frag,comp}.hlsl
│   └── variants.json               # variant key 定义
├── data/                           # .zasset / .splat / .ply / 贴图 / LUT
├── golden/                         # 对拍基准（§10）
│   ├── reference.exr
│   ├── metrics.json
│   └── capture.rdc                  # 可选，RenderDoc 抓帧
└── README.md                       # 效果说明与宿主限制
```

**单一公式源**是硬要求：参考 `AGENTS.md §2.44` 的失败教训——公式一旦在
引擎侧和子模块侧各存一份，改动必然漂移；`engine/shader/include/` 只允许放
转发头。

---

## 3. `effect.json` 清单

```json
{
  "spec_version": 1,
  "abi_min": "0.1.0",
  "id": "zengine.ocean",
  "guid": "<32-char lowercase hex, 见 §3.1>",
  "version": "1.0.0",
  "display_name": "Ocean Waves",
  "tiers": ["A", "B", "C"],
  "inputs":  ["view", "depth", "normal", "color"],
  "outputs": ["color_rt", "draw_items", "assets"],
  "capabilities": {
    "required": ["FloatRenderTargets"],
    "optional": ["ComputeShaders", "StorageBuffers", "IndirectDispatch",
                 "BindlessTextures", "DepthNormalInput", "RenderPassInjection"],
    "min_bindless_sampled_images": 0,
    "min_texture_size": 2048
  },
  "params": "schema.json",
  "shaders": [
    { "pass": "ocean_surface", "stage": "vertex",   "backend": ["glsl", "hlsl", "metal"], "entry": "main" },
    { "pass": "ocean_surface", "stage": "fragment", "backend": ["glsl", "hlsl", "metal"], "entry": "main" },
    { "pass": "fft_spectrum",  "stage": "compute",  "backend": ["glsl", "hlsl", "metal"], "entry": "main",
      "requires": ["ComputeShaders", "StorageBuffers"] }
  ],
  "data": ["data/ocean_lut.zasset"],
  "golden": "golden/metrics.json",
  "fallbacks": [
    { "from": "TierA", "when_missing": ["ComputeShaders"], "to": "TierA_vertex_gerstner" },
    { "from": "TierA_vertex_gerstner", "when_missing": ["FloatRenderTargets"], "to": "TierC_normalmap" }
  ]
}
```

### 3.1 关键字段语义

| 字段 | 规则 |
|---|---|
| `guid` | 沿用 `AGENTS.md §2.1`：绝对路径 lowercase 后 FNV-1a 64×2 得到 32 字符小写 hex。效果 ID 改名必须换 GUID，宿主据此去重 |
| `abi_min` | 与 `ZHOST_ABI_SPEC.md §4` 的版本协商一致；`major` 不等直接拒绝加载 |
| `tiers` | 包声称支持的 Tier 列表；实际档位由宿主能力求交集决定 |
| `inputs` | 只允许枚举值：`view` / `depth` / `normal` / `color` / `gbuffer` / `splat` / `mesh` / `image` / `none`。宿主不提供的 input 必须在 `fallbacks` 里有出路 |
| `outputs` | 只允许：`color_rt` / `draw_items` / `assets` / `lighting_rt`。**不允许** `swapchain` / `present` —— 效果不得自行呈现 |
| `capabilities` | 名字必须逐字对应 `ZCapabilityBit`（`ZHOST_ABI_SPEC.md §6`） |
| `shaders[].backend` | 产物按现有缓存规则生成，见 §6 |
| `fallbacks` | 有向无环图；加载时做环路检测，有环则拒绝该包 |

**校验门禁**：`effect.json` 由 schema 校验；缺 `capabilities.required`、
`outputs` 含 `present`、fallback 成环、`shaders[].requires` 引用了未声明的
optional 能力 → 打包失败。

---

## 4. 二进制数据格式

### 4.1 `.zasset` 容器（复用现状）

沿用 `engine/Source/Runtime/Asset/AssetFile.h:47-59` 的 176 字节前缀：

```c
struct AssetFileHeader {          /* magic 0x5A415353 "ZASS", version 1 */
    uint32_t magic; uint32_t version;
    char guid[37]; char asset_type[64];
    uint64_t metadata_offset, metadata_size, data_offset, data_size;
    uint64_t reserved[4];
};  /* static_assert sizeof == 176 */
```

效果包内的 `.zasset` 由 `AssetManager::WriteObjectToDiskThreadSafe` 写出
（当前唯一真实写入路径），`asset_type` 填 `EffectParamBlock` / `SplatCloud` /
`OceanLUT` 等。**不要**复活 `AssetFile` 的 stub 读写
（`AssetFile.h:3-34` 明确它们从未实现）。

### 4.2 3DGS splat 记录（v0.1 新增）

固定 64 字节、little-endian、无 padding 歧义；数组按 `count` 紧密排列，
文件头 32 字节：

```c
struct ZSplatHeader {
    uint32_t magic;      /* 0x534C505A，little-endian 字节字面 b"ZPLS" */
    uint32_t version;    /* 1 */
    uint64_t count;
    uint32_t sh_degree;  /* 0 = DC only */
    uint32_t flags;      /* bit0 = has_rest_sh, bit1 = has_precomputed_sort_key */
    uint64_t reserved[1];
};  /* 32 bytes */

struct ZSplatRecord {
    float position[3];   /* world space, metres */
    float scale[3];      /* log-scale，指数在 common/<effect>.h 里定义 */
    float rotation[4];   /* quaternion, xyzw, normalised */
    float opacity;       /* 已过 sigmoid 的 alpha */
    float sh_dc[3];      /* RGB DC 项 */
    float padding[2];
};  /* 16 floats = 64 bytes，可直接零拷贝上传 SSBO */
```

**§4.2 修订（A4 落地时实测，2026-11-05）**：初稿的常量与注释有三处矛盾，
按「注释声明的定长」为准修正：① `reserved[2]` 会算出 40 B，改为
`reserved[1]` 才是 32 B；② `padding[1]` 只有 60 B，改为 `padding[2]`
才是 64 B；③ `0x53504C5A` 以 LE 落盘得到的是 `b"ZLPS"`，改为
`0x534C505A` 让文件头字面就是 `b"ZPLS"`。这三处由
`integration/blender/zengine_host/zpls.py` 的模块级 `assert` 锁死。

**实现状态**：ZPLS 读写 / 社区 `.splat` Translator / `.ply` Translator /
代理 mesh 已在 `integration/blender/zengine_host/` 落地（纯 Python，A4），
见 `doc/plugin/BLENDER_HOST_A4.md §8`。80 unittest 全过。

- 更高阶 SH 系数存在数据段尾部，按 `sh_degree` 推长度，**不进** `ZSplatRecord`
  （保证记录定长、可零拷贝上传为 SSBO / instance attribute）。
  **布局（A4 落地时定稿）**：`sh_rest` 为 `float32` 紧密数组，按 **splat-major
  × channel-major** 排列 —— 每个 splat 连续存 `N = (degree+1)^2 - 1` 个 R 系数、
  `N` 个 G 系数、`N` 个 B 系数，再进入下一个 splat；总长度
  `count × N × 3 × 4` 字节。这与官方 3DGS PLY 的 `f_rest_<i>` 顺序一致
  （Blender `ply_import_gsplat.cc:133-137` 注明 channel-major），
  因此 `.ply ↔ ZPLS` 这一段是纯字节搬运，无需重排。
- `.ply` / 社区 `.splat` 的导入由 Translator 负责（对应
  `ZHOST_ABI_SPEC.md §5 Tier C`），核心只读 `ZPLS`。`.ply` 写回只出
  官方 3DGS 方言；彩色点云 `.ply` 是**只导入**的兼容 profile。
  字段与激活函数约定见 `doc/plugin/BLENDER_HOST_A4.md §8.1`。
- 深度排序键在运行时算，不落盘：`flags.bit1` 只表示"附带预计算键"的可选优化。

### 4.3 参数块

`EffectParamBlock` 是 `key → value` 的 POD 表，布局与 `schema.json` 一一对应；
运行时通过 `ZEffect_SetParam(key, value_utf8)` 修改，不经序列化结构。
理由同 `ZEngineToolApi.h:6-12`：不给 ABI 引入变长容器与类型系统。

---

## 5. 交付的四种最小能力

| 效果 ID | 复用现状 | 新增 | 最小验收 |
|---|---|---|---|
| `zengine.ocean` | 4 RHI 后端、RenderGraph、shader 编译缓存 | FFT / Gerstner 频谱、白沫与水下散射、参数 schema | 同一 `effect.json` 在 Unity 与 standalone 出图，误差达 §10 阈值 |
| `zengine.megalights` | **内核已落地**：1024 灯、8×8 tile cull、随机直接光、时域+空域降噪、DX12(`hlsl/rp1/megalights_deferred.frag.hlsl`) + Vulkan(`glsl/megalights_deferred.frag`) | 改造成叠加式输出（§8）、效果包封装、去掉对自有 `RenderScene`/CVar 的依赖 | 宿主提供 depth/normal 后输出 `lighting_rt`，宿主合成后可见 1024 灯 |
| `zengine.gaussian_splat` | Bindless、间接绘制、`RHI::supports*` 能力查询、Nanite 的 GPU-driven 经验 | `ZPLS` Translator、GPU radix sort、tile-based 光栅化、SH 评估、CPU 排序降级档 | 同一 `.zpls` 在 Unity / Blender 显示一致；WebGL2 自动降 CPU 档 |
| `zengine.image_to_3d` | `tools/renderdoc-mcp`、`agentkit` verify/eval、AssetImporter | `IInferenceProvider` 三档 + mesh/材质回写 Translator | AI 一句话生成资产，回写成功且 eval 报告通过 |

**注意 `zengine.megalights` 的现状边界**：`MEGALIGHTS_DESIGN.md:27-31` 说明它在
ZEngine 内部是**替换** `deferred_lighting` pass 的（`r.MegaLights.Enable` 时跳过
`PointLightShadowPass`、`MainCameraPass` 换 shader）。这在插件形态下不可行，
必须按 §8 重构成叠加式；内核的 tile cull / 随机采样 / 降噪算法可保留，
管线挂接点要换。

---

## 6. Shader 契约

1. **绑定槽全局约定**：所有效果共用一张固定槽位表（view uniform / depth /
   normal / color / output RT / splat buffer / light buffer），由
   `shader/common/zfx_bindings.h` 单点定义。禁止各效果自行编号——宿主注入
   pass 时无法为每个效果改描述符布局。
2. **单一公式源**：数学公式只在 `shader/common/*.h`；GLSL / HLSL 版本通过对
   同一份头做宏适配生成，不手写第二份（沿用 `AGENTS.md §2.44` 转发头规则）。
3. **变体与缓存**：沿用现有三套缓存命名，不另起炉灶
   （`AGENTS.md §2.2`）：
   - DX12：`<src-hash>_<stage>_<variant-hash>.dxil`（`DX12ShaderCompiler`）
   - Vulkan：`<src-hash>_<stage>_<variant-hash>.spv`（`ShaderCompiler`）
   - ShaderLab：`<src-path-hash>_<sub>_<pass>_<variant-hash>_<stage>.spv`
   - include 头追踪已有（`scanIncludesRecursive`，DX12 + Vulkan），效果包 shader
     直接受益；WebGL2 无宿主侧编译器，按 §7 降级。
4. **每帧 uniform 桥**：参考 `AGENTS.md §2.39` Lumen 的教训（"哪份
   UpdatePerFrameBuffer 是真身"），效果包只允许一个 per-frame uniform 写入点，
   并在 `effect.json` 里声明其 owner，禁止多处各写一份导致时隐时现。

---

## 7. 能力分级与降级矩阵

能力名对应 `RHI.h:677-680` 的
`supportsComputeShaders / supportsStorageBuffers / supportsIndirectDispatch /
supportsFloatRenderTargets` 与 `RHI.h:637-639` 的 bindless 数量查询；
分级思想沿用 `AGENTS.md §2.44` GPUParticle 的 Tier-1/2/3（Tier 1 无状态、
闭式解、可在无 compute 的 GLES3.0 / WebGL2 上跑）。

| 效果 | 满配档 | 降级 1 | 降级 2 / Tier C |
|---|---|---|---|
| Ocean | compute FFT 频谱 + 顶点位移 + 白沫 | 顶点 Gerstner 波（无 compute） | 静态法线贴图 / 导出位移网格 |
| MegaLights | 随机直接光 + 时域/空域降噪 + 1024 灯 | 固定上限 N 灯传统循环 | 导出烘焙光照贴图 |
| 3DGS | GPU radix sort + tile 光栅 + 高阶 SH | CPU 排序 + DC-only SH | 导出点云 / 代理 mesh |
| Image-to-3D | 本地 ONNX 推理 | 云端 API | 外部进程（ComfyUI），仅回写资产 |

**硬规则**：
- `WebGL2RHI.h:100-103` 四个 `supports*` 全 false，`supportsFloatRenderTargets`
  也 false；任何效果包若无 Tier C 或等效降级路径，不得声明支持 WebGL2。
- 降级**在加载时决定**（`ZPlugin_QueryRequirements` 求交集），不是运行时
  try/catch。沿用 `AGENTS.md §2.43`："ask before you record"，底层仍保留
  失败兜底，因为能力为 true 不保证该 SPIR-V 在后端能建管线。
- 降级后必须写日志说明"因缺 X 从档 P 降到档 Q"，否则跨宿主不一致时无从归因。

---

## 8. 叠加式集成契约（最容易踩的坑）

```
宿主 depth / normal / GBuffer / view
        ↓ (ZTexture_FromNative，零拷贝借用)
   ZEffect_Dispatch → 效果 pass
        ↓
   输出 RT（lighting_rt / color_rt）或 draw_items
        ↓ (ZTexture_GetNative，宿主取回)
   宿主自己的合成 pass
```

**效果绝不**：替换宿主的 deferred/forward 光照 pass、创建 swapchain、
调用 Present、修改宿主 render pass 状态而不恢复。

宿主侧对应挂接点：

| 宿主 | 挂接点 | 参考 |
|---|---|---|
| Unity | `IUnityRenderingExtensions.h` 的 `CustomBlit` / `UpdateTexture` / `kUnityRenderingExtUserEventsStart`；`GL.IssuePluginEvent` | `../unity2023.1/Runtime/PluginInterface/Headers/` |
| Unreal | `FSceneViewExtensionBase` + `FRDGBuilder` pass；跨进程用 `TextureShare.uplugin` | `Engine/Plugins/VirtualProduction/TextureShare/` |
| Godot | 自定义 render / compositor effect 回调 | — |
| DCC | Tier C 为主；viewport 预览走 Tier B 共享纹理 | UE `PixelStreaming` 为协议参考 |

MegaLights 从"替换管线"改成"叠加输出"正是这条契约的直接后果；
`doc/rendering/MEGALIGHTS_DESIGN.md` 描述的是 ZEngine **内部**接法，
插件形态下按本文执行，两者并存、不要互相覆盖文档。

---

## 9. 参数 schema 与绑定生成

`schema.json` 由 `ZHeaderTool` 从同一份反射元数据生成，同时产出
C# / Python / GDScript / TS 声明与 MCP tool schema（见
`ZHOST_ABI_SPEC.md §9`）。字段：

> **状态（A6 之后，2026-11-05）**：上段后半句已落地 ——
> `ZHeaderTool.py bindings` 从 `ZHostABI.h` 生成 C# / Python / TS /
> GDScript 声明与 `integration/bindings/zhost_abi.tools.json`（MCP schema），
> 见 `doc/plugin/BINDINGS_A6.md`。这里说的**效果参数** `schema.json` 与
> `ZEffect_GetParamSchema` **仍未实现**：它们依赖效果包的参数声明，
> 不能从 C ABI 头凭空生成。A6 验收因此只完成前半句。

```json
{ "key": "wave_height", "type": "float", "min": 0, "max": 20,
  "default": 2.5, "unit": "m", "affects_variant": false,
  "display_name": "Wave Height" }
```

- `affects_variant: true` 的字段参与 shader variant key（避免为每个连续参数
  编译变体）；其余只走 uniform。
- `ZEffect_GetParamSchema` 返回的 JSON 必须与 `schema.json` 逐字同源，
  A6 验收用这条保证"AI 看到的参数"和"宿主 UI 看到的参数"一致。
- 命名沿用 `doc/CODING_STYLE.md`；跨边界一律 `const char* key/value`。

---

## 10. 对拍基准（差异化能力）

`golden/` 存放参考图（EXR，线性空间）、`metrics.json`、可选 RenderDoc 抓帧。

| 指标 | 阈值（v0.1 建议，待实测校准） |
|---|---|
| 跨宿主 SSIM | ≥ 0.98 |
| 单像素最大相对误差（线性空间） | ≤ 2%，允许 1 ulp 浮点差（沿用 `AGENTS.md §2.44` 单精度 sqrt 的教训） |
| 随机采样类效果（MegaLights / 3DGS） | 固定种子 + 固定帧序号，比较降噪收敛后的图，不比单帧 |
| 分辨率 / 色彩空间 | 必须在 `metrics.json` 里锁定；不同色彩空间不参与比较 |

**复用现有工具链**：`tools/renderdoc-mcp`（42 工具）读 GPU 帧、
`agentkit` 的 verify/eval harness 出 `EvalReport`、跨宿主截图对拍作为
"引擎即标签工厂"的延伸（`agentkit/README.md:14-23`）。
**跨宿主视觉一致性的自动验证**是别的插件项目拿不到的能力，应作为一等
产品特性而不是内部测试脚本。

注意：Tier B（跨进程、允许落后 1 帧）**不得**用于数值对拍，只比较
Tier A 或 Tier C 产物。

---

## 11. 验收

| # | 用例 | 通过标准 |
|---|---|---|
| E1 | 清单校验 | 缺字段 / fallback 成环 / `outputs` 含 `present` → 打包失败并给出行号 |
| E2 | 单一公式源 | `core/` 与 `shader/common/` 内无宿主头；`engine/shader/include/` 只有转发头 |
| E3 | 能力降级 | 关掉 `ComputeShaders` → Ocean 走顶点 Gerstner、3DGS 走 CPU 排序，日志写明原因 |
| E4 | WebGL2 | 无 compute / 无 float RT 环境下包不注册 GPU 档，宿主不崩、不黑屏 |
| E5 | 叠加式 | 效果卸载后宿主渲染结果与加载前逐像素一致（无残留状态） |
| E6 | 跨宿主对拍 | Unity 与 standalone 满足 §10 阈值；Tier B 不参与 |
| E7 | 参数一致性 | `ZEffect_GetParamSchema` == `schema.json` == 生成的 C#/Python/TS 声明 |

---

## 12. v0.1 明确不做

- 不定义效果编辑器 / 节点图 / 材质图（后续项目）。
- 不定义训练流程；2D转3D 只做推理 provider 抽象与结果回写。
- 不定义 License / 商店 / 网络分发协议。
- 不要求 Tier B 在 v0.1 实现，只定契约。
- 不修改 `doc/rendering/MEGALIGHTS_DESIGN.md`（它描述 ZEngine 内部接法，
  仍然有效）；插件形态的接法以本文 §8 为准。

---

## 13. 事实来源与已知偏差

- 本文"复用现状"一节的 MegaLights / RHI 能力查询 / shader 缓存 / `.zasset`
  header / GPUParticle 分级 / RenderDoc MCP / agentkit 均在 2026-11-05 核实，
  路径见各处引用。
- 海浪、水体、2D转3D 的效果实现当前**全仓 0 命中**（第三方库的
  "gaussian" 误命中不算）；3DGS 只有 A4 的数据层
  （`integration/blender/zengine_host/` 的 ZPLS / `.splat` / `.ply` / 代理 mesh），
  渲染内核仍为 0；`projects/` 只有 `DeviceSmoke/`。
- `doc/MULTI_API_RHI_GUIDE.md` 只列 3 个后端、已过时；实际 4 个见
  `engine/CMakeLists.txt`。
- `doc/PHASE1/2_*` 是历史引擎建设规划，按 `AGENTS.md §0` 不再是当前路线图。
