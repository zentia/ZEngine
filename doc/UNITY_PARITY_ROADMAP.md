# ZEngine C++ 架构 Unity 化路线图

目标：把 ZEngine 的 C++ 架构按 Unity 范式深化对齐，参考本机上的 Unity 引擎源码。

参考源码（**本仓库不内置，路径仅本机有效**）：

```
/sdcard/Download/DSH-Go/osg-game/unity-engine-source/   # 2022.3.5f1 定制版
```

对照基准目录：`Runtime/BaseClasses/`、`Runtime/Serialize/`、`Editor/Src/`、
`Modules/`。关键文件：`GameObject.h/.cpp`、`BaseObject.h`、`Component.h`、
`MessageIdentifier.h`、`MessageHandler.h`、`AwakeFromLoadQueue.h`、
`PersistentManager.h`、`SerializedFile.cpp`、`TypeTree.h`、`AssetDatabase`。

> 说明：本文里的 Unity 路径都是相对该源码树的；ZEngine 路径相对仓库根。
> 本文是对照与设计记录，**不是**「已经全部改完」的声明。每阶段都必须保证
> 已打通的 aarch64 Android 构建链（`build/android-arm64`）可编译。

---

## 1. 已经对齐的部分（不要重复造）

| Unity 概念 | ZEngine 现状 | 位置 |
|---|---|---|
| GameObject = bag of components | `GameObject` 持 `std::vector<ComponentPair>`，Transform 固定为 `m_Components[0]` | `engine/Source/Runtime/BaseClasses/GameObject.h` |
| `GetComponent` / `AddComponent` / `GetComponentInChildren` / `InParent` | 同名 ZFUNCTION，按类型名解析 | `GameObject.h:237-289`、`GameObject.cpp:1056` |
| `SendMessage` / `BroadcastMessage` / `SendMessageUpwards` | 按方法名字符串派发 | `GameObject.h:309-339` |
| `Update` / `FixedUpdate` / `LateUpdate` | `Tick` / `FixedTick` / `LateTick`，三趟判据齐全 | `Function/Render/../Component.h`、`GameObject.h:75-108` |
| 应用层消息 `OnApplicationFocus/Pause/Quit`、Transform 父子变化 | `AppEventKind` 一趟广播 | `Function/Framework/Component/Component.h:20-45` |
| 鼠标消息 `OnMouseEnter/Over/Exit/Down/Drag/Up/UpAsButton` | `MouseEventKind` 一趟广播 | `Component.h:47-70` |
| `PPtr<T>` = `(m_FileID, m_PathID)` + externals 表 | 已实现，v1 header、per-thread resolver | `BaseClasses/PPtr.h`、`Core/Serialize/SerializedFilePPtrResolver.cpp` |
| `InstanceID` / `PersistentManager` 的解析语义 | `ObjectManager` + `IPPtrResolver` + `SerializedFilePPtrResolver` | `BaseClasses/`、`Core/Serialize/` |
| `TypeTree` / `SerializedFile` / `SafeBinaryRead` schema evolution | 已镜像 Unity 的 layout 与 `m_Externals` | `Core/Serialize/` |
| 场景 / Prefab / Material 用文本 YAML，二进制资产用 `.zasset` | `YamlObjectGraph` + `SerializedFile` | `Core/YamlSerialize/`、`Core/Serialize/` |
| Tag / Layer | `TagLayerManager` | `Function/Framework/TagLayer/` |
| Coroutine | `CoroutineScheduler` | `Function/Framework/Coroutine/` |

结论：**基础层本来就是照 Unity 写的**，改造是「补齐缺失机制 + 统一语义」，
不是推倒重来。改动一律优先做增量、保持现有 ZFUNCTION / 序列化格式兼容。

## 2. 有意偏离 Unity 的既有决策（需明确是否要改）

这些是 `AGENTS.md` 里写明的**故意**偏离，改它们会牵动资产与脚本生态，
必须先和用户确认，不能顺手「对齐」：

| 项 | Unity | ZEngine 现状 | 出处 |
|---|---|---|---|
| `.meta` 文件 | 每个资产一个 `.meta` 存 GUID | 完全不用 `.meta`：二进制资产 GUID 内嵌 `.zasset` 头；文本资产用中央 `AssetRegistry/script_registry.json` | `AGENTS.md §2.1` |
| 目录布局 | `Assets/` 下混放 | `Assets/`、`Scripts/`、`Shaders/`、`Data/` 平级（UE 风格） | `AGENTS.md §2.2` |
| 字符串类型 | — | 参与序列化的字段必须是 `eastl::string`（不是 `std::string`） | `AGENTS.md §2.3` |
| 脚本后端 | C# / MonoBehaviour | TypeScript → QuickJS / V8（Puerts） | `AGENTS.md §2.7` |

