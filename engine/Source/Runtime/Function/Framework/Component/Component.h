#pragma once
#include "Runtime/BaseClasses/ImmediatePtr.h"
#include "Runtime/BaseClasses/Object.h"
#include "Runtime/Core/Serialize/SerializeUtility.h"
#include "Runtime/Function/Framework/Message/MessageIdentifier.h"
#include "Runtime/Function/Framework/Lifecycle/AwakeFromLoadQueue.h"
#include "Runtime/Function/Framework/Lifecycle/LifecycleEnabledState.h"
#include "Runtime/Function/Framework/Lifecycle/StartGate.h"

#include <EASTL/string.h>

#include <string>
#include <vector>

#include "Component.generated.h"

// Forward-declared: Transform.h includes Component.h, so the real type is only
// reachable from the .cpp (same reason GameObject.h forward-declares it).
class Transform;
class GameObject;

/// Unity 的四个"应用层"消息，用一趟广播走完（见 Component 里那四个虚函数）。
///
/// 做成枚举而不是四个独立方法，是因为它们共享同一条**遍历语义**（不判启用、
/// 遍历全部组件）；拆成四个方法就等于把这条语义抄四遍，抄漏一遍就是"某一条
/// 消息莫名其妙收不到"。
enum class AppEventKind : uint8_t
{
    /// `OnApplicationFocus(bool)` —— 窗口焦点变化。
    kFocus = 0,
    /// `OnApplicationPause(bool)` —— 世界开始 / 停止推进。
    kPause,
    /// `OnApplicationQuit()` —— 即将退出。bool 参数无意义。
    kQuit,
    /// `OnTransformParentChanged()` —— 宿主 Transform 换了父级。bool 参数无意义。
    kParentChanged,
    /// `OnTransformChildrenChanged()` —— 本对象的子级**列表**变了（加了一个或
    /// 少了一个）。bool 参数无意义。
    ///
    /// 与 kParentChanged 是一对互补的半边：改父级时，**子对象**收 kParentChanged、
    /// **新旧两个父对象**收 kChildrenChanged。只发一边的话，"把东西挂上来"这件
    /// 事有一半的观察者永远不知道。
    kChildrenChanged,
};

/// Unity 的七条鼠标消息，同样一趟广播走完（见 Component 里那七个虚函数）。
///
/// 与 `AppEventKind` 同样的理由做成枚举：它们共享"一趟走完宿主上的全部组件、
/// 只判 activeInHierarchy"这条语义。拆成七个方法就是把语义抄七遍。
enum class MouseEventKind : uint8_t
{
    /// `OnMouseEnter()` —— 鼠标刚移到这个对象上（进入那一帧一次）。
    kEnter = 0,
    /// `OnMouseOver()` —— 鼠标还在上面（每帧一次）。
    kOver,
    /// `OnMouseExit()` —— 鼠标刚离开（离开那一帧一次）。
    kExit,
    /// `OnMouseDown()` —— 在上面按下（按下那一帧一次）。
    kDown,
    /// `OnMouseDrag()` —— 按住期间每帧一次。
    kDrag,
    /// `OnMouseUp()` —— 松手。
    kUp,
    /// `OnMouseUpAsButton()` —— 松手，且松手时鼠标**仍在按下时那个对象**上。
    kUpAsButton,
};

// Component
ZCLASS()
class Component : public Object
{
    ZGENERATED_BODY(Component)

protected:
    // 必须初始化：组件 New 出来到 PostLoadResource 挂上父对象之间，SetScriptGuid 之类的 setter 用
    // `GetParentObject() != nullptr` 判断"是否已挂上"；未初始化时那是堆上的垃圾（spine.spawn 带 script=
    // 时在 TypeScriptComponent::BindAndAwake → GetTransform 里崩过，取决于堆布局，时有时无）
    GameObject* m_ParentObject {nullptr};
    bool m_IsDirty {false};
    bool m_IsScaleDirty {false};

    ZPROPERTY()
    bool m_Enabled {true};

    /// 运行时状态，不参与序列化（不是 ZPROPERTY）：每次加载重新推导。
    LifecycleEnabledState m_LifecycleEnabled;
    StartGate m_StartGate;

public:
    Component() = default;
    virtual ~Component() = default;

