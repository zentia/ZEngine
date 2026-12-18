# A4：Blender 宿主数据线（Tier C 纯数据回写）

> **状态：代码与离线验收已落地（2026-11-05，80 tests / 0 failures）；
> 三种输入格式 `.zpls` / 社区 `.splat` / `.ply` 全部打通。
> 真实 Blender 内的导入仍需在有 Blender 的环境手测，本机没有 `bpy`。**
> 前置：`ZHOST_ABI_SPEC.md`（P0 / §10 A4）、`EFFECT_PACKAGE_SPEC.md §4.2`。
> 主文档：`integration/blender/README.md`。
>
> Unity 参考源码按用户指定为 `G:/OSGame/unity-engine-source`
> （`UnitySourceInfo.txt:1-6`：Unity **2022.3.5f1**，`2022.3/release`）。

---

## 1. A4 的验收定义

`ZHOST_ABI_SPEC.md §10`：

> A4 | Blender(Python) 数据线 | **Tier C 读 `.splat` / 写回 mesh+材质，
> 无需 C++ 编译、无需 GPU**

与 A3 是**并行验证线**：A3 验渲染/性能（Tier A，借宿主 device），
A4 验数据/AI/绑定（Tier C，只写回数据）。两条都通，三层架构才算成立。

实现选择：把「无需 C++ 编译」推到极致 —— **导入功能完全不依赖 native DLL**。
`ZEngineHost.dll` / `ZHostAbiProbe.dll` 存在时用它做 `ZPluginLoad` 能力协商与
A2 副作用审计；不存在时（Linux/macOS 常态）自动降级 `python-only`，
Translator 与 mesh 写回照常工作。DLL 缺失不是错误，是一条被测试覆盖的
正常路径。

---

## 2. Unity 对照（已核实 G 盘源码）

项目约定「ZEngine 的所有实现都要参考 Unity 和 UnrealEngine」。A4 参考的是
Unity 的**自定义资产导入与 mesh 写回**，不是渲染管线。

| Unity（`G:/OSGame/unity-engine-source`） | Blender add-on（本次） |
|---|---|
| `Modules/AssetPipelineEditor/Public/ScriptedImporter.cs:18` `ScriptedImporter : AssetImporter`；`:22-28` native `GenerateAssetData` → C# `OnImportAsset(ctx)` | `operators.py` `ZENGINE_OT_import_splat(bpy.types.Operator, ImportHelper)` → `execute(context)` |
| `ScriptedImporter.cs:166-183` `ScriptedImporterAttribute(version, fileExtensions, AllowCaching)` 声明导入器版本与扩展名 | `blender_manifest.toml` / `bl_info` 声明 `blender_version_min`；`filter_glob = "*.zpls;*.splat;*.ply"` |
| `Editor/Mono/AssetPipeline/AssetImportContext.bindings.cs:39,42-51` `SetMainObject` / `AddObjectToAsset` 把新建对象交给 AssetDatabase | `bpy.data.meshes.new` / `objects.new` / `collection.objects.link` 把对象交给 blend 文件 |
| `Runtime/Export/Graphics/Mesh.cs:139-203` vertices / colors 等通道；`:1163-1204` `SetIndices` | `mesh.from_pydata(vertices, [], faces)` + `color_attributes.new(..., 'FLOAT_COLOR', 'POINT')` |
| `Mesh.cs:1216`、`GraphicsEnums.cs:1039-1042` 默认 UInt16（65535 顶点），`indexFormat = UInt32` 才突破上限 | `ProxyMesh` 默认 `quad` 模式每 splat 4 顶点，故设 `_MAX_PROXY_SPLATS=1e6` 上限；大点云提供 `point` 模式（1 顶点/splat） |
| 现成的点云导入先例：`Packages/com.unity.visualeffectgraph/Editor/Utilities/pCache/Importer/PointCacheImporter.cs:17-18,85,91-94`（`ScriptableObject` → `AddObjectToAsset` → `SetMainObject`） | 同构：插件解析二进制 → 创建宿主原生对象 → 宿主接管生命周期 |