## 3. 缺失的 Unity 机制（按依赖顺序）

1. **类型化消息 `MessageIdentifier` / `MessageHandler`**
   Unity：`Runtime/BaseClasses/MessageIdentifier.h`、`MessageHandler.h`。
   全局常量 + 参数类型 + `kSendToScripts` / `kDontSendToDisabled` /
   `kEnableMessageOptimization` 位掩码，GameObject 持 32 位 mask 用于跳过无人监听的广播。
   ZEngine 只有字符串 `SendMessage`，引擎内部高频通知没有类型化通道，也没有优化掩码。
   **脚本层仍保留字符串 SendMessage（Unity 也是两套并存）。**

2. **加载期生命周期队列 `AwakeFromLoadQueue`**
   Unity：`Runtime/Serialize/AwakeFromLoadQueue.h`，按队列排序
   （Rigidbody 先于 Collider、Animator 最后、MonoBehaviour 最后）。
   ZEngine 只有 `Component::PostLoadResource()` 在 `AddComponent` 里逐个调用，
   没有跨组件的确定性顺序，也没有 `Awake`/`OnEnable`/`Start` 三阶段。
   这是「Unity 风格」最标志性的缺口，也是 `TypeScriptComponent::BindAndAwake`
   目前自己兜底的原因。

3. **对象身份 `PersistentManager` / `ILSOIResolver`**
   Unity：`Runtime/Serialize/PersistentManager.h`、`BaseClasses/ILSOIResolver.h`。
   ZEngine 的 resolver 是 per-thread RAII 栈（比 Unity 的共享指针更适合同步扫描），
   语义已大部分覆盖；缺的是 PersistentManager 那种「路径 → InstanceID」的全局登记与
   lazy 加载。属于增强，不是必需。

4. **编辑器范式 `AssetDatabase` / `AssetImporter` / `SerializedObject` / Undo**
   Unity：`Editor/Src/AssetDatabase`、`Editor/Src/AssetImporter`、`SerializedObject`。
   ZEngine 有 `EditorAssetManager` + DataTable/Texture/Xlsx/Spine Importer，
   但缺 `SerializedObject` 式的属性编辑与 Undo 事务、Prefab 变体工作流。

5. **组件生命周期 `OnDisable` / `OnDestroy` / `OnEnable` 的完整语义**
   Unity 的 `IsActiveInHierarchy` 变化会触发 `OnEnable`/`OnDisable`；
   ZEngine 有 `OnOwnerActiveChanged(bool)`，但语义窄，且与加载队列没有统一调度。

## 4. 分阶段路线图

| Phase | 任务 | Unity 参考 | ZEngine 落点 | 验证 |
|---|---|---|---|---|
| 0 | 类型化消息基石：`MessageIdentifier` 类 + 全局注册表 + 优化掩码；`ZENGINE_DECLARE/DEFINE_MESSAGE_IDENTIFIER` 宏 | `MessageIdentifier.h` | `Function/Framework/Message/`（新增） | `build/android-arm64` 编译 ZRuntime / ZGameAndroid |
| 1 | GameObject 挂 `OptimizedMessageMask`，`Broadcast*Event` 走消息通道；补 `kDidAddComponent` / `kDidRemoveComponent` | `GameObject.h:29-33` | `BaseClasses/GameObject.*` | 同上 + 现有 `UnityParitySmokeTest` |
| 2 | `AwakeFromLoadQueue` 分队列 + `Awake` / `OnEnable` / `Start` 三阶段调度 | `AwakeFromLoadQueue.h/.cpp` | `Function/Framework/Component/`、`Level::load` | 场景加载顺序单元测试 + Android boot |
| 3 | `OnEnable` / `OnDisable` / `OnDestroy` 与 `IsActiveInHierarchy` 联动 | `BaseObject.h`、`GameObject.cpp` | `Component.*`、`GameObject.*` | 同上 |
| 4 | `PersistentManager` 式路径→InstanceID 全局登记（保留 per-thread resolver） | `PersistentManager.h`、`ILSOIResolver.h` | `BaseClasses/ObjectManager.*`、`Core/Serialize/` | PPtr smoke test + 场景序列化 |
| 5 | 编辑器：`SerializedObject` / Undo / Prefab 变体 | `Editor/Src/` | `engine/Source/Editor/` | 桌面编辑器构建（需 X11/GPU，本机不可跑，交 CI） |
| 6 | 是否回退 §2 的「有意偏离」（`.meta`、目录布局、脚本后端） | — | 全仓 | **需用户逐项决策，不在本路线图自动执行** |

约束：
- 每阶段结束都要跑一次 `cmake --build build/android-arm64 --target ZGameAndroid -j4`，
  保证今天修好的移动端构建链不被架构改动破坏。