    /// Unity: GameObject's Component::CalculateSupportedMessages().
    /// Return the OR of GetOptimizedMask() for every typed message this
    /// component handles.  GameObject ORs these into its m_SupportedMessages so
    /// optimized broadcasts can be skipped entirely when nobody listens.
    /// Non-optimized messages (mask 0) never consult this mask.
    virtual MessageIdentifier::OptimizedMessageMask CalculateSupportedMessages() const { return 0; }

    /// Unity: Component::SendMessageAny() dispatch.  GameObject calls this for
    /// every attached component when a typed engine message is sent.  Default
    /// is a no-op so existing components are unaffected.
    virtual void OnEngineMessage(const MessageIdentifier& message, void* payload)
    {
        (void)message;
        (void)payload;
    }

    // ---- Unity 生命周期（Phase 2）--------------------------------------
    //
    // Unity: Object::AwakeFromLoad(mode) 由 AwakeFromLoadQueue 按队列调度，
    // MonoBehaviour 再走 Awake -> OnEnable -> Start 三阶段。ZEngine 这里给出
    // 同名虚钩子，由 Level::LoadObjectGraph 在整个对象图建立后统一调度。
    //
    // ⚠️ 与 PostLoadResource 是**两条独立路径**：PostLoadResource 必须在组件
    // 挂上 GameObject 时立即执行（多个组件靠它绑定 m_ParentObject、解析资源
    // 路径），不能挪进延迟队列。下面四个钩子默认空实现，现有组件零影响。

    /// Unity: ExecutionOrderManager 的默认队列。组件可覆写声明自己的队列
    /// （Rigidbody 先于 Collider、脚本最后）。ZEngine 用组件覆写代替 Unity 的
    /// 全局类型注册表，语义等价但不需要在静态初始化期注册类型。
    virtual AwakeQueueIndex GetAwakeQueue() const { return kComponentQueue; }

    /// Unity: Object::AwakeFromLoad(AwakeFromLoadMode)。加载期第一趟。
    virtual void AwakeFromLoad(AwakeFromLoadMode mode) { (void)mode; }
    /// Unity: MonoBehaviour::Awake()。
    virtual void Awake() {}
    /// Unity: MonoBehaviour::OnEnable()。第二趟（由统一状态机去重后触发）。
    virtual void OnEnable() {}
    /// Unity: MonoBehaviour::OnDisable()。合成启用状态变为 false 时触发。
    virtual void OnDisable() {}
    /// Unity: MonoBehaviour::Start()。第三趟。
    virtual void Start() {}
    /// Unity: GameObject.cpp:118 的 WillDestroyComponent() / OnDestroy()。
    /// Level::Unload 在清对象表之前对每个组件调用一次。
    virtual void OnDestroy() {}

    /// 统一的 OnEnable/OnDisable 入口：加载队列（Phase 2）与
    /// GameObject::NotifyActiveChanged（激活态变化）都走这里，由
    /// m_LifecycleEnabled 去重，避免加载期双重 OnEnable。
    void NotifyLifecycleEnabled(bool enabled)
    {
        bool hook_enabled = false;
        if (!m_LifecycleEnabled.Notify(enabled, hook_enabled))
        {
            return;
        }
        if (hook_enabled)
        {
            OnEnable();
        }
        else
        {
            OnDisable();
        }
    }

    bool IsLifecycleEnabledNotified() const { return m_LifecycleEnabled.IsNotified(); }

    /// Unity: Start() 延迟到首帧。加载队列只 MarkStartPending()；
    /// GameObject::Tick 每帧调用 TryInvokeStart(composite_enabled)，
    /// 由 StartGate 保证只触发一次、且只在启用状态下触发。
    void MarkStartPending() { m_StartGate.MarkPending(); }

    bool TryInvokeStart(bool composite_enabled)
    {
        if (!m_StartGate.TryInvoke(composite_enabled))
        {
            return false;
        }
        Start();
        return true;
    }

    bool IsStartCalled() const { return m_StartGate.IsCalled(); }

