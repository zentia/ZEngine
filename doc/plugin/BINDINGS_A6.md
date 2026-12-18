# A6：从同一份元数据生成多宿主绑定

> **状态：绑定生成与一致性门禁已落地（2026-11-05）；CTest 4/4、生成器
> 单测 19/19、C# probe 30/30、A4 41/41。**
> 前置：`ZHOST_ABI_SPEC.md §9`（绑定生成）、§10（A6 验收）、`BLENDER_HOST_A4.md`。
> Blender 参考源码：`D:/blender`（用户下载），Blender **5.0.4 alpha**。

---

## 1. A6 验收定义与本次达成范围

`ZHOST_ABI_SPEC.md §10`：

> A6 | 绑定一致性 | C#/Python/TS 声明由同一份元数据生成，参数个数与类型与
> `ZEffect_GetParamSchema` 一致

**本次达成前半句**（且覆盖 GDScript 与 MCP schema）：所有语言的类型、参数
个数/顺序/名字、枚举值、x64 布局都由 `ZHostABI.h` 一份头生成，参数个数在
C#/Python/TS/GDScript/MCP 五处逐一与 IR 对拍。

**后半句仍开放**：`ZEffect_GetParamSchema` 尚未实现（§7 初稿）、效果包
`schema.json` 仍是草案，没有"效果参数"这份数据可供对齐。硬造一个空
schema 只会制造假一致性，因此明确列为后续工作，不宣称 A6 全部通过。

---

## 2. 单一真源与 IR

```
engine/Source/Runtime/Host/ZHostABI.h   ← 唯一真源（纯 C 头，无任何手写副本）
        │  zht/abi_ir.py：去注释 / enum / struct / opaque / fnptr / ZHOST_API
        ▼
    ABI IR (JSON)：类型、字段、数组长度、枚举值、函数签名、x64 sizeof
        │  zht/abi_bindings.py：5 个 emitter
        ▼
    C# / Python(ctypes) / TypeScript / GDScript / MCP tool schema
```

**为什么不是复用 ZCLASS parser**：`zht/parser.py` 解析带 `ZCLASS/ZPROPERTY`
宏的 C++ 头；`ZHostABI.h` 是纯 C、没有反射宏，而它恰恰是每个宿主都要消费
的契约。给它加伪造的 C++ 注解会破坏 C ABI 的纯度，所以 A6 给 ZHeaderTool
增加了第二个窄前端，两个前端共用同一个 CLI 与"生成物不得手改"策略。

**头里的元数据注解**（唯一一处人工标注，改结构体时必须同步）：

```
ZHT_ARRAY_NAMES(ZHostDeviceHandles.reserved): reserved_0 ... reserved_3
ZHT_ARRAY_NAMES(ZEffectDispatchDesc.inputs): input_depth, input_normal, ...
ZHT_ARRAY_NAMES(ZEffectDispatchDesc.params): param_0 ... param_7
```

数组长度仍由头里的 `ZEffectInput_Count` / `8` / `4` 决定，注解只提供
C# 展开字段名（ByValArray 会让 `Marshal.SizeOf` 与 C `sizeof` 不一致）。

**x64 布局由 IR 自己算**（不是抄常量表）：字段按 C 对齐规则累加，得到
`ZHostDesc=176`、`ZHostDeviceHandles=72`、`ZEffectDispatchDesc=96` 等 10 个
值。生成物里的 `Expected*Size` 与 Python `EXPECTED_SIZES` 都来自这里，再被
C# `Marshal.SizeOf`、`ctypes.sizeof`、native 运行时三方实测反证。

Emitter 里只保留**语言编组策略**（不是 ABI 数据）：`CS_OUT_PARAMS`（哪些
参数是 `out`）、`CS_FLAGS_ENUMS`（能力位用 `[Flags] : ulong`）、
`PY_FNPTR_FIELDS`（`ZHostDesc.log_cb` 用 `LOGCB`）、C 枚举成员名去公共前缀
（`ZResult_OK` → `OK`）。ABI 本身一个字节都不在这些表里。