- 序列化格式（`.zasset` / YAML）保持向后兼容：新字段用 `SafeBinaryRead` 的
  schema-evolution 路径，老资产仍能读。
- `AGENTS.md` 里的硬约定变了，要在同一轮更新 `AGENTS.md`。

## 5. Phase 0 落地记录

- 新增 `engine/Source/Runtime/Function/Framework/Message/MessageIdentifier.h/.cpp`：
  参照 Unity 的 `MessageIdentifier` 全局常量 + 注册表 + 优化掩码，
  用 ZEngine 的 `Type` / `eastl::string` 实现；`ZENGINE_DECLARE_MESSAGE_IDENTIFIER` /
  `ZENGINE_DEFINE_MESSAGE_IDENTIFIER` 宏与 Unity 的拼写一致。
- 脚本层字符串 `SendMessage` **保留**（Unity 同样两套并存），类型化通道先服务引擎内部。
- 接线（GameObject mask、消息广播）留给 Phase 1，本阶段只放基石，避免一次性改太多。

## 6. Phase 1 落地记录（2026-12-04）

参照 Unity `GameObject.cpp:62-63`（`kDidAddComponent` / `kDidRemoveComponent`）、
`GameObject.cpp:364`（RemoveComponent 里 `SendMessage`）、
`GameObject.h:224-225 / 329`（`SupportsMessage` / `m_SupportedMessages`）、
`GameObject.h:422-423`（`Component::CalculateSupportedMessages` /
`SupportedMessagesDidChange`）：

- 新增 `Function/Framework/Message/GameObjectMessages.h/.cpp`：两个全局消息常量，
  名字与 Unity 一致（`OnDidAddComponent` / `OnDidRemoveComponent`），
  选项 `kDontSendToScripts`。Unity 的第三个参数 `TypeOf<Component>()` 在 ZEngine
  里是运行时注册类型，静态初始化期拿不到，故留空、payload 仍传 `Component*`。
- `Component`：新增 `CalculateSupportedMessages()`（返回优化掩码）与
  `OnEngineMessage(id, payload)` 两个虚钩子，默认空实现，现有组件零改动。
- `GameObject`：新增 `m_SupportedMessages`（**不序列化**，由实时组件集合推导）、
  `SupportsMessage()`、`RecalculateSupportedMessages()`、`SendEngineMessage()`；
  派发时尊重 `kDontSendToDisabled`（用 `Component::isEnabled()`）与优化掩码。
  非优化消息 mask 为 0，按 Unity 语义一律派发（否则组件增删消息永远发不出去）。
- 接线只在**运行时增删**路径：`AddComponentByTypeName` 与 `EditorRemoveComponent`。
  `addComponent()`（场景 / Prefab 加载路径）保持不变，避免改变加载期行为 ——
  加载期生命周期交给 Phase 2 的 `AwakeFromLoadQueue` 统一处理。
- 脚本层字符串 `SendMessage` / `BroadcastMessage` / `SendMessageUpwards` 不动
  （Unity 同样是两套并存）。

验证：
- `cmake --build build/android-arm64 --target ZGameAndroid` → **477/477，零错误**；
  `GameObjectMessages.cpp.o` / `MessageIdentifier.cpp.o` 均已编入 ZRuntime，
  `libZGameAndroid.so` 链接成功，aarch64 Android 构建链未被破坏。
- 独立功能探针（只链这两个新 .cpp，其余用分配器 stub）：
  `registered=2`、`add id=0 remove id=1`、优化消息拿到 `mask=0x1`、
  `FindByName` / `FindById` 一致，`ALL OK`。

## 7. Phase 2 落地记录（2026-12-04）

参照 Unity `Runtime/Serialize/AwakeFromLoadQueue.h`（队列枚举与注释）、
`AwakeFromLoadQueue.cpp:105-145`（`DetermineQueueIndex` 按类型分队列）、
`AwakeFromLoadQueue.cpp:351-380`（`AwakeFromLoadAllQueues` 按队列走）、
`Runtime/BaseClasses/BaseObject.h:67-90`（`AwakeFromLoadMode`）、
`TypeScriptComponent.cpp:589`（ZEngine 里已有的 `Awake -> OnEnable -> Start` 顺序）。

**关键设计决策：不动 `PostLoadResource` 的即时时序。** 它必须在组件挂上
GameObject 时立即执行（`GameObject.cpp:1113` 的注释与
`AnimationComponent` / `MeshFilter` / `BaseRenderer` 等 override 都依赖它绑定
`m_ParentObject`、解析资源路径），把它挪进延迟队列会破坏加载。所以
`AwakeFromLoadQueue` 是**新增的独立一趟**，与 `PostLoadResource` 并行存在。