    /// AwakeFromLoadQueue 的回调桥：把 (phase, mode) 转发到上面的虚函数。
    static void InvokeLifecycleThunk(void* user, LifecyclePhase phase, AwakeFromLoadMode mode)
    {
        Component* component = static_cast<Component*>(user);
        if (component == nullptr)
        {
            return;
        }
        switch (phase)
        {
        case LifecyclePhase::kAwake:
            component->AwakeFromLoad(mode);
            component->Awake();
            break;
        case LifecyclePhase::kOnEnable:
            component->NotifyLifecycleEnabled(true);
            break;
        case LifecyclePhase::kStart:
            // Unity: Start is deferred to the first eligible Update, not run
            // during load.  StartGate is consumed by GameObject::Tick.
            component->MarkStartPending();
            break;
        default:
            break;
        }
    }

    /// AwakeFromLoadQueue 的存活检查：Unity 允许在 Awake / OnEnable 里销毁对象
    /// （GameObject.cpp:514 的注释），所以队列在派发每一轮前必须确认 item 的
    /// Object 还在 ObjectManager 的 InstanceID 表里。实现在 Component.cpp。
    static bool IsLifecycleItemAlive(void* user);

    // Instantiating the component after definition loaded
    virtual void PostLoadResource(GameObject* parent_object) { m_ParentObject = parent_object; }

    /// Read-only access to the GameObject this Component is attached to. Used by
    /// editor code (e.g. PrefabUtilityEditor's component-suppress pipeline)
    /// that needs to navigate from a Component back to its host without
    /// re-walking every GameObject's m_Components list.
    ///
    /// ZFUNCTION: also how the TS Behaviour binding publishes
    /// `this.component.gameObject`. Binding `Component` at all is what makes the
    /// pesapi registry know the type id, which `native_object_to_value` needs
    /// before any Component* can be handed to JS.
    ZFUNCTION()
    GameObject* GetParentObject() const { return m_ParentObject; }

    /// Bind the owner back-pointer WITHOUT running PostLoadResource. For template
    /// graphs -- a PrefabAsset loaded to be cloned, applied to or re-saved -- that must
    /// be navigable child Transform -> GameObject but must not register with live
    /// systems (scene roots, renderers, physics, scripts). Never overwrites an owner
    /// that is already bound.
    void BindOwnerIfUnbound(GameObject* owner)
    {
        if (m_ParentObject == nullptr)
        {
            m_ParentObject = owner;
        }
    }

    /// 每帧一次，`delta_time` 是**帧间隔**（受 timeScale，但随帧率浮动）。
    virtual void Tick(float delta_time) {};

    /// 每个固定步一次，`fixed_delta_time` 恒为 `TimeState::GetFixedDeltaTime()`。
    ///
    /// 与 Tick 的分工
    /// --------------
    /// 一帧内 FixedTick 可能跑 **0 次**（帧率高于固定步率）也可能跑多次
    /// （掉帧补步），且**一定在 Tick 之前**（见 Application::LogicalTick）。
    /// 所以：
    ///   - 需要确定性/可复现的东西放这里 —— 物理积分、角色移动、状态机计时、
    ///     联网需要对齐的状态推进。
    ///   - 只影响表现的东西放 Tick —— 输入采样后的一次性响应、UI 动画、相机
    ///     跟随（除非你要它跟物理同步）。
    /// 两边都写同一个状态是典型 bug：帧率一变，结果就在"跑几次"之间横跳。
    ///
    /// 默认空实现，与 Tick 一致：绝大多数组件不需要固定步。
    virtual void FixedTick(float fixed_delta_time) { (void)fixed_delta_time; }

    /// Unity 的 `LateUpdate`：每帧一次，在所有组件的 `Tick` **之后**。
    ///
    /// 存在的理由就是"我必须在别人都 Update 完之后再动" —— 相机跟随是最典型的
    /// 一个：写在 Update 里的话，它追随的目标可能在这一帧的 Update 里才刚移动，
    /// 于是相机永远追的是上一帧的位置，表现为抖动或滞后一帧。
    ///
    /// 顺序（Unity 同）：FixedTick（0..n 次）→ Tick → LateTick → 帧末。
    ///
    /// 默认空实现，与 Tick 一致。⚠️ 三个 Tick 的**启用判定必须完全一致**
    /// （见 GameObject::LateTick）：出现"Update 跑了但 LateUpdate 没跑"时，
    /// 组件状态会静默地在两套节奏之间错位，而且只在特定帧率下复现。
    virtual void LateTick(float delta_time) { (void)delta_time; }