**结论**：两边都是「插件解析文件 → 创建宿主原生对象 → 宿主接管资产库、
场景图、Undo、序列化」。因此 A4 严格遵守 `ZHOST_ABI_SPEC.md §11`：
不接管宿主资产数据库，不写 `.blend`，不注册自定义 ID 类型。

**版本差异备注**：G 盘是 2022.3.5f1，A3 文档此前引用的是
`../unity2023.1`。已核对
`G:/OSGame/unity-engine-source/Runtime/PluginInterface/Headers/IUnityGraphicsD3D12.h:64-94`
的 `IUnityGraphicsD3D12v7` GUID
（`0x4624B0DA41B64AAC, 0x915AABCB9BC3F0D3`）与
`integration/unity/native/ZUnityPluginInterface.h:51-52` **完全一致**，
所以 A3「只认 v7」的结论在这份源码上同样成立。

---

## 3. 规格修订：`EFFECT_PACKAGE_SPEC.md §4.2` 的三处字节错误

写实现时按规格落 `struct` 才发现三处自相矛盾，已同步修订规格：

| 项 | 初稿 | 实际 | 修订 |
|---|---|---|---|
| `ZSplatHeader.reserved` | `[2]` + 注释 32 B | 40 B | `[1]`，32 B |
| `ZSplatRecord.padding` | `[1]` + 注释 64 B | 60 B | `[2]`，16 floats = 64 B |
| `magic` | `0x53504C5A "ZPLS"` | LE 落盘是 `b"ZLPS"` | `0x534C505A`，文件头字面 `b"ZPLS"` |

`integration/blender/zengine_host/zpls.py` 用模块级
`assert _HEADER.size == 32` / `assert _RECORD.size == 64` /
`assert _COMMUNITY.size == 32` 把布局锁死，测试里也有对拍。

---

## 4. 三层落位

```
L3  zengine_host/operators.py       Blender 侧薄壳：Operator / ImportHelper / 材质节点
    zengine_host/zhost_ctypes.py    ZHost C ABI 可选会话（ctypes）
         ↕ ZHost C ABI（可选，只有能力协商 / 诊断走这里）
L2  zengine_host/zpls.py           ZPLS 读写 + 社区 .splat Translator + 扩展名分派，纯 stdlib
    zengine_host/zply.py           官方 3DGS / 彩色点云 .ply Translator，纯 stdlib
    zengine_host/proxy_mesh.py     四元数旋转 + billboard quad / point 代理，纯 stdlib
         ↕
L1  Tier C：只把 mesh + 顶点色材质写回宿主，不碰 GPU、不提交命令
```

L2 刻意不依赖 `bpy` / `mathutils` / `numpy` / ZEngine DLL：这样 A7
「同一 `.zpls` 在 Unity / Blender 显示一致」可以复用同一份顶点公式做跨宿主
对拍，而不是各写一遍。

**格式 Translator**：社区 `.splat` 每条 32 B
（`3×f32 position / 3×f32 scale / 4×u8 RGBA / 4×u8 quat(wxyz)`，
四元数编码 `round(q*128)+128`）→ ZPLS 64 B 定长记录：
线性 scale 转 log-scale、quat `wxyz` 转 `xyzw` 并归一化、
RGBA 转 `sh_dc` + `opacity`。反向同理（uint8 量化误差 ≤ 1/255）。
`.ply` Translator 见 §8，同样落在 L2、同样是纯 stdlib。

---

## 5. 数据写回契约

- `execute()` 只做四件事：`bpy.data.meshes.new` → `from_pydata` →
  `color_attributes` 写 DC 颜色 → `materials.append` 顶点色材质 →
  `collection.objects.link`。Undo 由 `bl_options = {"REGISTER", "UNDO"}` 交给 Blender。
- 材质用 `ShaderNodeAttribute(attribute_name="ZEngineColor")` 接
  Principled BSDF 的 Base Color / Alpha；alpha 混合属性按 `hasattr` 兼容
  3.x `blend_method` 与 4.2+ `surface_render_method`，不猜版本号。
- `HostSession` 的 `caps.bits = ZCap_DataWriteBack`、`graphics_api = None`、
  `requested_tier = Auto`，实测 `selected_tier == ZTier_C`、
  `startup_audit_bits == 0`（A2 在 Python 侧同样成立）。