- 新增 `Function/Framework/Lifecycle/AwakeFromLoadQueue.h/.cpp`：
  - `AwakeFromLoadMode`（`kDefault` / `kInstantiate`）、`LifecyclePhase`
    （`kAwake` / `kOnEnable` / `kStart`）、9 个 `AwakeQueueIndex`
    （Managers → Transform → Rigidbody → Collider → MeshFilter → Particle →
    Animator → Component → Scripted），顺序照 Unity 的队列注释。
  - `DispatchAll()` 是 **phase-major、queue-minor** 三轮：保证没有组件的
    `OnEnable` 跑在别的组件 `Awake` 之前（Unity 里常见的「编辑器正常、加载就炸」）。
  - 刻意做成 `void*` + 函数指针、不依赖 `Object`/`Component`/`Type`，因此可独立编译测试。
  - 越界 queue 降级到 `kComponentQueue`，不会越界。
- `Component`：新增 `GetAwakeQueue()`（组件覆写声明队列，代替 Unity 的
  `ExecutionOrderManager` 全局静态注册，语义等价但不需要静态初始化期注册类型）、
  `AwakeFromLoad(mode)` / `Awake()` / `OnEnable()` / `Start()` 四个虚钩子，
  以及静态 thunk `InvokeLifecycleThunk`。**全部默认空实现，现有组件零影响。**
- 接线点 `Level::LoadObjectGraph`：在 `m_IsLoaded = true` 之前、整个 live
  对象图建立之后，收集所有 live GameObject 的组件入队并 `DispatchAll(kDefault)`。

**与 Unity 仍有的差异（留给后续 Phase）**：
- Unity 的队列装所有 `Object`（含资产、GameObject）；ZEngine 本阶段只装 `Component`，
  资产侧留给 Phase 4 的 PersistentManager。
- Unity 的 `Start` 延迟到首帧 `Update` 前；这里在加载队列第三趟调用。
  Phase 3 接到 `GameObject::Tick` 后修正。
- `TypeScriptComponent::BindAndAwake` 仍走自己那套脚本侧生命周期，未纳入队列；
  统一它属于 Phase 3（需要动脚本绑定时序，风险较高）。

验证：
- 独立探针（只链 `AwakeFromLoadQueue.cpp`）：12 次调用，
  `transform:0 → component:0 → rogue:0 → script:0 → …:1 → …:2`，
  phase-major + queue-minor 顺序、越界降级、`Clear()` 全部 `ALL OK`。
- `cmake --build build/android-arm64 --target ZGameAndroid` → **478/478，零错误**。
  首次跑到 `[477/478]` 后后台任务被中断，次轮增量补齐
  `[1/1] Linking CXX shared library bin/libZGameAndroid.so`；
  `AwakeFromLoadQueue.cpp.o` / `GameObjectMessages.cpp.o` /
  `MessageIdentifier.cpp.o` 均编入 ZRuntime，32 MB `.so` 生成，
  aarch64 Android 构建链未被破坏。

## 8. Phase 3 设计约束（历史记录，落地见 §9）

目标：`OnEnable` / `OnDisable` / `OnDestroy` 与 `IsActiveInHierarchy` 联动。

参照 Unity 源码：
- `Runtime/BaseClasses/GameObject.cpp:118`：销毁组件前 `com.WillDestroyComponent()`。
- `Runtime/BaseClasses/GameObject.h:428`：`virtual void WillDestroyComponent() {}`。
- `Runtime/BaseClasses/GameObject.cpp:514` 的注释明确警告：
  「After AwakeFromLoad, 'this' could have been destroyed (if user is Destroying
  in OnEnable or Awake)」—— 生命周期回调里销毁对象是支持的语义，队列遍历
  必须容忍这一点（当前 `AwakeFromLoadQueue` 用 `std::vector<Item>` 拷贝 item，
  但 `user` 指针可能悬空，Phase 3 要补一层有效性检查）。

ZEngine 接线点（已确认）：
- `GameObject::SetActive()` → `NotifyActiveChanged()`（`GameObject.cpp:441-462`、
  `495-505`），后者已遍历组件调 `OnOwnerActiveChanged(active_in_hierarchy)`，
  并递归推给整棵子树。这是挂 `OnEnable`/`OnDisable` 的唯一正确位置
  （`GameObject::Tick` 在未激活时直接 return，组件没有机会自己收尾）。
- 组件销毁路径：`Level::Unload` / `ObjectManager::Destroy`，对应 Unity 的
  `WillDestroyComponent`。