    virtual void OnSerializedFieldsUpdated() {}

    /// 宿主 GameObject 的**层级激活状态**（activeInHierarchy）刚发生变化时的通知。
    /// 传进来的 `active` 是变化后的新值：父级被停用时，子对象自己的 activeSelf
    /// 没动，但这里收到 false。
    ///
    /// 为什么必须有这个钩子、不能让组件自己在 Tick 里判断：GameObject::Tick 在对象
    /// 未激活时**直接 return**，组件压根不会被 Tick 到。也就是说"停用"这件事在
    /// 时序上没有任何一次 Tick 能替组件收尾 —— BaseRenderer 那条"提交空 parts 撤掉
    /// 渲染实体"的路子就一直是死的（对象停用了，画面上还留着）。状态变化只能由
    /// GameObject 主动推给组件。
    ///
    /// 语义对应 Unity 的 OnEnable / OnDisable，但**不**排队到帧末：这里要的就是
    /// 立刻生效（同一帧内画面就得跟着变）。
    virtual void OnOwnerActiveChanged(bool active) { (void)active; }

    /// Editor undo/redo just overwrote this component's serialized fields in place
    /// (UE UObject::PostEditUndo). The default re-derives runtime state the same way
    /// an Inspector edit does; override when a field change needs more than that --
    /// e.g. a path that is only resolved in PostLoadResource.
    virtual void PostEditUndo() { OnSerializedFieldsUpdated(); }

    // ---- Unity 的"应用层"消息 ------------------------------------------
    //
    // `OnApplicationFocus` / `OnApplicationPause` / `OnApplicationQuit` /
    // `OnTransformParentChanged`。它们与上面那三个 Tick 有一个**方向性**的
    // 差别，值得单独说：
    //
    //   * Tick / FixedTick / LateTick 是"拉"：引擎每帧问一次，判据是
    //     `enabled && activeInHierarchy` 再叠编辑器白名单。
    //   * 这四个是"推"：整个应用范围内发生了一件事，谁注册了谁就收到，
    //     **不判** enabled / activeInHierarchy / 白名单。
    //
    // 不判是有意的，而且和 Unity 一致（Unity 的 `OnApplicationPause` 文档写
    // 的就是 "sent to all GameObjects"，失活的对象也收）。理由：
    //   - "应用要退出了"这件事与某个对象当前激不激活无关，被停用的对象同样
    //     要收尾（存档、断开连接、写日志）。按激活态过滤掉它，得到的是"偶尔
    //     存不上档"这种没法复现的 bug。
    //   - 它们一帧最多一次、且不由帧率驱动，不存在"两套节奏错位"的问题，
    //     所以也不需要 Tick 那套判据来保持一致。
    //
    // 派发路径：`GameObject::BroadcastAppEvent` 一趟走完所有组件（按 kind
    // switch 到下面四个虚函数）。不分四个方法是因为它们共享"遍历全部组件、
    // 不判启用"这一条语义，分开写就有机会在其中一个里手滑加回判据。

    /// 窗口拿到 / 失去焦点。`has_focus` 是变化后的新值。Unity 的
    /// `OnApplicationFocus(bool)`。
    virtual void OnApplicationFocus(bool has_focus) { (void)has_focus; }

    /// 应用被挂起 / 恢复。`paused` 为 true 表示世界停止推进。Unity 的
    /// `OnApplicationPause(bool)`。
    ///
    /// 与 Focus 的分工（桌面端最容易混的一点）：Focus 是"键盘给谁了"，Pause
    /// 是"还跑不跑"。窗口失焦但 `runInBackground == true` 时 Focus(false)
    /// 会来、Pause 不会 —— 这正是 Unity 桌面端的行为。
    virtual void OnApplicationPause(bool paused) { (void)paused; }

    /// 应用即将退出。Unity 的 `OnApplicationQuit()`。
    ///
    /// ⚠️ 这是**唯一的**退出通知，没有第二次。要存档 / 断连只能写在这里。
    virtual void OnApplicationQuit() {}