- **不写 `.zasset`**：`AssetFileHeader` 的 C++ writer 是引擎侧的事；
  A4 的交付物是宿主原生对象，避免 Python 复刻一份序列化实现（沿用
  `scripts/threejs_to_zengine.py` 的「Python 出中间数据 + 引擎侧 writer 落盘」分工）。

---

## 6. 验收结果（本机实测，2026-11-05）

```
python -m unittest discover -s integration/blender/verify -v
Ran 80 tests in 0.034s — OK
```

本机 `bpy` / Blender CLI 均不存在，测试用 `verify/fake_bpy.py` 注入最小
宿主表面（只实现 `operators.py` 真正用到的 API，多用一个就会报错）。

覆盖：

| 组 | 内容 |
|---|---|
| Layout | ZPLS 32/64 B、社区 32 B、ctypes 的 176/32/72/32 B 布局对拍 |
| ZPLS | DC / SH rest 往返、空云、坏 magic / version / count 溢出 / 尺寸不符 / 未知 flags / sh_degree 越界 / sh_rest 长度不符、按扩展名分派 |
| Translator | 社区 `.splat` ↔ ZPLS 字段与量化误差、非 32 倍数拒绝、SH 拒绝 |
| PLY | 官方 3DGS 字段解码（logit / SH DC / wxyz / channel-major f_rest）、SH 0~3 阶双向往返、`.ply -> ZPLS -> .ply` 字节级一致、ascii / LE / BE、uchar..double 标量、彩色点云 profile、4 阶拒绝、头/数据各类损坏拒绝、`describe()`、按扩展名读写（39 项） |
| ProxyMesh | quad 4 顶点 2 面、顶点色、单位/旋转四元数轴向、point 模式、size_scale、上限与非法参数 |
| Operator | `.zpls` / `.splat` / `.ply`（gsplat 与彩色点云）导入生成 mesh + `FLOAT_COLOR/POINT` 顶点色 + 材质节点连线 + 对象挂载；坏文件 `CANCELLED`；register/unregister |
| HostSession | **强制 DLL 缺失时导入仍成功**（report 含 `python-only`）；本机找到 DLL 时 `native` 模式 Tier C / audit 0 / 卸载后 0 泄漏 |

关键证据：`test_import_zpls_creates_host_objects` 在 `HostSession` 被
patch 成必然找不到 DLL 的情况下仍返回 `{"FINISHED"}`，且 mesh、顶点色、
材质节点、对象链接全部成立 —— 这就是「无需 C++ 编译」的可测定义。

**待执行**（需要 Blender 3.6+）：按 `integration/blender/README.md` 安装
扩展，File > Import 分别选 `.zpls` / `.splat` / `.ply`，确认视口出现带顶点色的
代理四边形、Undo 可撤销。本机没有 Blender，**不宣称通过**。

---

## 7. 剩余工作

1. **真实 Blender 内验证**（唯一未做的 A4 门禁项）。
2. **A6 绑定生成已落地**（`doc/plugin/BINDINGS_A6.md`）：
   `zhost_ctypes.py` 与 P0 探针共用生成的 `zhost_abi_generated.py`，
   C# / TS / GDScript / MCP 同样由 `ZHostABI.h` 生成，`bindings --check`
   守住漂移。剩余的是 `ZEffect_GetParamSchema` 与效果参数 schema。
3. **A7 跨宿主对拍**：同一 `.zpls` 在 Unity 与 Blender 生成同一份
   `ProxyMesh` 顶点，按 `EFFECT_PACKAGE_SPEC.md §10` 阈值比对。
4. **效果包加载**：`effect.json` / ZPLS 打包 / 参数 schema / 预览基准
   仍是草案；A4 只打通单文件格式，不等于效果包可用。
5. **AI 线**：`IInferenceProvider` / `engine-mcp` / `ZAsset_*` / `ZMcp_*`
   均未实现。

---

## 8. `.ply` Translator（2026-11-05 补完）

规格 `EFFECT_PACKAGE_SPEC.md §4.2` 说 `.ply` 也由 Translator 负责，核心只认
ZPLS。`zply.py` 补齐这条链路：`load_splat_cloud()` 按扩展名把 `.ply`
交给 `from_ply_bytes()`，`save_splat_cloud()` 写回官方 3DGS PLY。
**纯 stdlib**，不引入 `bpy` / `numpy` / `plyfile` / native DLL。