**必须先解决的约束（否则会引入 bug）**：
1. **双重 `OnEnable`**：Phase 2 的队列在加载时已调过一次 `OnEnable()`；加载路径里
   `CreateObject` / `RebuildAllTransformHierarchies` 可能再触发
   `NotifyActiveChanged()`。Phase 3 要么引入「生命周期阶段」状态位做去重，
   要么把队列的 `OnEnable` 一趟移除、统一交给激活状态机 —— 二选一，不能两头都调。
2. **`SetEnabled(bool)` 的联动**：`Component.h:311` 的 inline setter 目前只改
   `m_Enabled`。Unity 里禁用组件会触发 `OnDisable`、重新启用触发 `OnEnable`；
   但 ZEngine 的 `OnOwnerActiveChanged` 已经承载了激活态语义，两者叠加会重复。
   需要一张统一的 `(activeInHierarchy, enabled)` 状态机，只在**合成状态**变化时发一次。
3. **保持 `OnOwnerActiveChanged` 不变**：`BaseRenderer` 靠它撤渲染实体、
   `CameraComponent` 等也有依赖，Phase 3 只能**并列新增** `OnEnable`/`OnDisable`，
   不能替换或改判据。
4. 所有新钩子默认空实现；接线后仍要跑
   `cmake --build build/android-arm64 --target ZGameAndroid` 与场景加载验证。

## 9. Phase 3 落地记录（2026-12-05）

参照 Unity `Runtime/BaseClasses/GameObject.cpp:110-118`（销毁前遍历组件调
`WillDestroyComponent()`）、`GameObject.h:428`（`virtual void WillDestroyComponent() {}`）。

**§8 约束 1（双重 `OnEnable`）已解决**：新增
`Lifecycle/LifecycleEnabledState.h`（header-only、引擎类型无关），记录
`(activeInHierarchy && component.enabled)` 的**合成状态**，只在状态真正变化时
发一次 `OnEnable` / `OnDisable`。加载队列（Phase 2 thunk 的 `kOnEnable` 分支）
与 `GameObject::NotifyActiveChanged()` 都走 `Component::NotifyLifecycleEnabled()`
并共享同一个状态位：加载期由队列先置 true，随后 `NotifyActiveChanged(true)`
发现状态未变化就不再重复发。

- `Component`：新增 `OnDisable()` / `OnDestroy()` 虚钩子（默认空）、
  `m_LifecycleEnabled`（**不序列化**）、`NotifyLifecycleEnabled()`、
  `IsLifecycleEnabledNotified()`；Phase 2 thunk 的 `kOnEnable` 改走统一入口。
- `GameObject::NotifyActiveChanged()`：保留 `OnOwnerActiveChanged`（§8 约束 3，
  `BaseRenderer` / `CameraComponent` 依赖它），**并列**调用
  `NotifyLifecycleEnabled(active_in_hierarchy && isEnabled())`。
- `Level::Unload()`：在 `clear()` 之前、`m_Gobjects` 仍完整时遍历组件调
  `OnDestroy()`，对应 Unity 的 `WillDestroyComponent`。

**§8 约束 2 与队列悬空指针已解决（见 §11）；仍待解决**：
- `Start` 仍在加载队列第三趟调用，Unity 是在首帧 `Update` 前；需接到
  `GameObject::Tick` 后修正。

验证：
- 独立探针（只链 header-only 状态机）：初始 false 无变化、false→true 发
  `OnEnable`、重复 true 去重、true→false 发 `OnDisable`、重复 false 去重、
  重新激活再触发、`Reset()` 后干净状态，`ALL OK`。
- `cmake --build build/android-arm64 --target ZGameAndroid` → **478/478，零错误**，
  `[478/478] Linking CXX shared library bin/libZGameAndroid.so` 完成；
  `LifecycleEnabledState.h` 随 `Component.h` 进入全部 TU，aarch64 Android
  构建链完好。日志：`/root/workspace/.build-deps/build-unity-phase3.log`。

## 10. Phase 4 落地记录（2026-12-05）

**核实结论（修正路线图 §4 的假设）**：ZEngine **已经有** PersistentManager 的等价物，
不需要重造。对照 Unity `Runtime/Serialize/PersistentManager.h` 与
`Runtime/BaseClasses/ILSOIResolver.h`：

| Unity | ZEngine 现状 |
|---|---|
| `MakeObjectPersistentAtFileID(heapID, fileID, pathName)` | `AssetManager::GetInstanceIDFromPathAndFileID(path, lfid)`（`AssetManager.cpp:804`） |
| `SerializedObjectIdentifier` / `m_InstanceIDRemap` | `Remapper`（`Core/Serialize/Remapper.h`），双向 `(sfIndex, lfid) ↔ InstanceID` |
| `GetPathName(InstanceID)` / path namespace | `PathIDToPathNameInternal(int)`（`AssetManager.h:288`）+ `RuntimeAssetManager::m_PathNames` |
| `ReadObject(InstanceID, ...)` 惰性加载 | `AssetManager::ReadObject(int32_t)`（`AssetManager.cpp:585`）→ `ReadObjectFromPersistentManager` |
| `MakeObjectUnpersistent` | `AssetManager::UnloadStream(path)`（`AssetManager.cpp:1111`） |
| `ILSOIResolver`（共享单例） | `IPPtrResolver` + `ScopedPPtrResolver` 的 **per-thread TLS 栈**（`IPPtrResolver.h`）+ `SerializedFilePPtrResolver`；注释明确说明为何比 Unity 的共享指针更适合并发扫描 |

