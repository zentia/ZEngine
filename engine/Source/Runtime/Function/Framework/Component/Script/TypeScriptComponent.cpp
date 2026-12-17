#include "Runtime/Function/Framework/Component/Script/TypeScriptComponent.h"

#include "Runtime/Core/Base/SystemRegistry.h"
#include "Runtime/Core/Log/LogSystem.h"
#include "Runtime/Core/Serialize/SerializationMetaFlags.h"  // for TransferMetaFlags::HideInEditorMask
#include "Runtime/Project/ProjectInfo.h"
#include "Runtime/Resource/ResType/Data/ScriptAsset.h"
#include "Runtime/Function/Framework/Component/Transform/Transform.h"
#include "Runtime/Scripting/ScriptRegistry.h"
#include "Runtime/Scripting/ScriptingManager.h"  // transitively brings pesapi.h via ScriptEnv.h

// `g_isEditor` 由编辑器侧写入（与 g_isPlaying 同一机制：Runtime 不能依赖
// Editor 模块）。声明在 Application.h，但那个头会带进 ZCLASS Application 的
// 整个反射声明 —— 这里只要这一个 bool。
extern bool g_isEditor;

namespace
{
    // Single TS-side UI logic instance (CaptureUI). UMG named events are
    // process-wide, so they need one well-known dispatch target.
    pesapi_value_ref s_CaptureUIInstance = nullptr;
}

void UMG_InvokeCaptureUI()
{
    if (s_CaptureUIInstance == nullptr)
        return;
    auto* sm = GET_SYSTEM(ScriptingManager);
    if (sm != nullptr)
    {
        sm->InvokeInstanceMethod(s_CaptureUIInstance, "OnCaptureButtonClicked");
    }
}

// =============================================================================
// RTTI / serialisation boilerplate.
//
// Behaviour itself is registered separately (see Behaviour.cpp); this is the
// concrete subclass that user-authored TypeScript classes shadow at runtime.
// The auto-registrar inside IMPLEMENT_REGISTER_CLASS runs at static-init time
// and registers TypeScriptComponent with TypeManager, so no manual entry in
// RegisterRuntime.cpp is required.
// =============================================================================

// -----------------------------------------------------------------------------
// Construction / destruction
// -----------------------------------------------------------------------------

TypeScriptComponent::TypeScriptComponent()
{
    // Opt into edit-mode tick. The dispatch in GameObject::Tick consults
    // g_editorTickComponentTypes (a string set populated by EditorApplication
    // at startup), so flipping this flag alone isn't enough -- the editor-side
    // registration is what actually lets OnUpdate fire while not in Play
    // mode. We keep the flag set anyway so anyone reading the field sees the
    // intent.
    m_TickInEditorMode = true;
}

TypeScriptComponent::~TypeScriptComponent()
{
    // Component dtors fire on scene unload / GameObject destruction. Make
    // sure the JS instance is told the host is going away, then release
    // the strong ref so QuickJS can collect it.
    TearDown();
}

// -----------------------------------------------------------------------------
// Lifecycle
// -----------------------------------------------------------------------------

void TypeScriptComponent::PostLoadResource(GameObject* parent_object)
{
    // Always run the base wiring first so GetParentObject() works for any
    // helper invoked below.
    Super::PostLoadResource(parent_object);

    // Empty GUID = component was added but never bound to a script. That's
    // a valid intermediate state (e.g. user just dropped one in the
    // inspector), so don't log spam -- just stay dormant.
    if (m_ScriptGuid.empty())
        return;

    BindAndAwake();
}

void TypeScriptComponent::Tick(float delta_time)
{
    if (m_JsInstance == nullptr)
        return;

    auto* sm = GET_SYSTEM(ScriptingManager);
    if (sm == nullptr)
        return;

    auto ref = static_cast<pesapi_value_ref>(m_JsInstance);
    sm->InvokeInstanceMethodNumber(ref, "OnUpdate", static_cast<double>(delta_time));
}

void TypeScriptComponent::FixedTick(float fixed_delta_time)
{
    if (m_JsInstance == nullptr)
        return;

    auto* sm = GET_SYSTEM(ScriptingManager);
    if (sm == nullptr)
        return;

    auto ref = static_cast<pesapi_value_ref>(m_JsInstance);
    sm->InvokeInstanceMethodNumber(ref, "OnFixedUpdate", static_cast<double>(fixed_delta_time));
}

void TypeScriptComponent::LateTick(float delta_time)
{
    if (m_JsInstance == nullptr)
        return;

    auto* sm = GET_SYSTEM(ScriptingManager);
    if (sm == nullptr)
        return;

    auto ref = static_cast<pesapi_value_ref>(m_JsInstance);
    sm->InvokeInstanceMethodNumber(ref, "OnLateUpdate", static_cast<double>(delta_time));
}

void TypeScriptComponent::SetEnabled(bool enabled)
{
    Super::SetEnabled(enabled);
    RefreshEnabledState();
}