    /// 本对象 Transform 的父级刚变了。Unity 的 `OnTransformParentChanged()`。
    ///
    /// 只发给**宿主对象自己**的组件，不发给子树 —— Unity 也是这样（改父级的是
    /// 这个对象，子对象的 `transform.parent` 没动）。
    virtual void OnTransformParentChanged() {}

    /// 本对象的子级**列表**刚变了：加了一个或掉了一个。Unity 的
    /// `OnTransformChildrenChanged()`。
    ///
    /// ⚠️ 与 `OnTransformParentChanged` 是同一件事的两半，但收的人**不同**：
    /// 那个发给子对象，这个发给**父对象**（旧的那个和新的那个各一次）。
    /// 搞反成"发给子对象"是最容易犯的错 —— 两边都是"层级变了"，而且子对象上
    /// 已经有一个同名相近的回调了，看起来非常合理。
    ///
    /// ⚠️ 只认**成员增减**，不认重排：`SetSiblingIndex` 改动的是顺序而不是
    /// "有几个孩子"，刻意不发。Unity 文档的说法是 "the list of children has
    /// changed"，读成成员增减；若读成顺序变化，编辑器里拖一次排序就会给脚本
    /// 灌进几十次回调。判断错了改一行即可，所以这里写死成增减。
    virtual void OnTransformChildrenChanged() {}

    // ---- Unity 的 gizmo 消息 -------------------------------------------
    //
    // 脚本在这两个钩子里调 `Gizmos.DrawXxx`，画出来的东西活一帧（见
    // ScriptGizmos.h 的后端说明）。
    //
    // ⚠️ **不判 enabled** —— 这与三个 Tick 正相反，而且是 Unity 明文写了的：
    // MonoBehaviour 参考页说 "The checkbox for disabling a MonoBehavior will
    // only prevent Start(), Awake(), Update(), FixedUpdate(), and OnGUI() from
    // executing"。也就是说**停用的脚本照样画 gizmo**。
    //
    // 理由很直接：调试辅助线属于"我写在哪个对象上就该在那里看见"。被 enabled
    // 静默藏掉的 gizmo 与"压根没写"长得一模一样 —— 你会在别处找原因，而这
    // 一类 bug 的现场（一条该出现却没出现的线）本身不留下任何痕迹。
    //
    // 判据只剩 `activeInHierarchy`，由派发方把关
    // （`GameObject::BroadcastDrawGizmos`）：整个对象在层级里都已经不在了，
    // 画它的辅助线没有意义。
    //
    // 派发是"推"（整个关卡一趟走完），不是"拉"，与 kChildrenChanged 那一组
    // 同类、与三趟 Tick 不同类。

    /// Unity 的 `OnDrawGizmos()`：每帧（含编辑器帧）一次，无选中要求。
    virtual void OnDrawGizmos() {}

    // ---- Unity 的鼠标消息 ------------------------------------------------
    //
    // `OnMouseEnter/Over/Exit/Down/Drag/Up/UpAsButton`。派发方是
    // `MouseEventDispatcher`（每帧一次，从主相机打一条射线到物理世界里找"鼠标
    // 下面是谁"）。
    //
    // 判据与 gizmo 那一组**相同**：只判 `activeInHierarchy`，不判 enabled。
    // 依据还是 MonoBehaviour 参考页那句 "The checkbox for disabling a
    // MonoBehavior will only prevent Start, Awake, Update, FixedUpdate, and
    // OnGUI from executing" —— 那句清单里没有 OnMouse*。
    //
    // ⚠️ 这是三套判据里的第二套（Tick 全判、AppEvent 全不判、gizmo 与鼠标只判
    // 层级激活）。别顺手改成"看起来更合理"的那两种。