---

## 3. Unity / Unreal / Blender 对照

项目约定「ZEngine 的所有实现都要参考 Unity 和 UnrealEngine」。A6 另外参考了
用户新下载的 Blender 源码，因为它是**单一元数据生成多语言绑定**最直接的先例：

| 参考 | 证据 | 与 A6 的对应 |
|---|---|---|
| Blender 5.0.4 alpha | `D:/blender/source/blender/makesrna/intern/rna_define.cc` 用 `RNA_def_*` 描述一次 RNA；`makesrna` 由它生成 C API 与 Python 绑定 | `abi_ir.py` 描述一次 IR，5 个 emitter 生成 5 种语言 |
| Blender | `D:/blender/source/blender/makesrna/CMakeLists.txt` 把生成产物编入构建 | `Host/Test/CMakeLists.txt` 用 `--check` 让生成物成为 CTest 门禁 |
| Unity | `G:/OSGame/unity-engine-source/Modules/AssetPipelineEditor/Public/ScriptedImporter.cs` 由属性声明版本/扩展名，工具生成导入入口 | 头里的 `ZHT_ARRAY_NAMES` 注解同类元数据 |
| Unreal | UHT 从 `UCLASS/UPROPERTY` 生成 `.generated.h` | `ZHOST_ABI_SPEC.md §9` 原本就以 `zengine.d.ts` 为先例 |

---

## 4. 生成产物（7 个文件，全部提交到仓库）

| 语言 | 路径 | 说明 |
|---|---|---|
| C# | `integration/unity/com.zengine.host/Runtime/ZHostABI.generated.cs` | namespace 级 enum/struct/delegate + `partial class ZHostABI` 的 P/Invoke 与 `Expected*Size` |
| Python | `integration/blender/zengine_host/zhost_abi_generated.py` | Blender add-on 随包分发 |
| Python | `engine/Source/Runtime/Host/Test/zhost_abi_generated.py` | P0 ctypes 探针 |
| TypeScript | `integration/bindings/zhost_abi.d.ts` | 声明（编辑器 TS 侧） |
| GDScript | `integration/bindings/zhost_abi.gd` | 常量 + `STRUCT_SIZES` + `FUNCTION_SIGNATURES`（Godot 待 GDExtension） |
| MCP | `integration/bindings/zhost_abi.tools.json` | 19 个导出函数各一个 tool 的 `inputSchema` |
| IR | `integration/bindings/zhost_abi.ir.json` | 落盘的 IR，供人工核对 / 未来 schema 同源 |

生成命令（仓库根）：

```
python engine/tools/ZHeaderTool/ZHeaderTool.py bindings ^
  --header engine/Source/Runtime/Host/ZHostABI.h ^
  --csharp integration/unity/com.zengine.host/Runtime/ZHostABI.generated.cs ^
  --python integration/blender/zengine_host/zhost_abi_generated.py ^
  --python engine/Source/Runtime/Host/Test/zhost_abi_generated.py ^
  --typescript integration/bindings/zhost_abi.d.ts ^
  --gdscript integration/bindings/zhost_abi.gd ^
  --mcp integration/bindings/zhost_abi.tools.json ^
  --ir integration/bindings/zhost_abi.ir.json
```

末尾加 `--check` 即为门禁模式：只重生成到内存、逐字节比较、不写文件，
有漂移就返回 1 并列出 STALE 文件。

---

## 5. 手写胶水收缩

| 文件 | A6 之前 | A6 之后 |
|---|---|---|
| `ZHostABI.cs` | 全部 enum/struct/delegate/19 个通用 P/Invoke 全手写 | `partial class` 只剩 `LibraryName`、UTF-8 辅助、`ValidateLayout()`（10 项，用生成常量）、Unity L3 Bridge 专属导出 |
| `zhost_ctypes.py` | 手写 5 个 ctypes 结构体 + 逐个 `argtypes` | `from .zhost_abi_generated import *`，只留 DLL 发现与 `HostSession`；`bind()` / `validate_layout()` 来自生成模块 |
| `zhost_ctypes_probe.py` | 同样的结构体 + 11 行 `argtypes` | 同样 import 生成模块，`Probe.__init__` 只调 `zhost_validate_layout(); zhost_bind(d)` |