void TypeScriptComponent::OnOwnerActiveChanged(bool active)
{
    (void)active;
    Super::OnOwnerActiveChanged(active);
    RefreshEnabledState();
}

void TypeScriptComponent::RefreshEnabledState()
{
    const GameObject* host = GetParentObject();
    // 没有宿主时按"不在层级里"处理：构造期 / 反序列化期 OnOwnerActiveChanged
    // 会先于 PostLoadResource 到达，那时既不该发 OnEnable 也没有可发的实例。
    const bool now = isEnabled() && (host != nullptr) && host->IsActiveInHierarchy();

    if (now == m_LastEnabledAndActive)
    {
        return;
    }
    m_LastEnabledAndActive = now;

    // 还没绑上（或已解绑）时只记状态：等 BindAndAwake 走到 OnAwake 之后自己
    // 补那一次。这里发的话实例是 null，InvokeMethod 静默无事发生，但
    // m_LastEnabledAndActive 已经被写过了 —— 真正该发的那一次反而被吞掉。
    if (m_JsInstance == nullptr)
    {
        return;
    }

    InvokeMethod(now ? "OnEnable" : "OnDisable");
}

// -----------------------------------------------------------------------------
// Unity 的应用层消息
// -----------------------------------------------------------------------------
//
// 这一组与上面 OnUpdate / OnEnable 那一组有一个**方向**上的差别：
//
//   * OnUpdate / OnLateUpdate / OnEnable 由**宿主对象的状态**驱动 —— 对象被
//     停用就收不到，这是"Tick 判据"那一套；
//   * 这里四个由**整个应用**驱动（焦点、暂停、退出、改父级），派发侧刻意不判
//     enabled / activeInHierarchy（见 Component 里那四个虚函数的注释）。
//
// 所以在这一层**也不能**补判：`GameObject::BroadcastAppEvent` 已经决定要发给
// 所有组件了，脚本侧再加一道 `isEnabled()` 就等于把"被停用的对象也要能收到
// 退出通知"这条语义又删掉一半 —— 而且只删掉脚本那一半，C++ 组件仍然收得到。

void TypeScriptComponent::OnApplicationFocus(bool has_focus)
{
    InvokeMethodBool("OnApplicationFocus", has_focus);
}

void TypeScriptComponent::OnApplicationPause(bool paused)
{
    InvokeMethodBool("OnApplicationPause", paused);
}

void TypeScriptComponent::OnApplicationQuit()
{
    // 这里**不**解绑也不置空：Unity 的 OnApplicationQuit 之后对象照常存在
    // （只是进程马上要没了）。在这里 TearDown 的话，如果"退出"又被取消
    // （编辑器里停 Play 就是这种），对象会变成一个没有脚本实例的空壳。
    InvokeMethod("OnApplicationQuit");
}

void TypeScriptComponent::OnTransformParentChanged()
{
    InvokeMethod("OnTransformParentChanged");
}

void TypeScriptComponent::OnTransformChildrenChanged()
{
    // ⚠️ 名字与上面那个只差一个词，但收的人完全不是同一个：那个是"我换父级
    // 了"（发给子对象），这个是"我的孩子多了/少了一个"（发给父对象）。把这里
    // 写成 `InvokeMethod("OnTransformParentChanged")` 是最容易犯也最难发现的
    // 错 —— 脚本侧两个回调都在，只是该来的那个永远不来。
    InvokeMethod("OnTransformChildrenChanged");
}

void TypeScriptComponent::OnDrawGizmos()
{
    InvokeMethod("OnDrawGizmos");
}

void TypeScriptComponent::OnDrawGizmosSelected()
{
    // ⚠️ 与上面那个名字只差一个词，写错成 `"OnDrawGizmos"` 的话：选中对象的
    // 常驻辅助线照常来一次、仅选中的那次永远不来 —— 脚本侧两个回调都在，
    // 现场只表现为"选中之后多出来的那部分没画"，没有任何报错。
    InvokeMethod("OnDrawGizmosSelected");
}

void TypeScriptComponent::OnMouseEnter()
{
    InvokeMethod("OnMouseEnter");
}

void TypeScriptComponent::OnMouseOver()
{
    InvokeMethod("OnMouseOver");
}

void TypeScriptComponent::OnMouseExit()
{
    InvokeMethod("OnMouseExit");
}

void TypeScriptComponent::OnMouseDown()
{
    InvokeMethod("OnMouseDown");
}

void TypeScriptComponent::OnMouseDrag()
{
    // ⚠️ 与 `OnMouseEnter` / `OnMouseDown` 是三个不同的时刻，名字却都很像。写成
    // `"OnMouseDown"` 的话：按住不动的每一帧都会当成一次新的按下 —— 脚本里表现为
    // "点击计数疯涨"，而回调本身一直在被调到，没有任何报错。
    InvokeMethod("OnMouseDrag");
}

void TypeScriptComponent::OnMouseUp()
{
    InvokeMethod("OnMouseUp");
}