### 8.1 字段真源（只读对照 `D:/blender`）

`D:/blender` 是 Blender 5.0.4 alpha 源码树，其
`source/blender/io/ply/importer/ply_import_gsplat.cc` 与
`source/blender/io/common/IO_gsplat.hh` 是本次字段约定的权威依据
（只对照语义，不复制代码）：

| 约定 | Blender 源码 | ZPLS 侧 |
|---|---|---|
| 必需 `f_dc_0..2` / `opacity` / `scale_0..2` / `rot_0..3` | `ply_import_gsplat.cc:55-119` | `_decode_gsplat` 逐项 `_require` |
| `opacity` 是 logit，`decode_opacity = 1/(1+exp(-x))` | `IO_gsplat.hh:113-117` | `sigmoid()` ↔ `logit()` |
| `scale_*` 是 log-scale，`decode_scale = exp(x)` | `IO_gsplat.hh:118-121` | **两边都存 log-scale，原样搬运**；`exp` 推迟到 `proxy_mesh.py:83-84` |
| `rot_0..3` 是 **w,x,y,z** | `ply_import_gsplat.cc:111,185-186` | `ZSplatRecord.rotation` 是 `xyzw`，显式换序 + 归一化 |
| `f_rest_*` **channel-major**（R 全部 → G 全部 → B 全部） | `ply_import_gsplat.cc:133-137,191-195` | `sh_rest` 数据段沿用同序，纯字节搬运 |
| `f_dc_*` 是 SH L0 系数 | `gpu_shader_math_spherical_harmonics.bsl.hh` `SH_C0` | 显示色 `0.5 + SH_C0 * f_dc`，**不 clamp** |
| 最多 4 阶 SH（72 个 `f_rest_*`） | `ply_import_gsplat.cc:35-38` | ZPLS `_MAX_SH_DEGREE=3`，72 个明确报错 |

`f_dc` 不 clamp 是刻意的：官方系数可推出超出 `[0,1]` 的颜色，clamp 会破坏
`.ply -> ZPLS -> .ply` 往返；显示端 clamp 由 `proxy_mesh._clamp01` 与
`zpls._byte()` 完成。

### 8.2 支持面与明确边界

- **格式**：`ascii` / `binary_little_endian` / `binary_big_endian` 1.0；
  标量 `char/uchar/short/ushort/int/uint/float/double` 及其 `int8..float64`
  别名；CRLF 头；`comment` 行里出现 `end_header` 子串也能正确按行切分。
- **profile 1 `gsplat`**：SH 0/1/2/3 阶（`f_rest` 数量 0/9/24/45），双向。
  写回按官方头文件习惯带 `nx/ny/nz` 占位 0。
- **profile 2 `pointcloud`**：`red/green/blue` 或 `r/g/b`（uchar 自动 /255），
  可选 `alpha`、`scale_*`（按线性半径解读再转 log）、`rot_0..3` 或
  `rot_x..rot_w`；缺省 scale = `log(0.01)`、rotation = 单位四元数。
  **只导入**，写回一律出 gsplat 方言。
- **明确拒绝**：`vertex` 上有 `property list`、存在非空 `face` 等其他
  element（网格 PLY）、缺必需字段、无颜色且无 `f_dc`、`f_rest_<i>` 编号不连续、
  72 个 `f_rest`（4 阶）、重复属性名、二进制截断、ascii 行数/列数不符。
  不做静默猜测 —— 网格 PLY 需要另一套 importer。

### 8.3 验证

`integration/blender/verify/test_a4.py` 新增 39 项（36 项 `TestPlyTranslator`
+ 3 项 Operator 集成），连同原有 41 项共 **80 tests / 0 failures**。
关键回归项是 `test_quaternion_wxyz_roundtrip_is_not_swapped`：实现时
`to_gsplat_ply_bytes` 曾把 `xyzw` 直接解包成 `w,x,y,z` 写进 `rot_0..3`，
非对称四元数往返立刻暴露该错误，已修复。
