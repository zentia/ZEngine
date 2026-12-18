# 脚本可运行时注册 EditorWindow（#1 Editor 扩展面 · 第一切片）

日期：2026-11-05 ｜ 范围：`E:/Engine/ZEngine` ｜ 状态：**本地已落地并 headless 验收，未提交**

> 本文只记录 #1 的第一切片。Unity 对应物是 `EditorWindow` 子类 + `[MenuItem]` +
> `GetWindow<T>()`；ZEngine 这一轮做到的是**编辑器脚本在运行时创建/销毁自己的
> dockable 窗口，并往里推文本和按钮**。
> `SerializedObject` / `SerializedProperty` / `PropertyDrawer` / `CustomEditor`
> **不在本轮范围**，仍是空桩或明确不做。

---

## 1. 为什么先做这一片

之前的窗口表是编译期常量：`EditorWindowRegistry::GetBuiltinDescriptors()` 一份
C++ 数组，`EditorUI::RegisterAllEditorWindow()` 一次性注册。编辑器脚本能碰到的只有
**一个**内置的 `Script Panel`（P5 的 `EditorScriptPanel.SetLines / AddButton`），
既不能开新窗口，也不能让两个工具各自持有内容。

`AGENTS.md:3088-3094` 把 editor TS 层的 P1–P4 标成 todo，但实际 P1 的 5 个门面
（`EditorSelection` / `EditorMenu` / `EditorInspector` / `EditorHistory` /
`EditorAssetDatabase`）早已实现并发布，是状态表滞后。真正没做的是脚本侧窗口注册、
P3 自定义 Inspector、P4 迁移。

这一片先做窗口，理由有三：

1. 有现成 C++ 承载体（`EditorWindow` 基类、`EditorUI` 窗口容器、
   `ZSlateScriptPanelWindow` 的绘制/输入链），不需要先造一套 UI 框架；
2. 上一轮（第十六节）刚建立「共享 widget 树 + `FSlateRecordingRenderer` 真实
   paint + `SlateInputRouter` 鼠标注入」的 headless 基线，可以直接复用，
   不会重演「代码写了只过 `-fsyntax-only`」；
3. 它能把「脚本 → 反射门面 → C++ 注册表 → 真实 dock 窗口 → 真实 widget」这条
   链一次接完，是后续 `SerializedObject` / 自定义 Inspector 的必要底座。

---

## 2. 链路与文件

```
Bootstrap.ts (editor VM)
    EditorScriptPanel.RegisterWindow / SetWindowLines / AddWindowButton / ...
        ↓ ZFUNCTION() 反射绑定（ZHeaderTool 生成 EditorScriptPanel.gen.cpp）
EditorScriptPanel.cpp           ← 只做类型适配（eastl::string ↔ std::string）
        ↓
EditorScriptWindowRegistry.cpp  ← 纯数据层：不依赖 EditorUI / ScriptEnv / ZSlate
        ↓ HostAction::{Mount,Unmount} 回调
EditorUI.cpp::InstallScriptWindowHost()
        ↓ EditorWindowDescriptor（dock_title 指向 registry 里的稳定字符串）
ZSlateScriptPanelWindow.cpp     ← 第二个构造函数带 content_key
        ↓ Snapshot + revision-driven RebuildContent()
ScriptWindowContent.h           ← 产品与 headless 测试编同一棵 widget 树
        ↓ SWidget::Paint() / SlateInputRouter::ProcessMouse()
FSlateRecordingRenderer (test) / ZSlateEditorOverlay (product)
```