Unity 专属 `ZUnityBridge_*` 不进通用 ABI（规格 §11 / `UNITY_HOST_A3.md §5`），
因此仍手写；重复过的**通用** ABI 声明已全部消灭。

`bind()` 生成成一张 `_SIGNATURES` 表并用 `getattr(dll, name, None)` 跳过缺失
导出，所以同一个生成模块既能绑 `ZEngineHost.dll`（19 个通用 + Unity 专属），
也能绑只含通用符号的 `ZHostAbiProbe.dll`。

---

## 6. 一致性门禁（可测定义）

`Host/Test/CMakeLists.txt` 在 `ZENGINE_BUILD_HOST_ABI_SMOKE_TEST=ON` 时注册：

| CTest | 作用 |
|---|---|
| `ZHostAbiBindingsCheck` | 从 `ZHostABI.h` 重新生成 7 个文件并与仓库逐字节比对 |
| `ZHostAbiBindingsUnitTests` | `engine/tools/ZHeaderTool/tests/test_abi_bindings.py`，19 项 |

单测重点：IR 的 19 exports / 10 structs / 9 enums / `0x100`、10 个 x64
sizeof、数组长度来自枚举常量、嵌套结构体按值、**五种语言每个函数的参数
个数与 IR 完全一致**、MCP tool 的 `required`/`properties` 与参数集合一致、
生成确定性、每个输出带 banner。

门禁模式用 `-p test_abi_bindings.py` 只跑新增测试：ZHeaderTool 原有的
`test_zht.CodegenTests` 有 4 个与本改动无关的既有失败（C++ codegen
断言；`zht/codegen.py` / `zht/parser.py` 有用户在途修改，A6 未触碰这两个
文件），不应污染 ABI 绑定检查；它们仍需在后续单独修，本文不宣称通过。

**负向实证**：往 `ZHostABI.generated.cs` 副本追加一行后跑 `--check`，
返回 `exit=1` 并打印 `STALE <path>`；删除副本后仓库文件未被触碰。

---

## 7. 验证结果（本机实测，2026-11-05）

| 项 | 结果 |
|---|---|
| `ctest -R ZHostAbi` | **4/4 passed**（smoke 63 + Python 20 + BindingsCheck + BindingsUnitTests 19） |
| `ZHeaderTool.py bindings --check` | 7 files up to date |
| A6 单测 | **19 tests / 0 failures** |
| C# probe | **30 checks / 0 failures**（生成 partial class 真实编译 + P/Invoke） |
| A4 离线 | **80 tests / 0 failures**（`.ply` Translator 补完后重跑） |
| Unity host ctest | **3/3 passed** |
| `read_lints` | 0 diagnostics |

过程中修掉的真 bug：C# emitter 曾把嵌套结构体字段（`ZHostDesc.caps` /
`device`）映射成 `IntPtr`，会把 176 字节缩水成 104；已改为按值嵌套，并加了
`test_csharp_nested_structs_are_not_pointers` 回归。

---

## 8. 剩余工作

1. **`ZEffect_GetParamSchema` + 效果包 `schema.json`**：A6 验收后半句，
   依赖效果包格式落地；生成器的 IR / MCP schema 已为它准备好同源入口。
2. **GDScript / TypeScript 目前只是声明**：Godot GDExtension、TS 编辑器桥
   都还没接，不能调用 C ABI。
3. **UE / Godot 宿主**：分发形态只在规格 §9 表里，尚未实现。
4. **真实 Blender 内导入**：`D:/blender` 是源码树、没有 `blender.exe`，
   A4 的手动验证仍需编译或安装 Blender；本机 `bpy` 仍不存在。
5. **ZHeaderTool 既有 4 个 codegen 单测失败**：与 A6 无关，待单独修。
6. **`.ply` Translator**：用户安排的下一步（A4 遗留），本轮未做。