所以 Phase 4 只补了**两个真实缺口 + 一个 bug**，没有重复造轮子：

- `Remapper::FindInstanceID(identifier, out)`：只读查询，**不 mint 新 ID**。
  原来 `GetOrGenerateInstanceID` 是 query-or-create，惰性加载场景判断「是否已登记」
  会顺手改变全局 ID 空间。`AssetManager::FindInstanceIDFromPathAndFileID(path, lfid)`
  是它的路径层封装，用 `InsertPathNameInternal(path, false)` 保证不创建命名空间条目。
- `Remapper::UnregisterInstanceID(id)`：注销双向映射（Unity `MakeObjectUnpersistent`）。
  只由显式卸载/替换路径调用；Object 析构仍走 ObjectManager 的表，不自动连锁
  （惰性加载语义允许磁盘对象仍存在时保留登记）。
- **修 bug**：`m_HighestInstanceID` 未初始化 → 每次运行 mint 出随机起点（探针首次观察到
  `1574002690`）。改成 `{0}`，现在 ID 空间确定（2/4/6…），符合「持久化对象单调递增正
  ID」契约。`IncreaseHighestInstanceID` 全仓库只在 Remapper 内部 `+2` 调用，没有外部
  设置起点，故初始化 0 安全。

验证：
- 独立探针（只链 `Remapper.cpp`）：只读查询不生成、`GetOrGenerate` 稳定、反向查询、
  `Unregister` 后查不到、重新登记拿到新 ID；确定性断言 `a=2 b=4 a2=6`，`ALL OK`。
- `cmake --build build/android-arm64 --target ZGameAndroid` → **37/37 + 增量 22/22，
  零错误**，32 MB `.so` 生成（`Remapper.h` 在首次编译中途修改，特意再跑一次增量保证所有
  TU 一致）。日志：`/root/workspace/.build-deps/build-unity-phase4.log` /
  `build-unity-phase4b.log`。

**Phase 5 / 6 的环境约束（下一轮处理）**：
- Phase 5（编辑器 `SerializedObject` / Undo / Prefab 变体）：ZEditor 在 Android 构建里被
  `engine/CMakeLists.txt` 的 ANDROID 分支跳过，本机无 X11/GPU，桌面编辑器构建跑不了；
  这一阶段只能写接口骨架 + 交 CI 验证，路线图 §4 已注明。
- Phase 6（`.meta`、目录布局、脚本后端等「有意偏离」）需要用户逐项决策，不会自动执行。

## 11. Phase 3 收尾 / 技术债清理（2026-12-05）

把 §9 里两条「仍待解决」落实。它们属于生命周期与消息系统的深化，且能被本机
Android 构建链完整验证；Phase 5 的编辑器范式因无 X11/GPU 暂缓（见 §10）。

- **§8 约束 2：`SetEnabled` 联动**。`Component::SetEnabled` 从 Component.h 的
  inline setter 挪到 `Component.cpp`（那里能看到完整 `GameObject`，可调用
  `IsActiveInHierarchy()`）。切换时重算 `(activeInHierarchy && enabled)` 合成状态，
  走 `NotifyLifecycleEnabled()` —— 与加载队列、`NotifyActiveChanged` 共享同一个
  `LifecycleEnabledState` 位，因此不会双重触发。Unity 的 `enabled` 复选框切换
  同样会发 `OnDisable` / `OnEnable`。
- **队列存活检查**。`AwakeFromLoadQueue::Item` 加可选 `IsAliveFn`；`DispatchAll`
  每轮派发前检查，对应 Unity `GameObject.cpp:514` 明确允许的「在 Awake/OnEnable
  里销毁对象」语义。`Component::IsLifecycleItemAlive()` 用
  `ObjectManager::IDToPointer(GetInstanceID()) == this` 判定，实现放在 Component.cpp。
  `Level::LoadObjectGraph` 的 Add 传入该探针；`Add` 第四个参数默认 `nullptr`，
  旧调用点（含独立探针）保持兼容。
- `Start` 首帧时序也已解决（见 §12）。