| 文件 | 作用 |
|---|---|
| `engine/Source/Editor/Scripting/EditorScriptWindowRegistry.h/.cpp` | 运行时窗口表：`Register` / `Unregister` / `SetLines` / `AddButton` / `ClearButtons` / `ClearContent` / `GetRevision` / `MountPending` / `SetHost` / `ClearHost` |
| `engine/Source/Editor/Scripting/EditorScriptPanel.h/.cpp` | 在**已有** `EditorScriptPanel` ZCLASS 上扩 12 个 `ZFUNCTION()`；不新增 ZCLASS，避免 ZHeaderTool manifest 变动 |
| `engine/Source/Editor/EditorUI/EditorUI.h/.cpp` | `InstallScriptWindowHost()` 把 registry 行 mount 成真实 dock 窗口；新增 `UnregisterEditorWindow(title)` 单窗口销毁；`UnregisterAllEditorWindow()` 先 `ClearHost()` |
| `engine/Source/Editor/Scripting/EditorScriptingManager.cpp` | `Shutdown()` 里 `EditorScriptWindowRegistry::Clear()`，VM 销毁时清窗口与 handler |
| `engine/Source/Editor/EditorWindow/ZSlateScriptPanelWindow/` | `ScriptWindowContent.h` 共享树；`.h/.cpp` 增加 `m_ContentKey` 分支，空 key 走原 P5 `EditorScriptPanelModel`，非空 key 走 runtime registry |
| `engine/EditorScripts/src/Bootstrap.ts` | `registerP6Windows()` 自检：注册 → 重复注册 → 推文本 → 加按钮 → 读回 → `InvokeWindowButton` |
| `engine/EditorScripts/typings/zengine-editor.d.ts` | 手写 12 条声明供 `tsc`；**运行时**由 `ScriptBindingRegistry::BuildEditorTypeScriptDeclarationFile()` 从同一张绑定表重写 |
| `engine/Source/Editor/Scripting/Test/` | `EditorScriptWindowTests.cpp` + CMake（`ZENGINE_BUILD_EDITOR_SCRIPT_WINDOW_TESTS`，默认 OFF，本机 configure 已 ON） |
| `scripts/verify_editor_script_window_e2e.py` | 接线 / 反射 / 正向 / 5 处负向对照 / 还原复验 |

### 12 个门面方法

`RegisterWindow` / `UnregisterWindow` / `HasWindow` / `GetWindowCount` /
`GetWindowTitleAt` / `SetWindowLines` / `AddWindowButton` /
`ClearWindowButtons` / `ClearWindow` / `GetWindowLines` /
`GetWindowButtonCount` / `InvokeWindowButton`。

`ZHeaderTool` 生成的 `tsSignature` 与 `zengine-editor.d.ts` 里的声明逐条一致，
包括 `SetWindowLines(title: string, lines: string[]): boolean` 和
`GetWindowLines(title: string): string[]`（`std::vector<eastl::string>` 映射）。

---

## 3. 几个必须这么写的设计点

- **`std::map` 而不是 `unordered_map` / `vector`**：`EditorWindowDescriptor::dock_title`
  是 `const char*`，直接指向 `Entry::title.c_str()`，窗口存活期间不能失效。
  `std::map` 节点地址在插入其它元素后保持稳定。
- **Unmount 先于 erase**：`Unregister()` / `Clear()` 在销毁节点**之前**发
  `HostAction::Unmount`，dock title 不会悬挂。`Unregister()` 还特意把 title
  拷贝一份再交给 host。
- **内置标题保留**：`InstallScriptWindowHost()` 从
  `EditorWindowRegistry::GetBuiltinDescriptors()` 收集所有 `dock_title` 交给
  `SetReservedTitles()`，脚本不能注册 `Inspector` / `Scene` / `Script Panel`
  去遮蔽内置面板。
- **注册幂等**：editor VM 重载后 `OnEditorLoad()` 会重跑；重复 `Register(title)`
  只刷新 `default_open`，不新增窗口、不再 Mount、不清空已推内容。
- **`MountPending()`**：脚本可能比 `EditorUI` 先注册（host 尚未安装）。
  `InstallScriptWindowHost()` 装好 host 后补挂所有 `hosted == false` 的行，
  且自身幂等。
- **Host 是回调而不是直接依赖 `EditorUI`**：registry 编译单元因此能单独被
  headless 测试链接（只链 ZSlate），不拖进整个 editor。`UnregisterAllEditorWindow()`
  先 `ClearHost()`，避免回调捕获的 `this` 变成悬垂指针。
- **按 label 在点击时重新解析回调**：脚本可能在布局之后、点击之前重推按钮，
  替换掉 handler。`ScriptWindowContent.h` 的 `OnClicked` 只带 label，
  产品侧 `FindCallback(window_key, label)` 现查现用（沿用 P5 的做法）。
- **共享 widget 树**：产品窗口和 `EditorScriptWindowTests` 都调用
  `ZSlateScriptWindowContent::Build()`；测试里不存在第二份按钮构造代码，
  否则 headless 验收的就是仿制品。
- **不新增 ZCLASS**：`ZHeaderTool` 的 manifest 会随新增 ZCLASS 变化，
  这一轮选择扩展已有 `EditorScriptPanel`，把反射生成面的变动压到 12 行
  `{.name, .tsSignature, ...}`。

---

## 4. 实测数据