void TypeScriptComponent::OnMouseUpAsButton()
{
    // 与 `OnMouseUp` 唯一的差别是"松手时鼠标还在不在同一个对象上"。写错成
    // `"OnMouseUp"` 的话：按下后拖出去再松手也会触发点击 —— 而"按钮"的语义恰恰
    // 是要求按下和松开在同一个对象上。
    InvokeMethod("OnMouseUpAsButton");
}

void TypeScriptComponent::OnBecameVisible()
{
    // ⚠️ 与 `OnBecameInvisible` 只差一个词，转发串了的话脚本里表现为"进出视锥
    // 计数同时 +1"，而两个回调都在被调到 —— 没有任何报错。
    InvokeMethod("OnBecameVisible");
}

void TypeScriptComponent::OnBecameInvisible()
{
    InvokeMethod("OnBecameInvisible");
}

void TypeScriptComponent::OnSerializedFieldsUpdated()
{
    // Unity 的 `OnValidate()`：编辑器里 Inspector 改了序列化字段之后调用
    // （Unity 在加载组件时也会调一次，这里同）。
    //
    // **只在编辑器下调**：Player 里 OnSerializedFieldsUpdated 唯一的调用方是
    // 反序列化 / 实例化路径，那里脚本实例还没绑上（InvokeMethodBool 自己就
    // 返回 false），所以不额外判 g_isEditor 也不会多发；显式判一次是为了让
    // 这条语义留在代码里而不是留在"恰好没调用方"上。
    if (g_isEditor)
    {
        InvokeMethod("OnValidate");
    }
}

// -----------------------------------------------------------------------------
// Authoring hooks
// -----------------------------------------------------------------------------

void TypeScriptComponent::SetScriptGuid(const eastl::string& guid)
{
    if (m_ScriptGuid == guid)
        return;

    // Re-bind: tear down the old instance first so OnDestroy fires under the
    // old class context, then point at the new script.
    TearDown();
    m_ScriptGuid = guid;

    // Only auto-bind if we're already attached to a GameObject -- otherwise
    // postLoadResource will pick up the new value when the component goes
    // live.
    if (GetParentObject() != nullptr && !m_ScriptGuid.empty())
        BindAndAwake();
}

void TypeScriptComponent::SetClassName(const eastl::string& class_name)
{
    if (m_ClassName == class_name)
        return;

    TearDown();
    m_ClassName = class_name;

    if (GetParentObject() != nullptr && !m_ScriptGuid.empty())
        BindAndAwake();
}

bool TypeScriptComponent::TryBind()
{
    // Already bound -> nothing to do.
    if (m_JsInstance != nullptr)
        return true;

    // Need a parent (BindAndAwake reads parent state) and a non-empty guid.
    // Both can be missing during the brief window between component
    // construction and the popup attaching it -- we just bail quietly,
    // matching SetScriptGuid's policy.
    if (GetParentObject() == nullptr || m_ScriptGuid.empty())
        return false;

    BindAndAwake();  // logs its own failure reasons; we don't need to here
    return m_JsInstance != nullptr;
}

// -----------------------------------------------------------------------------
// Helpers
// -----------------------------------------------------------------------------