    /// 鼠标刚移到本对象上（进入那一帧一次）。
    virtual void OnMouseEnter() {}
    /// 鼠标还在本对象上（每帧一次）。
    virtual void OnMouseOver() {}
    /// 鼠标刚离开本对象（离开那一帧一次）。
    virtual void OnMouseExit() {}
    /// 鼠标在本对象上按下（按下那一帧一次）。
    virtual void OnMouseDown() {}
    /// 按住期间每帧一次。⚠️ 发给**按下时**那个对象，不是当前悬停的那个。
    virtual void OnMouseDrag() {}
    /// 松手。同样发给按下时那个对象。
    virtual void OnMouseUp() {}
    /// 松手，且松手时鼠标**仍在**按下时那个对象上（按钮语义）。
    virtual void OnMouseUpAsButton() {}

    // ---- Unity 的可见性消息 ----------------------------------------------
    //
    // `OnBecameVisible` / `OnBecameInvisible`。派发方是 `BaseRenderer`（每帧比一
    // 次"这帧看得见吗"，只在**变化**那一帧发一次）。
    //
    // 判据与 gizmo / 鼠标那一组**相同**：只判 `activeInHierarchy`，不判 enabled。
    // 依据还是 MonoBehaviour 参考页那句 "enabled will only prevent Start, Awake,
    // Update, FixedUpdate, and OnGUI" —— 可见性消息不在那份清单里。
    //
    // ⚠️ 别和"渲染器被停用"混为一谈：停用渲染器 ⇒ 不渲染 ⇒ 可见性根本不会变
    // true，那是 `BaseRenderer::UpdateVisibilityAndNotify` 里判的。这里说的是
    // 收到消息的**脚本**自己被停用时照样收得到。

    /// 这个对象上的渲染器刚进入某台相机的视锥。
    virtual void OnBecameVisible() {}
    /// 刚离开**所有**相机的视锥。
    virtual void OnBecameInvisible() {}

    /// Unity 的 `OnDrawGizmosSelected()`：只在宿主对象**被选中**时来。
    ///
    /// "额外"是关键：选中时**两个都会收到**（先 `OnDrawGizmos()` 再
    /// `OnDrawGizmosSelected()`），不是二选一。写反成二选一的话，选中对象的
    /// 常驻辅助线会消失 —— 又是"看起来像没写"的那一类。
    virtual void OnDrawGizmosSelected() {}

    bool IsDirty() const { return m_IsDirty; }

    void setDirtyFlag(bool is_dirty) { m_IsDirty = is_dirty; }
    ZFUNCTION()
    virtual bool isEnabled() const { return m_Enabled; }
    ZFUNCTION()
    /// Implemented in Component.cpp: needs the full GameObject definition to
    /// recompute the (activeInHierarchy && enabled) composite state and fire
    /// OnEnable / OnDisable through NotifyLifecycleEnabled().  Unity fires those
    /// hooks when the `enabled` checkbox toggles too, not only on SetActive.
    virtual void SetEnabled(bool enabled);

    bool m_TickInEditorMode {false};

    // =========================================================================
    // Unity 的 Component 门面
    // =========================================================================
    //
    // Unity 的脚本 99% 的"我自己在哪 / 我身上有什么"入口都在 Component 上，
    // 而这里原本只有 3 个 ZFUNCTION。补的不是新能力（都转发到宿主
    // GameObject），是**脚本能不能用** —— 组件自己不存组件列表也不存名字，
    // 脚本没有 `GetComponent` 就只能靠 `gameObject.GetComponent(...)`，
    // 于是每个 TS behaviour 都要先写一行 `this.component.gameObject` 才能
    // 开始干活，而 Unity 里这两者从来就是等价的。
    //
    // 全部方法对"没有宿主"都是安全的（返回 null / 空 / false），因为组件的
    // 生命周期里确实存在 `m_ParentObject == nullptr` 的窗口：New 出来到
    // PostLoadResource 之间。脚本没理由关心这个窗口，但它撞上时也不该崩。

    /// TS 入口 `comp.transform`。等价于 `comp.gameObject.transform`。
    ///
    /// 定义在 .cpp：Transform.h 反向 include 了本文件（同 Component.h 顶部
    /// 的前向声明）。
    ZFUNCTION()
    Transform* GetTransform() const;

    /// TS 入口 `comp.name`。
    ///
    /// **返回宿主 GameObject 的名字，不是 `Object::name`** —— Unity 的
    /// `Component.name` 与游戏对象及其所有组件共享同一个名字，脚本里
    /// `this.name` 拿到的应该是 "Player" 而不是组件自己的空串。
    /// 没有宿主时退回 `Object::name`（此时它是唯一可信的来源）。
    ZFUNCTION()
    const eastl::string& GetName() const;