验证：
- 独立探针（只链 `AwakeFromLoadQueue.cpp`）：5 个 item 中 1 个在 Awake 里销毁、
  1 个初始已死；结果 10 次调用，销毁项只在 phase 0 出现、已死项完全不派发，
  越界队列降级与 `Clear()` 仍正常，`ALL OK`。
- `cmake --build build/android-arm64 --target ZGameAndroid` → **216/216，零错误**，
  `[216/216] Linking CXX shared library bin/libZGameAndroid.so` 完成；
  `Component.cpp` / `AwakeFromLoadQueue.cpp` / `Level.cpp` 全部重新编译，
  aarch64 Android 构建链完好。日志：
  `/root/workspace/.build-deps/build-unity-phase3b.log`。

## 12. Start 首帧时序（2026-12-05）

Unity: `MonoBehaviour::Start()` 在**第一次 Update 之前**调用一次，且只在
`activeInHierarchy && enabled` 时；加载期不调用。Phase 2 的加载队列原来在
第三趟直接调 `Start()`，时序偏早。

- 新增 `Lifecycle/StartGate.h`（header-only、引擎类型无关）：
  `MarkPending()`（加载队列调用）与 `TryInvoke(composite_enabled)`（Tick 每帧调用），
  保证只触发一次、禁用时保持 pending 直到启用。
- `Component`：`m_StartGate`（不序列化）、`MarkStartPending()`、
  `TryInvokeStart(composite_enabled)`、`IsStartCalled()`；Phase 2 thunk 的
  `kStart` 分支从 `Start()` 改为 `MarkStartPending()`。
- `GameObject::Tick`：在组件 Tick 主循环**之前**、通过 `IsActiveInHierarchy()`
  判定之后，遍历组件调 `TryInvokeStart(isEnabled())`。刻意放在
  `shouldComponentTick` 白名单之外 —— Start 是生命周期钩子而非逐帧回调，
  编辑器白名单不应该能永久屏蔽它。

验证：
- 独立探针（`StartGate`）：未标记不触发、禁用时保持 pending、首帧启用触发一次、
  重复调用不再触发、`Reset()` 后干净，`ALL OK`。
- 回归探针：队列三轮 / 去重状态机 / Remapper 全部仍 `ALL OK`。
- `cmake --build build/android-arm64 --target ZGameAndroid` → **478/478，零错误**，
  `[478/478] Linking CXX shared library bin/libZGameAndroid.so` 完成；
  `StartGate.h` 随 `Component.h` 进入全部 TU，aarch64 Android 构建链完好。
  日志：`/root/workspace/.build-deps/build-unity-start.log`。

至此 Phase 0–4 与 Phase 3 收尾的已识别技术债全部处理完。剩余：
Phase 5（编辑器范式，本机无 X11/GPU，只能写骨架交 CI）与
Phase 6（有意偏离项，需用户逐项决策）—— 见 §10。

## 13. Phase 5 落地记录（2026-12-05）

**核实结论（和 Phase 4 同样的模式）**：ZEngine 的编辑器范式**大部分已存在**：
- `Editor/Undo/UndoSystem.*` + `EditorUndo*`：完整事务栈（UE FTransBuffer +
  Unity Undo 混合，SWAP 记录模型、嵌套事务、隐式事务、coalesce、context、
  内存预算），有 `Editor/Undo/Test/UndoSystemSmokeTest.cpp`。
- `Runtime/Resource/Prefab/PropertyModification.*` / `PropertyPathResolver.*` /
  `PropertyValueLocator.*`：对应 Unity `Editor/Src/Prefabs/PropertyModification`，
  注释明确写了 1:1 对齐 layout。
- `Editor/AssetPipeline/AssetImporter.*` + Texture/Mesh/DataTable/Spine/Font/
  Shader Importer：对应 Unity `AssetImporter` / `AssetDatabase` 的导入层。
- `Editor/Inspector/`、`Editor/Serialize/`：目录与调用链都在。

**真实缺口**：`Editor/Serialize/SerializedObject.h` 只有一个空的 `Init()`，
`SerializedProperty.h` 是**空文件** —— Unity 的 `SerializedObject` /
`SerializedProperty`（FindProperty、ApplyModifiedProperties、Update、属性路径）
是 Inspector 属性编辑的核心，ZEngine 只有占位。

本轮补齐（接口骨架，**刻意保持引擎类型无关**，以便本机 headless 验证）：
- `SerializedProperty.h`：propertyPath / ValueType / 文本值（编码与
  PropertyModification 一致）/ modified 标志 / Unity 风格 Get/Set 便捷方法 /
  IsModified / ClearModifiedFlag / ResetValue。
- `SerializedObject.h/.cpp`：`Init`（记录目标数与 context）、`AddProperty`、
  `FindProperty`、`GetPropertyCount`、`HasModifiedProperties`、
  `ApplyModifiedProperties`、`Update`。