bool TypeScriptComponent::ResolveScript(std::string& resolved_class_name)
{
    auto registry = GET_SYSTEM(ScriptRegistry);
    if (registry == nullptr)
    {
        LOG_ERROR(ZScripting,
                  "TypeScriptComponent: ScriptRegistry not available "
                  "(guid='{}')",
                  m_ScriptGuid.c_str());
        return false;
    }

    ScriptAsset* asset = registry->FindByGuid(m_ScriptGuid);
    if (asset == nullptr)
    {
        LOG_ERROR(ZScripting,
                  "TypeScriptComponent: no ScriptAsset for guid '{}' (was the .ts deleted?)",
                  m_ScriptGuid.c_str());
        return false;
    }

    if (asset->m_CompiledRelPath.empty())
    {
        LOG_ERROR(ZScripting,
                  "TypeScriptComponent: script '{}' (guid '{}') has no compiled output yet -- "
                  "make sure tsc has run at least once",
                  asset->m_SourceRelPath.c_str(),
                  m_ScriptGuid.c_str());
        return false;
    }

    // ScriptAsset stores compiled paths as project-relative AND lower-cased
    // on Windows (see ScriptRegistry::normaliseInternal -- the lookup map
    // is case-folded so "Player.ts" and "player.ts" can't collide). The
    // module id used by ScriptingManager / ScriptEnv however is whatever
    // PathToModuleId() produces, which is `filesystem::relative` against
    // the on-disk js root and therefore preserves the actual case of the
    // file. Going through string-prefix-stripping here would either
    // silently fail (case-sensitive compare) or hand back a lower-cased
    // id that LoadModule's cache lookup misses against the cold-start /
    // hot-reload entry already keyed by the real-case id.
    //
    // The robust path is: rebuild the absolute .js path by joining
    // <project_root> with m_CompiledRelPath, then ask ScriptingManager
    // to map that back to a module id. That uses the exact same code path
    // as the file watcher and the startup directory scan, so the resulting
    // string is guaranteed to match whatever LoadModule registered.
    std::filesystem::path abs_js_path;
    {
        auto project_info = GET_SYSTEM(ProjectInfo);
        if (project_info == nullptr || project_info->GetProjectRoot().empty())
        {
            LOG_ERROR(ZScripting,
                      "TypeScriptComponent: ProjectInfo unavailable while binding '{}'",
                      asset->m_SourceRelPath.c_str());
            return false;
        }
        // m_CompiledRelPath is forward-slashed, so operator/ does the
        // right thing across platforms.
        abs_js_path = project_info->GetProjectRoot() / std::filesystem::path(asset->m_CompiledRelPath.c_str());
    }

    auto sm = GET_SYSTEM(ScriptingManager);
    if (sm == nullptr)
    {
        LOG_ERROR(ZScripting,
                  "TypeScriptComponent: ScriptingManager unavailable while binding '{}'",
                  asset->m_SourceRelPath.c_str());
        return false;
    }
    std::string mod = sm->PathToModuleId(abs_js_path);
    if (mod.empty())
    {
        LOG_ERROR(ZScripting,
                  "TypeScriptComponent: failed to derive module id from compiled path '{}' "
                  "(js root='{}'); is the .js still under <project>/Intermediate/Scripts/?",
                  asset->m_CompiledRelPath.c_str(),
                  sm->GetJsRoot().generic_string().c_str());
        return false;
    }
    m_ModuleId = std::move(mod);

    // Class-name selection (see header comment, "Class selection"):
    //   1. explicit override on the component
    //   2. ScriptAsset's parsed default
    //   3. give up
    if (!m_ClassName.empty())
    {
        resolved_class_name.assign(m_ClassName.c_str(), m_ClassName.size());
    }
    else if (!asset->m_DefaultClassName.empty())
    {
        resolved_class_name.assign(asset->m_DefaultClassName.c_str(),
                                   asset->m_DefaultClassName.size());
    }
    else
    {
        LOG_ERROR(ZScripting,
                  "TypeScriptComponent: script '{}' has no exported Behaviour class "
                  "and no override on the component -- nothing to instantiate",
                  asset->m_SourceRelPath.c_str());
        return false;
    }
    return true;
}

bool TypeScriptComponent::InvokeMethod(const char* method_name)
{
    if (m_JsInstance == nullptr || method_name == nullptr || method_name[0] == '\0')
    {
        return false;
    }

    auto* sm = GET_SYSTEM(ScriptingManager);
    if (sm == nullptr)
    {
        return false;
    }

    auto ref = static_cast<pesapi_value_ref>(m_JsInstance);
    return sm->InvokeInstanceMethod(ref, method_name);
}

bool TypeScriptComponent::InvokeMethodBool(const char* method_name, bool bool_arg)
{
    if (m_JsInstance == nullptr || method_name == nullptr || method_name[0] == '\0')
    {
        return false;
    }

    auto* sm = GET_SYSTEM(ScriptingManager);
    if (sm == nullptr)
    {
        return false;
    }

    auto ref = static_cast<pesapi_value_ref>(m_JsInstance);
    return sm->InvokeInstanceMethodBool(ref, method_name, bool_arg);
}

bool TypeScriptComponent::InvokeMethodWithOther(const char* method_name, GameObject* other)
{
    if (m_JsInstance == nullptr || method_name == nullptr || method_name[0] == '\0')
    {
        return false;
    }

    auto* sm = GET_SYSTEM(ScriptingManager);
    if (sm == nullptr)
    {
        return false;
    }

    auto ref = static_cast<pesapi_value_ref>(m_JsInstance);
    return sm->InvokeInstanceMethodGameObject(ref, method_name, other);
}