    ZFUNCTION()
    void SetName(const eastl::string& new_name);

    /// TS 入口 `comp.tag` / `comp.CompareTag(t)`。转发到宿主；无宿主时
    /// 返回 `"Untagged"`（TagLayerManager 的默认）—— 不返回空串，理由同
    /// GameObject::GetTag：空串会让 `CompareTag("")` 恒真。
    ///
    /// 按值返回（GameObject::GetTag 是按引用）：无宿主时那个默认值是
    /// `TagLayerManager::kUntagged`，一个 `constexpr const char*`，没有可
    /// 以取引用的 eastl::string 存储。
    ZFUNCTION()
    eastl::string GetTag() const;

    ZFUNCTION(Name="SetTag")
    bool SetTagByName(const eastl::string& tag);

    ZFUNCTION(Name="CompareTag")
    bool CompareTagName(const eastl::string& tag) const;

    /// TS 入口 `comp.GetComponent(type)`：宿主身上的第一个匹配组件。
    /// 无宿主或类型名没注册时返回 nullptr。
    ZFUNCTION(Name="GetComponent")
    Component* GetComponentByTypeName(const std::string& component_type_name) const;

    /// TS 入口 `comp.GetComponents(type)`：宿主身上的全部匹配组件。
    ZFUNCTION(Name="GetComponents")
    std::vector<Component*> GetComponentsByTypeName(const std::string& component_type_name) const;

    /// TS 入口 `comp.GetComponentInChildren(type)`：宿主**及其后代**里的第一个。
    ZFUNCTION(Name="GetComponentInChildren")
    Component* GetComponentInChildrenByTypeName(const std::string& component_type_name) const;

    ZFUNCTION(Name="GetComponentsInChildren")
    std::vector<Component*> GetComponentsInChildrenByTypeName(const std::string& component_type_name) const;

    /// TS 入口 `comp.GetComponentInParent(type)`：宿主**及其祖先**里的第一个。
    ZFUNCTION(Name="GetComponentInParent")
    Component* GetComponentInParentByTypeName(const std::string& component_type_name) const;

    ZFUNCTION(Name="GetComponentsInParent")
    std::vector<Component*> GetComponentsInParentByTypeName(const std::string& component_type_name) const;

    /// TS 入口 `comp.SendMessage(name)`。返回真正收到消息的组件数（0 = 拼错了
    /// 方法名），语义与 GameObject.SendMessage 完全一致。
    ZFUNCTION(Name="SendMessage")
    int SendMessageByName(const eastl::string& method_name);

    ZFUNCTION(Name="BroadcastMessage")
    int BroadcastMessageByName(const eastl::string& method_name);

    ZFUNCTION(Name="SendMessageUpwards")
    int SendMessageUpwardsByName(const eastl::string& method_name);

    ZSCRIPTPROPERTY(Name="name", Getter="GetName", Setter="SetName")
    ZSCRIPTPROPERTY(Name="tag", Getter="GetTag", Setter="SetTagByName")
    ZSCRIPTPROPERTY(Name="transform", Getter="GetTransform")
    ZSCRIPTPROPERTY(Name="gameObject", Getter="GetParentObject")
    // `enabled` 不在这里：`m_Enabled` 本身就是 ZPROPERTY()，ZHeaderTool 已经
    // 把它发布成 `enabled` 了（再挂一条会撞名，工具会直接报错）。
};

class ComponentDefinitionRes
{
public:
    std::string m_TypeName;
    std::string m_Component;
};

struct ObjectInstanceRes
{
    DECLARE_SERIALIZE(ObjectInstanceRes)

public:
    eastl::string m_Name;
    eastl::string m_Definition;

    std::vector<ImmediatePtr<Component>> m_InstancedComponents;
};

template<typename TransferFunction>
void ObjectInstanceRes::Transfer(TransferFunction& transfer)
{
    transfer.Transfer(m_Name, "name");
    transfer.Transfer(m_Definition, "definition");
    transfer.Transfer(m_InstancedComponents, "instanced_components");
}