- **修 bug**：数值 setter 原先把 `std::to_string(1.5f)` 得到的 `"1.500000"` 与
  存着的 `"1.5"` 做字符串比较，no-op 编辑会被误判 dirty。改成按数值比较
  （先 Get 判等）。探针第一条断言就抓到了。

**明确的环境边界（不能假装做完）**：
- 反射填充（`Type` + `PropertyMetaRegistry::FindClass` → 生成属性表）与
  `ApplyModifiedProperties` 的**真实写回**（把文本值写进 Object 字段、向
  UndoSystem 登记事务）属于 Editor 层。Android 构建按
  `engine/CMakeLists.txt` 的 ANDROID 分支跳过整个 ZEditor，所以 Android 构建链
  本轮 `ninja: no work to do`。**但本机另有 headless preset 可编译 ZEditor**
  （见 §14），反射填充已落地并经该构建验证；写回与 Inspector 控件接线仍需
  能*运行*的桌面编辑器 GUI，交 CI。
- 因此 `ninja: no work to do` 是 Android 构建链的预期结果，不是「没验证」。

验证：
- host 独立探针（只链 `SerializedObject.cpp` + 两个头）：Init / AddProperty /
  FindProperty / 同值不 dirty / 改值 dirty / ApplyModifiedProperties 第一次生效、
  第二次返回 false / Update 清标志 / 便捷 getter，`ALL OK`。
- 回归探针：StartGate / 队列 / 去重状态机 / Remapper / MessageIdentifier 全部
  `ALL OK`。
- `cmake --build build/android-arm64 --target ZGameAndroid` → 零错误、
  `ninja: no work to do`，构建链未受影响。日志：
  `/root/workspace/.build-deps/build-unity-phase5.log`。

至此 Phase 0–5 中**本机可验证**的部分全部完成。剩余：
Phase 5 的 Editor 层接线（交 CI）与 Phase 6（有意偏离项，需用户逐项决策）。

## 14. headless ZEditor 构建与反射桥（2026-12-05）

**修正 §13 的环境判断**：本机虽然没有 X11/GPU 可*运行*编辑器 GUI，但
`linux_make_headless` preset（`build/headless`）**能编译并链接 ZEditor**：
`cmake --build build/headless --target ZEditor` → 702/702，零错误，
`bin/Debug/ZEditor`（292 MB）生成。所以 Editor 层的 C++ 改动不必只交 CI，
可以在本机做编译验证；只有「跑起来看 Inspector」仍然不行。

- 新增 `Editor/Serialize/SerializedObjectFactory.h/.cpp`：把 §13 里留给
  Editor 层的**反射填充**落地。`PopulateSerializedObject(so, objs, context)`
  先 `so.Init(...)`，再沿 `Type::base` 链遍历每个目标对象，用
  `PropertyMetaRegistry::FindClass(type)` 拿 `ZClassPropertyMeta`，为每个
  `ZPropertyMeta::serializedName` 生成一个 `SerializedProperty`（值为空，
  由 Inspector 读取 live 字段）。刻意保持 `SerializedObject` 本身引擎类型无关
  （host 探针仍可跑），反射依赖只落在 Factory 这一个 TU 里。

验证：
- headless ZEditor 全量 + 增量编译：702/702 与 632/632，**零错误**；
  `[604/632] Building ... SerializedObjectFactory.cpp.o` 与
  `SerializedObject.cpp.o` 都编进 ZEditor，`bin/Debug/ZEditor` 生成。
  日志：`/root/workspace/.build-deps/build-headless-zeditor.log` /
  `build-headless-zeditor2.log`。
- Android 构建链：`ninja: no work to do`（Editor 被跳过，属预期）。
- host 探针回归：SerializedObject / StartGate / 队列 / 状态机 / Remapper /
  MessageIdentifier 6/6 `ALL OK`。

**仍未验证（明确边界）**：
- `ApplyModifiedProperties` 的真实写回（把文本值写进 Object 字段）与
  Inspector 控件渲染 —— 需要能运行的桌面编辑器 GUI，交 CI。
- `PropertyValueLocator` 走的是序列化字节流覆盖，不是直接改 C++ 字段；
  接线时需要决定「整对象重序列化」还是「新增反射 setter」，这是设计决策，
  不在本轮自动拍板。

至此 objective 中「AssetDatabase / 导入管线与编辑器范式」在本机可验证的部分
（已存在的 UndoSystem / AssetImporter / PropertyModification + 补齐的
SerializedObject / SerializedProperty 骨架 + 反射填充桥）全部完成并经编译验证。
剩余只有 Phase 6（§2 的「有意偏离」四项，需用户逐项决策）与上述 GUI 接线。