bool TypeScriptComponent::BindAndAwake()
{
    // Idempotent: if we already have a live instance, tear it down first.
    // This makes Set{ScriptGuid,ClassName} and the future hot-reload path
    // (P6) trivially safe to call repeatedly.
    if (m_JsInstance != nullptr)
        TearDown();

    auto sm = GET_SYSTEM(ScriptingManager);
    if (sm == nullptr)
    {
        LOG_ERROR(ZScripting,
                  "TypeScriptComponent::BindAndAwake: ScriptingManager not initialised");
        return false;
    }

    // Helper to subscribe (idempotently) to module-reload notifications.
    // Used both on success (so subsequent .ts saves rebuild this instance)
    // AND on certain "transient" failures (so the component auto-retries
    // its bind once tsc has emitted the .js / first-load completes).
    // The callback is the same OnModuleReloaded path either way -- it
    // already handles both "rebuild a live instance" and "wake up an
    // unbound component" cases via BindAndAwake's TearDown-then-build
    // semantics.
    auto subscribe_for_retry = [this, &sm]() {
        if (m_ReloadObserverToken == 0)
        {
            m_ReloadObserverToken = sm->AddModuleReloadObserver(
                [this](const std::string& reloaded_module_id) {
                    this->OnModuleReloaded(reloaded_module_id);
                });
        }
    };

    std::string class_name;
    if (!ResolveScript(class_name))
    {
        // ResolveScript failed because the registry says "no compiled
        // output yet" or similar transient state. Subscribe so we can
        // retry when tsc emits the .js (the editor's hot-reload bridge
        // calls NotifyModuleReloaded after every successful first-load).
        // We can't filter by module_id yet (we don't have one), so the
        // observer accepts any reload and OnModuleReloaded re-runs
        // ResolveScript itself; it will either succeed and bind, or
        // bail again and stay subscribed for the next attempt.
        if (!m_ScriptGuid.empty())
            subscribe_for_retry();
        return false;
    }

    if (!sm->IsModuleLoaded(m_ModuleId) && !sm->LoadModule(m_ModuleId))
    {
        // Module exists in the registry (m_CompiledRelPath is set) but
        // ScriptEnv couldn't load it -- could be a tsc emit-in-progress
        // race, or a JS syntax error. Either way it's worth subscribing
        // so the next successful (Re)LoadModule wakes us up.
        // LoadModule already logged the failure; don't double-log.
        subscribe_for_retry();
        return false;
    }

    pesapi_value_ref instance = sm->CreateInstance(m_ModuleId, class_name);
    if (instance == nullptr)
    {
        // CreateInstance already logged. Subscribe for retry on next
        // reload (typical cause: stale exports cache after a partial
        // edit; the next save will fix it).
        subscribe_for_retry();
        return false;
    }
    m_JsInstance = instance;

    // Register the UMG event dispatch target when this is the UI logic script.
    if (class_name == "CaptureUI")
    {
        s_CaptureUIInstance = instance;
    }

    // Phase-7: push Inspector-authored field overrides onto the fresh
    // instance BEFORE OnAwake fires. This is the single point where
    // serialised data crosses C++ -> JS, and putting it here means:
    //   - First-time bind (postLoadResource after scene load) sees the
    //     overrides that were just deserialised from disk.
    //   - Hot-reload rebuild (P6) re-applies the same overrides, so the
    //     user doesn't lose their tweaks every time they save a .ts.
    //   - User edits in the Inspector go through LiveSetField which both
    //     updates m_SerializedFields and pushes to JS, so they survive
    //     a subsequent reload via this exact code path.
    ApplySerializedFields();

    // Engine context, also before OnAwake: a behaviour's OnAwake is the first
    // thing that legitimately wants `this.gameObject`. The JS instance is a
    // plain object (created by __zNewInstance), so the host objects are
    // published as ordinary properties rather than through a native `this`.
    //
    // The published static types are deliberate: GameObject / Transform /
    // TypeScriptComponent are the bound classes, so the script sees exactly the
    // members zengine.d.ts declares. Publishing a `Component*` here instead
    // would compile in TS but hide every Transform method at runtime.
    GameObject* host = GetParentObject();
    sm->SetInstanceObject(instance, ZBehaviourScript::kGameObject, host);
    sm->SetInstanceObject(instance, ZBehaviourScript::kTransform,
                          host != nullptr ? host->GetTransform() : nullptr);
    sm->SetInstanceObject(instance, ZBehaviourScript::kComponent, this);

    // Lifecycle dispatch -- mirrors Unity's ordering. Both methods are
    // optional on the JS side (InvokeInstanceMethod no-ops if the property
    // isn't a function), so user scripts can implement only what they need.
    sm->InvokeInstanceMethod(instance, "OnAwake");
    m_AwakeCalled = true;

    // Unity 的顺序是 Awake -> OnEnable -> Start。这里显式把上一次的状态归零
    // 再重算，于是"绑上时就开着"的对象在这一刻收到 OnEnable；而"绑上时是关
    // 着的"不会收到，等 SetActive(true) 时才收。
    //
    // 归零这一步不能省：热重载走的是 TearDown + BindAndAwake，而 TearDown
    // 已经把状态记成 false 了 —— 但失败重试那条路（模块没编译好）进过
    // RefreshEnabledState，状态可能是 true。不归零就会静默吞掉这次 OnEnable。
    m_LastEnabledAndActive = false;
    RefreshEnabledState();

    sm->InvokeInstanceMethod(instance, "OnStart");
    m_StartCalled = true;

    // Phase-6: subscribe to hot-reload events for *any* module so we can
    // filter by module_id when notified. Subscribing AFTER OnAwake/OnStart
    // succeeded means a re-entrant reload during construction can't fire
    // before we're ready. The token is dropped in TearDown.
    subscribe_for_retry();

    LOG_INFO(ZScripting,
             "TypeScriptComponent bound: module='{}' class='{}' (guid={})",
             m_ModuleId,
             class_name,
             m_ScriptGuid.c_str());
    return true;
}

