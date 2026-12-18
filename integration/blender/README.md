# ZEngine ⇄ Blender 宿主插件（A4 / Tier C 数据线）

把 `.zpls`（ZEngine ZPLS）、社区 `.splat` 或官方 3DGS / 彩色点云 `.ply`
读成 **代理 mesh + 顶点色材质**，写回 Blender 的 `bpy.data`。
不拥有 GPU、不接管资产数据库、不需要 C++ 编译。

规格：`doc/plugin/ZHOST_ABI_SPEC.md §10 A4`、
`doc/plugin/EFFECT_PACKAGE_SPEC.md §4.2`；
设计与验收：`doc/plugin/BLENDER_HOST_A4.md`。

## 目录

```
integration/blender/
├── zengine_host/                  # 可直接安装的 add-on 根目录
│   ├── blender_manifest.toml      # Blender 4.2+ extension manifest
│   ├── __init__.py                # bl_info（3.6~4.1 legacy）+ register/unregister
│   ├── zpls.py                    # ZPLS 读写 + 社区 .splat Translator + 按扩展名分派，纯 stdlib
│   ├── zply.py                    # 官方 3DGS / 彩色点云 .ply Translator，纯 stdlib
│   ├── proxy_mesh.py              # 四元数旋转 + billboard quad / point 代理，纯 stdlib
│   ├── zhost_abi_generated.py     # A6 生成：ctypes 结构体 / 签名 / sizeof（勿手改）
│   ├── zhost_ctypes.py            # ZHost C ABI 可选会话（能力协商 / A2 审计）
│   └── operators.py               # ImportHelper Operator + 顶点色材质
├── verify/
│   ├── fake_bpy.py                # 最小 bpy 假模块（离线 harness）
│   └── test_a4.py                 # unittest，80 tests
└── README.md
```

**为什么没有 CMake / C++**：A4 的验收标准是「无需 C++ 编译、无需 GPU」。
L2 与 L3 全部是 Python，`ZEngineHost.dll` 只是**可选**的能力协商层；
找不到 DLL 时自动降级 `python-only`，导入功能不受影响。

## 安装

- **Blender 4.2+**：把 `zengine_host/` 打包成 zip（或用
  `Edit > Preferences > Extensions > Install from Disk` 选该目录），
  manifest 会声明文件读取权限。
- **Blender 3.6 ~ 4.1**：`Edit > Preferences > Add-ons > Install...`
  选 `zengine_host/` 目录（legacy `bl_info`），勾选启用。
- 最低 `blender_version_min = 3.6.0`（需要 `mesh.color_attributes` 的
  `FLOAT_COLOR` / `POINT` domain）。

## 使用

`File > Import > ZEngine Splat (.zpls / .splat / .ply)`，选择文件；Operator 有两个选项：

| 选项 | 含义 |
|---|---|
| `Proxy = Billboard quads`（默认） | 每个 splat 4 顶点 / 2 面，rotation + scale 决定朝向与尺寸 |
| `Proxy = Point cloud` | 每个 splat 1 个孤立顶点，适合大点云 |
| `Size Scale` | 乘到 splat 的展开尺寸上 |

导入后生成：一个 `Mesh`（顶点 + 面 + `ZEngineColor` 顶点色属性）、
一个材质（`ShaderNodeAttribute` → Principled BSDF 的 Base Color / Alpha）、
一个挂到当前 Collection 的 Object。`bl_options` 含 `UNDO`，撤销由 Blender 管。

## 数据格式

- **ZPLS**：32 B 头（magic 字面 `b"ZPLS"`、version 1、count、sh_degree、
  flags、reserved）+ 每 splat 64 B 定长记录；高阶 SH 系数附在数据段尾部。
  规格见 `EFFECT_PACKAGE_SPEC.md §4.2`（A4 落地时修订过 3 处字节错误）。
- **社区 `.splat`**：无文件头，每 splat 32 B
  （`3×f32 position / 3×f32 scale / 4×u8 RGBA / 4×u8 quat(wxyz)`）。
  Translator 负责线性 scale ↔ log-scale、quat `wxyz` ↔ `xyzw`（归一化）、
  RGBA ↔ `sh_dc` + `opacity`。
- **`.ply` Translator（`zply.py`，双向 gsplat / 单向 pointcloud）**：
  字段约定对齐 Blender 5.0.4 源码
  `source/blender/io/ply/importer/ply_import_gsplat.cc` 与
  `source/blender/io/common/IO_gsplat.hh`。支持官方 3DGS
  （`f_dc_0..2` / `opacity` logit / `scale_*` log-scale / `rot_0..3` wxyz /
  `f_rest_*` channel-major，SH 0~3 阶即 0/9/24/45 个系数）与彩色点云
  （`red/green/blue` 或 `r/g/b`，可选 `alpha` / `scale_*` / `rot_*`）。
  支持 `ascii` / `binary_little_endian` / `binary_big_endian` 1.0 与
  char..double 标量类型；带 face 列表的网格 PLY 明确报错。
  写回只出官方 3DGS 方言（`binary_little_endian` 或 `ascii`），
  `pointcloud` 是只导入的兼容路径。详见 `doc/plugin/BLENDER_HOST_A4.md §8`。

## 离线验证（不需要 Blender）

在仓库根目录：

```
python -m unittest discover -s integration/blender/verify -v
```

本机实测 `Ran 80 tests — OK`。测试用 `verify/fake_bpy.py` 注入最小宿主
表面；覆盖格式布局与错误路径、`.splat` / `.ply` Translator 往返、
代理 mesh 顶点公式、Operator 写回（mesh / 顶点色 / 材质节点 / 对象链接 /
Undo 选项）、add-on register/unregister，以及两种 `HostSession` 模式：

- **强制 DLL 缺失**：导入仍返回 `{"FINISHED"}`，report 含 `python-only`。
- **有 DLL**：`ZPluginLoad` → `selected_tier == ZTier_C`、
  `startup_audit_bits == 0`、卸载后 0 泄漏（A2 在 Python 侧同样成立）。

可选：用环境变量 `ZENGINE_HOST_DLL` 指向预构建的 `ZEngineHost.dll` /
`ZHostAbiProbe.dll`；不设时按 add-on 目录与开发机常见路径查找。
DLL 是二进制产物，**不提交到仓库**。

## 边界与未覆盖

- 插件**不接管**宿主资产数据库、场景图、Undo、序列化格式
  （`ZHOST_ABI_SPEC.md §11`）；不写 `.zasset`、不写 `.blend`。
- 本机无 Blender / `bpy`，**真实 Blender 内导入未验证**，见
  `doc/plugin/BLENDER_HOST_A4.md §7`。
- 通用 ABI 绑定由 `ZHeaderTool.py bindings` 从 `ZHostABI.h` 生成
  （`doc/plugin/BINDINGS_A6.md`）；`zhost_ctypes.py` 只保留 DLL 发现与
  `HostSession`。**不要手改 `zhost_abi_generated.py`**，改头后重跑生成器，
  CTest 的 `ZHostAbiBindingsCheck` 会拦住漂移。
- `.ply` 的 `pointcloud` profile 是**只导入**路径；写回一律出官方 3DGS
  PLY，不生成带 face 的网格 PLY。
- Blender 支持 4 阶 SH（72 个 `f_rest_*`），ZPLS `_MAX_SH_DEGREE=3`，
  Translator 遇到 4 阶明确报错、不静默截断。
- 效果包加载（`effect.json` / 参数 schema / 预览对拍）、A7 跨宿主视觉对拍、
  AI 线（`engine-mcp` / `IInferenceProvider`）均未实现。