| 项 | 结果 |
|---|---|
| `ZEditor` 产品目标编译 | **通过**（`bin/Debug/ZEditor.exe`；并发会话在途的 `ZHostPlugin.cpp` 报错已由该会话修复，本轮未碰） |
| `EditorScriptWindowTests` 正向 | **63 checks / 0 failures**，exit 0 |
| `ctest -C Debug -R "EditorScriptWindowTests\|ZSlateInspectorSectionTests\|PrefabEndToEndSmokeTest"` | **3/3 Passed**：#114 `ZSlateInspectorSectionTests` 0.34s、#115 `PrefabEndToEndSmokeTest` 0.44s、#116 `EditorScriptWindowTests` 0.04s |
| `tsc -p engine/EditorScripts/tsconfig.json --noEmit` | **通过**（exit 0） |
| 静态接线门 | `EditorUI` host / VM shutdown / ZCLASS facade / 共享树 / CMake 全部命中；产品窗口不存在第二份 `SButton` 树 |
| 反射一致性门 | 12 个 `ZFUNCTION()` 的 `tsSignature` 与 `zengine-editor.d.ts` 逐条一致；`Bootstrap.ts` 里每个 `EditorScriptPanel.*()` 调用都有绑定 |
| 变异 1：`InstallScriptWindowHost(*this);` 注释掉 | 静态门报错（1 条） |
| 变异 2：`EditorScriptWindowRegistry::Clear();` 注释掉 | 静态门报错（1 条） |
| 变异 3：reserved title 判断改 `if (false)` | **转红 7 条**，含 `register/reserved_builtin_rejected`、`register/reregister_no_duplicate` |
| 变异 4：注册幂等判断改 `if (false)` | **转红 6 条**，含 `register/reregister_no_duplicate`、`register/second_window` |
| 变异 5：`ScriptWindowContent.h` 的 `if (on_click)` 改 `if (false)` | **转红 4 条**，含 `click/ping_fires_correct_action`、`click/pong_fires_correct_action`、`click/line_click_fires_nothing` |
| 还原后重建复验 | 所有源码回到原文，**63/63 PASS**，静态门干净 |

覆盖场景：注册 / 保留标题 / 空标题 / 幂等重复注册 / 顺序与 window id / 注销 /
窗口间内容隔离 / 同 label 替换而非堆叠 / revision 递增 / 迟装 host 的
`MountPending` / `Clear` 广播 Unmount / 真实 paint 的文本与背景 quad / 文本 rect
非退化 / 按钮标签中心落在真实 quad 内 / 两次真实鼠标注入触发正确 label /
点文本行与点画面外不触发 / 清空内容后 placeholder 出现、旧按钮坐标失效 /
空窗口 placeholder 可点击但不触发回调 / clip 栈平衡。

### 负向对照抓到的一个真缺陷

第一版静态接线门用 `needle in text` 做子串检查。把
`InstallScriptWindowHost(*this);` **注释掉**之后，文件里仍保留完全相同的子串，
门依旧全绿——典型的假绿。现在改成
`has_live_fragment()`：要求片段出现在**非注释代码行**（跳过 `//`、`/*`、`*` 开头
的行）；跨行片段才退回原始文本比较。这个缺陷是负向对照本身发现的，不是人工看出来的。

---

## 5. 仍未做 / 不夸大的边界

1. **没有在真实 editor VM 里跑过 `Bootstrap.ts`**：`EditorScriptWindowTests`
   只链接 `ZSlate` + 真实 `EditorScriptWindowRegistry.cpp`，不链接 `ScriptEnv`。
   `InvokeWindowButton()` 的 C++ 委托与反射绑定已验证存在且签名一致，
   **JS → `std::vector<eastl::string>` 参数的运行时转换只编译通过，未实跑**。
2. **没有 GPU 屏幕像素**：本轮与第十六节一样，验的是 CPU 侧真实绘制与命中链路，
   不是颜色 / 字体 / 抗锯齿 / DPI 观感；DXGI flip-model 下 `PrintWindow` 截图为空白。
3. **`SerializedObject::Init()` 仍是空函数体**、`SerializedProperty.h` 仅 1 行、
   `PropertyDrawer` 只剩 2 个字符串 helper、`CustomEditor` 明确不做（只按组件类型挂按钮）。
   这些是 #1 的 P3 层，本轮**没有动**。
4. **没有 `@MenuItem` 装饰器**、没有 `GetWindow<T>()` 式泛型窗口、没有窗口布局持久化。
5. **CI 线按用户要求继续搁置**：本轮没有新增 workflow，也没有 dispatch。
6. 本轮改动落在 `E:/Engine/ZEngine`，**未提交**；仓库里有并发会话在途改动
   （`Runtime/Host/`、`doc/plugin/`、`doc/editor/` 等），一律未碰。