void TypeScriptComponent::TearDown()
{
    auto sm = GET_SYSTEM(ScriptingManager);

    // Drop the observer first - if we got here from the observer itself
    // (TearDown invoked from OnModuleReloaded -> BindAndAwake's prelude),
    // we want the new bind to register a fresh subscription rather than
    // walk an entry that's about to fire its destructor.
    if (sm && m_ReloadObserverToken != 0)
    {
        sm->RemoveModuleReloadObserver(m_ReloadObserverToken);
        m_ReloadObserverToken = 0;
    }

    if (m_JsInstance == nullptr)
        return;

    // 协程生成器必须先于实例释放：它们是从实例上的方法返回的，实例一没，
    // 再 next() 就没有 `this` 了。Behaviour 的 StopAll 走的是
    // EndScriptCoroutine，那里的 sm 判空语义和这里一致。
    for (void* generator : m_CoroutineGenerators)
    {
        if (generator != nullptr && sm != nullptr)
        {
            sm->ReleaseCoroutineValue(static_cast<pesapi_value_ref>(generator));
        }
    }
    m_CoroutineGenerators.clear();

    // 谓词同理：TearDown 之后组件可能再也不被 Start，没人会来收它们。
    for (void* predicate : m_CoroutinePredicates)
    {
        if (predicate != nullptr && sm != nullptr)
        {
            sm->ReleaseCoroutineValue(static_cast<pesapi_value_ref>(predicate));
        }
    }
    m_CoroutinePredicates.clear();

    auto ref = static_cast<pesapi_value_ref>(m_JsInstance);

    // Unity 的顺序是 OnDisable -> OnDestroy。销毁中的对象在脚本看来"已经不
    // -enabled 了"，所以任何在 OnDisable 里做的清理（注销事件、还回对象池）
    // 都发生在还能安全访问 this 的最后时刻。
    if (sm && m_AwakeCalled && m_LastEnabledAndActive)
    {
        m_LastEnabledAndActive = false;
        sm->InvokeInstanceMethod(ref, "OnDisable");
    }
    m_LastEnabledAndActive = false;

    // Only fire OnDestroy if we actually got past OnAwake. Mirrors Unity's
    // contract -- OnDestroy is paired with OnAwake, not with construction.
    if (sm && m_AwakeCalled)
        sm->InvokeInstanceMethod(ref, "OnDestroy");

    if (sm)
        sm->DestroyInstance(ref);

    if (s_CaptureUIInstance == ref)
    {
        s_CaptureUIInstance = nullptr;
    }
    m_JsInstance = nullptr;
    m_AwakeCalled = false;
    m_StartCalled = false;
}

void TypeScriptComponent::OnModuleReloaded(const std::string& reloaded_module_id)
{
    // Two distinct entry conditions land here:
    //
    //   (A) We have a live binding for this exact module. Filter strictly
    //       by m_ModuleId so unrelated reloads are basically free.
    //
    //   (B) We're an unbound component that subscribed from BindAndAwake's
    //       failure path while waiting for tsc to emit the .js. In that
    //       case m_ModuleId is either empty (ResolveScript bailed before
    //       it could be set) or stale (set on a prior attempt that then
    //       got TornDown). We can't filter accurately, so any reload is
    //       a "maybe my time has come" hint -- try ResolveScript via
    //       BindAndAwake and let it decide.
    //
    // Discriminator: HasLiveInstance(). Bound -> path (A). Unbound -> (B).
    if (m_JsInstance != nullptr)
    {
        if (reloaded_module_id != m_ModuleId)
            return;
    }
    else
    {
        if (m_ScriptGuid.empty())
            return;  // not waiting on anything; avoid log spam
    }

    LOG_INFO(ZScripting,
             "TypeScriptComponent hot-reload: module='{}' class='{}' (guid={})",
             reloaded_module_id,
             m_ClassName.empty() ? "<default>" : std::string(m_ClassName.c_str()),
             m_ScriptGuid.c_str());

    // Tear down + rebuild. Per the design doc, reload is intentionally
    // STATELESS: we drop the JS instance, OnDestroy fires, and the new
    // OnAwake/OnStart run on a fresh object. Users who need cross-reload
    // state should externalise it (e.g. into a C++ component field).
    //
    // BindAndAwake() already calls TearDown() internally if m_JsInstance
    // is non-null, so this single call covers both paths.
    BindAndAwake();
}

// =============================================================================
// Phase-7: serialised field overrides
// =============================================================================
//
// Storage invariant: m_SerializedFields has even length; even indices hold
// keys, odd indices hold values. Helpers below preserve this; nothing else
// in the class touches the vector directly.

size_t TypeScriptComponent::FindSerializedFieldIndex(const eastl::string& key) const
{
    // Linear scan: the override map is expected to hold a handful of
    // entries per component (think Unity's Inspector with ~5-10 visible
    // fields), so a hash table would be overkill and would just bloat
    // the serialised footprint.
    for (size_t i = 0; i + 1 < m_SerializedFields.size(); i += 2)
    {
        if (m_SerializedFields[i] == key)
            return i;
    }
    return SIZE_MAX;
}

