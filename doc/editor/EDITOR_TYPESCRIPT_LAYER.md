# TypeScript 编辑器层(P0)

目标:ZEngine 的 TypeScript 占 Unity 中 C# 的生态位,编辑器采用 "C++ 内核 + TS 外壳"
(UnityEditor.dll 模型)。渲染、AssetRegistry、Undo 核心、Scene View 底层仍是 C++。

## 参考

- Unity: `UnityEngine.dll` / `UnityEditor.dll` 程序集隔离;`[MenuItem]`、`EditorWindow`、`CustomEditor`。
- UE: UHT 反射驱动绑定;`3rdparty/puerts/unreal/Puerts/PuertsEditor`(TS 驱动 UE 编辑器)。

## P0 架构

```
ZRuntime headers --ZHeaderTool(domain=runtime)--> ZClassScriptBinding{domain=Runtime}
ZEditor  headers --ZHeaderTool(domain=editor )--> ZClassScriptBinding{domain=Editor }
                              \                     /
                         ScriptBindingRegistry (同一份 pesapi registry)
                          /                           \
 ScriptingManager: game VM                EditorScriptingManager: editor VM
 InstallGlobals(Runtime)                  InstallGlobals(Runtime+Editor)
 zengine.d.ts                             zengine.d.ts + zengine-editor.d.ts
```

- `ZScriptDomain`(`Scripting/Binding/ScriptBinding.h`):类与枚举各带一个 domain,默认 Runtime。
  生成代码仅在 editor 模块时才多写 `, nullptr, ZScriptDomain::Editor`,ZRuntime 的生成物字节不变。
- `ScriptBindingRegistry::BuildEditorTypeScriptDeclarationFile()` 只输出 Editor 域声明;
  Runtime 域的占位父类和 synthetic 类(Behaviour)只在 `zengine.d.ts` 中。
- `ScriptingManager::CreateIsolatedEnv(editorDomain)` 复用构建所选后端(QuickJS/V8)创建第二个 VM。
- `EditorScriptingManager`(PostInit)加载 `<bin>/EditorScripts/Bootstrap.js`,调用 `OnEditorLoad()`;
  目录缺失或加载失败只告警,不阻止编辑器启动。

## 目录与构建

```
engine/EditorScripts/
├── package.json, tsconfig.json, .gitignore
├── src/Bootstrap.ts        # 入口
└── typings/                # 编辑器启动时生成,gitignored
```

`ZEditorScripts`(CMake 自定义目标,`cmake/BuildEditorScripts.cmake`)用 tsc 编译到
`<bin>/<config>/EditorScripts/`。tsc 缺失或类型错误只告警。全新检出的第一次构建没有
typings,会报类型错误(JS 仍会生成);编辑器运行一次后消失。

## 如何暴露一个编辑器类

```cpp
#include "Runtime/BaseClasses/Object.h"
#include "MyFacade.generated.h"   // 必须最后一个 include

ZCLASS()
class MyFacade : public Object
{
    ZGENERATED_BODY(MyFacade)
public:
    ZFUNCTION() static int Foo();
};
```

TS 里直接 `MyFacade.Foo()`;类型来自 `typings/zengine-editor.d.ts`。

## 已知限制 / 后续

- 构建与运行未在本机验证(工作区无 CMake 构建目录);ZHeaderTool 单测与 Bootstrap.ts 的 tsc 编译已验证。
- Editor 域类继承 Runtime 域类时,Editor d.ts 不生成占位父类,依赖 `zengine.d.ts` 已声明该父类。
- V8 后端下同进程第二个 isolate 未验证(QuickJS 为默认后端)。
- 引擎自带编辑器脚本不热重载;用户 `Scripts/Editor/**` 在 P5 开放。
- 下一步 P1:`EditorSelection` / `EditorUndo` / `AssetDatabase` 门面与 `@MenuItem`。