eastl::string TypeScriptComponent::GetSerializedField(const eastl::string& key) const
{
    const size_t idx = FindSerializedFieldIndex(key);
    if (idx == SIZE_MAX)
        return eastl::string {};
    return m_SerializedFields[idx + 1];
}

void TypeScriptComponent::SetSerializedField(const eastl::string& key, const eastl::string& value)
{
    const size_t idx = FindSerializedFieldIndex(key);
    if (idx != SIZE_MAX)
    {
        m_SerializedFields[idx + 1] = value;
        return;
    }
    m_SerializedFields.push_back(key);
    m_SerializedFields.push_back(value);
}

void TypeScriptComponent::RemoveSerializedField(const eastl::string& key)
{
    const size_t idx = FindSerializedFieldIndex(key);
    if (idx == SIZE_MAX)
        return;
    // erase the (key, value) pair as a contiguous range
    m_SerializedFields.erase(m_SerializedFields.begin() + idx,
                             m_SerializedFields.begin() + idx + 2);
}

size_t TypeScriptComponent::GetSerializedFieldCount() const
{
    // Pair-count: vector size is always even by invariant.
    return m_SerializedFields.size() / 2;
}

void TypeScriptComponent::ApplySerializedFields()
{
    if (m_JsInstance == nullptr)
        return;
    if (m_SerializedFields.empty())
        return;

    auto sm = GET_SYSTEM(ScriptingManager);
    if (sm == nullptr)
        return;

    auto ref = static_cast<pesapi_value_ref>(m_JsInstance);

    // Each field is pushed individually rather than as a batch object so
    // a single bad value (e.g. unparseable number) doesn't poison the
    // rest. ScriptingManager logs at WARN on individual failures.
    for (size_t i = 0; i + 1 < m_SerializedFields.size(); i += 2)
    {
        const eastl::string& key = m_SerializedFields[i];
        const eastl::string& value = m_SerializedFields[i + 1];
        sm->ApplyInstanceField(ref,
                               std::string(key.c_str(), key.size()),
                               std::string(value.c_str(), value.size()));
    }
}

bool TypeScriptComponent::LiveSetField(const eastl::string& key, const eastl::string& value)
{
    // Always update the persisted map so a save right now captures the
    // edit even if the live push fails (e.g. instance got torn down a
    // microsecond ago).
    SetSerializedField(key, value);

    if (m_JsInstance == nullptr)
        return false;

    auto sm = GET_SYSTEM(ScriptingManager);
    if (sm == nullptr)
        return false;

    return sm->ApplyInstanceField(static_cast<pesapi_value_ref>(m_JsInstance),
                                  std::string(key.c_str(), key.size()),
                                  std::string(value.c_str(), value.size()));
}

std::vector<std::tuple<std::string, std::string, std::string>>
TypeScriptComponent::EnumerateLiveFields() const
{
    std::vector<std::tuple<std::string, std::string, std::string>> out;
    if (m_JsInstance == nullptr)
        return out;

    auto sm = GET_SYSTEM(ScriptingManager);
    if (sm == nullptr)
        return out;

    return sm->EnumerateInstanceFields(static_cast<pesapi_value_ref>(m_JsInstance));
}

// --- Unity's Invoke family --------------------------------------------------
//
// Pure forwarding: `Behaviour` owns the state and the delivery hook, and is
// also the base of AIControllerComponent / RenderCamera. The ZFUNCTIONs live
// here because `Behaviour` cannot be published as a script class -- see the
// note in Behaviour.h. ScriptEnv's `Behaviour.prototype` shim routes
// `this.Invoke(...)` back to these.

void TypeScriptComponent::Invoke(const eastl::string& methodName, float time)
{
    Behaviour::Invoke(methodName, time);
}

void TypeScriptComponent::InvokeRepeating(const eastl::string& methodName, float time, float repeatRate)
{
    Behaviour::InvokeRepeating(methodName, time, repeatRate);
}

void TypeScriptComponent::CancelInvoke(const eastl::string& methodName)
{
    Behaviour::CancelInvoke(methodName);
}

void TypeScriptComponent::CancelAllInvokes()
{
    Behaviour::CancelAllInvokes();
}

bool TypeScriptComponent::IsInvoking(const eastl::string& methodName)
{
    return Behaviour::IsInvoking(methodName);
}

uint64_t TypeScriptComponent::StartCoroutine(const eastl::string& methodName)
{
    return Behaviour::StartCoroutine(methodName);
}

void TypeScriptComponent::StopCoroutine(const eastl::string& methodName)
{
    Behaviour::StopCoroutine(methodName);
}

void TypeScriptComponent::StopAllCoroutines()
{
    Behaviour::StopAllCoroutines();
}

bool TypeScriptComponent::IsCoroutineRunning(const eastl::string& methodName)
{
    return Behaviour::IsCoroutineRunning(methodName);
}

// --- Script-coroutine bridge -------------------------------------------------
//
// The generator is a JS value, so it lives here rather than on Behaviour: the
// base class only ever sees the small integer index into
// m_CoroutineGenerators. Two consequences worth spelling out:
//
//   * `script_id` is index+1, never an index. 0 means "nothing" up in
//     Behaviour, so handing out 0 would make a real generator look absent.
//   * Released slots are nulled, not erased. Erasing would shift every later
//     id down by one, so a coroutine started before the erase would resume a
//     different body -- a misbehaviour that only shows up with two routines
//     in flight, which is exactly when it is hardest to read.

bool TypeScriptComponent::StartScriptCoroutine(const char* method_name, uint64_t& out_script_id)
{
    if (m_JsInstance == nullptr || method_name == nullptr || method_name[0] == '\0')
    {
        return false;
    }

    auto* sm = GET_SYSTEM(ScriptingManager);
    if (sm == nullptr)
    {
        return false;
    }

    auto generator = sm->InvokeInstanceMethodReturning(static_cast<pesapi_value_ref>(m_JsInstance),
                                                       method_name);
    if (generator == nullptr)
    {
        return false;
    }

    m_CoroutineGenerators.push_back(generator);
    m_CoroutinePredicates.push_back(nullptr);
    out_script_id = static_cast<uint64_t>(m_CoroutineGenerators.size());
    return true;
}

void TypeScriptComponent::SetCoroutinePredicate(uint64_t script_id, void* predicate_ref)
{
    if (script_id == 0 || script_id > m_CoroutinePredicates.size())
    {
        // 槽位不存在（协程已经结束）却还拿到了一个谓词 —— 直接放掉，别让它
        // 挂到下一次复用的槽位上。
        if (predicate_ref != nullptr)
        {
            if (auto* sm = GET_SYSTEM(ScriptingManager))
            {
                sm->ReleaseCoroutineValue(static_cast<pesapi_value_ref>(predicate_ref));
            }
        }
        return;
    }

    auto& slot = m_CoroutinePredicates[static_cast<size_t>(script_id - 1)];
    if (slot != nullptr && slot != predicate_ref)
    {
        if (auto* sm = GET_SYSTEM(ScriptingManager))
        {
            sm->ReleaseCoroutineValue(static_cast<pesapi_value_ref>(slot));
        }
    }
    slot = predicate_ref;
}

bool TypeScriptComponent::StepScriptCoroutine(uint64_t script_id, ScriptYield& out)
{
    if (script_id == 0 || script_id > m_CoroutineGenerators.size())
    {
        return false;
    }

    void* generator = m_CoroutineGenerators[static_cast<size_t>(script_id - 1)];
    if (generator == nullptr)
    {
        return false;
    }

    auto* sm = GET_SYSTEM(ScriptingManager);
    if (sm == nullptr)
    {
        return false;
    }

    if (!sm->GeneratorNext(static_cast<pesapi_value_ref>(generator), out))
    {
        return false;
    }

    // WaitUntil / WaitWhile 带出来的强引用在这里转手。不管这次 yield 带不带
    // 谓词都要走一次：循环体里上一轮的谓词必须被放掉。
    if (out.kind == ScriptYieldKind::kUntil || out.kind == ScriptYieldKind::kWhile)
    {
        SetCoroutinePredicate(script_id, out.predicate);
    }
    else
    {
        SetCoroutinePredicate(script_id, nullptr);
    }
    out.predicate = nullptr;  // 所有权已经转给槽位了
    return true;
}

bool TypeScriptComponent::EvalScriptPredicate(uint64_t predicate_id, bool& out_value)
{
    out_value = false;
    if (predicate_id == 0 || predicate_id > m_CoroutinePredicates.size())
    {
        return false;
    }

    void* predicate = m_CoroutinePredicates[static_cast<size_t>(predicate_id - 1)];
    if (predicate == nullptr)
    {
        return false;
    }

    auto* sm = GET_SYSTEM(ScriptingManager);
    if (sm == nullptr || sm->GetEnv() == nullptr)
    {
        return false;
    }
    return sm->GetEnv()->CallPredicate(static_cast<pesapi_value_ref>(predicate), out_value);
}

void TypeScriptComponent::EndScriptCoroutine(uint64_t script_id)
{
    if (script_id == 0 || script_id > m_CoroutineGenerators.size())
    {
        return;
    }

    auto& slot = m_CoroutineGenerators[static_cast<size_t>(script_id - 1)];
    if (slot == nullptr)
    {
        return;  // 已经释放过（Stop 之后再 Prune 是正常序列）。
    }

    if (auto* sm = GET_SYSTEM(ScriptingManager))
    {
        sm->ReleaseCoroutineValue(static_cast<pesapi_value_ref>(slot));
    }
    slot = nullptr;

    // 谓词与生成器同一生命周期：协程没了，它的谓词也该放。
    SetCoroutinePredicate(script_id, nullptr);
}
