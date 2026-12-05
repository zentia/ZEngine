#pragma once

#include "Runtime/Core/Base/EngineSystem.h"
#include "Runtime/Function/Input/InputAction.h"
#include "Runtime/Function/Input/InputEnums.h"
#include "Runtime/Function/Input/InputMappingContext.h"
#include "Runtime/Function/Input/InputTriggers.h"
#include "Runtime/Function/Input/Touch.h"

#include <chrono>
#include <cmath>
#include <memory>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

// ============================================================
// EnhancedInputSystem — replaces the old InputSystem.
//
// Architecture (UE EnhancedInput-inspired):
//
//   Raw input (GLFW) → EnhancedInputSystem::OnKey/OnCursorPos/...
//     → Accumulate raw values per InputAction (via mapping contexts)
//     → Apply modifiers
//     → Evaluate triggers
//     → Fire bound delegates
//
// The system owns a priority stack of InputMappingContexts.
// Higher-priority contexts process input first and can consume
// actions (preventing lower-priority contexts from seeing them).
//
// No 3D dependencies: cursor-to-angle conversion is now the
// consumer's responsibility (CameraComponent applies its own
// sensitivity). The system only provides raw delta values.
// ============================================================
class EnhancedInputSystem : public IEngineSystem
{
public:
    std::string GetName() const override { return "EnhancedInputSystem"; }
    std::vector<std::type_index> GetDependencies() const override;
    SystemInitPhase GetInitPhase() const override { return SystemInitPhase::Platform; }

    bool Initialize() override;
    void Shutdown() override;
    void Tick();

    // ---- Frame-delta computation (pure, unit-tested) ---------------------
    //
    // Computes the clamped wall-clock delta for one frame. `last_time_s` is
    // the epoch-second stamp from the previous Tick (0.0 before the first),
    // `has_ticked` whether a Tick has already happened, and `now_s` the current
    // epoch-second reading. Returns the delta to feed the trigger evaluator,
    // clamped to [0, k_MaxFrameDeltaS] so a stall can't fast-forward a Hold
    // trigger, and 0 on the first frame / backwards-clock edge.
    //
    // Static + pure (no member access) so the smoke test can exercise the
    // exact logic Tick() uses without spinning up WindowSystem. Tick() passes
    // its own m_LastTickTimeS / m_HasTicked through here.
    static constexpr float k_MaxFrameDeltaS = 0.25f; // 250ms cap
    static inline float ComputeFrameDelta(double last_time_s, bool has_ticked, double now_s)
    {
        if (!has_ticked)
        {
            // First frame: report 0 so a long idle gap before the first tick
            // can't spike a Hold trigger.
            return 0.0f;
        }

        const double raw = now_s - last_time_s;
        if (raw < 0.0)
        {
            // Monotonic clock should never go backwards; treat a backwards edge
            // as a fresh frame rather than feeding a negative delta into Hold.
            return 0.0f;
        }
        const float delta = static_cast<float>(raw);
        return delta > k_MaxFrameDeltaS ? k_MaxFrameDeltaS : delta;
    }

    // ---- 帧末滚动 --------------------------------------------------------
    //
    // 把"这一帧收集到的"滚动成"上一帧的读数"，并清空收集器。由
    // Application::TickOneFrame 在每帧末尾（PollEvents 之前、无论本帧有没有
    // 推进逻辑）调用一次。
    //
    // 为什么不放在 Tick() 末尾 —— 那是最自然的写法，但**脚本读不到任何东西**：
    //
    //     Application::TickOneFrame
    //       └─ LogicalTick
    //            ├─ InputSystem::Tick → EnhancedInputSystem::Tick()   ← 清
    //            └─ WorldManager::Tick → 组件 Tick → 脚本 OnUpdate    ← 读
    //
    // 脚本在清之后才读，于是 GetKeyDown 恒为 false、GetMouseDelta 恒为 0。
    // 事件又是在帧末尾 PollEvents 才投递的，所以"Tick 开头清"也不行（会把上一
    // 帧末尾到达的事件直接丢掉）。唯一正确的时机是**脚本 tick 之后**，也就是
    // 这里。
    //
    // 于是每个"帧内量"都有两份：收集器（本帧累积）与 Prev（脚本/玩法层读到的
    // 上一帧的值）。
    void EndFrame();

    // ---- Raw input callbacks (registered with WindowSystem) ----
    void OnKey(int key, int scancode, int action, int mods);
    void OnCursorPos(double current_cursor_x, double current_cursor_y);
    void OnMouseButton(int button, int action, int mods);
    void OnScroll(double xoffset, double yoffset);

    /// 文本输入（WM_CHAR / 宿主的 IME 提交）。累积成本帧的 `inputString`。
    ///
    /// ⚠️ 与 `OnKey` 是**两条独立的路**：OnKey 给的是物理键（"A 键按下了"），
    /// 这里给的是"用户打出了一个什么字符"。德语键盘上 `Key.Y` 打出的是 'z'，
    /// 中文输入法提交时 OnKey 只有个回车 —— 想做输入框只能用这一条。
    /// 桌面由 WindowsWindow 的 WM_CHAR 分支推来（WindowSystem::OnChar）。
    void OnChar(unsigned int codepoint);

    // ---- Touch (mobile hosts) --------------------------------------------
    //
    // 移动端没有 GenericWindow，触摸由宿主（Android 的 AInputEvent / iOS 的
    // UITouch）经 WindowSystem::PushTouchEvent 推到这里。
    //
    // 映射策略：只有"第一根按下的手指"（primary）被翻译成鼠标语义
    // （光标位置 + 左键按下/抬起）。这样 UI 命中测试、按钮、相机拖拽全部复用
    // 现有的鼠标路径，移动端不需要任何改动就能点能拖。
    //
    // 其余手指只维护状态供查询（GetTouchPosition / GetTouchDelta），游戏层拿
    // 去做虚拟摇杆：把位移归一化后写进一个 InputAction 的 Axis2D，
    // InputSystem::SyncGameCommands() 会把它翻译成 forward/backward/left/right。
    void OnTouch(int pointer_id, int action, float x, float y);

    /// 当前按在屏幕上的手指数。
    int GetTouchCount() const { return static_cast<int>(m_Touches.size()); }

    /// 某根手指的当前位置。返回 false = 这根手指不在屏幕上。
    bool GetTouchPosition(int pointer_id, float& out_x, float& out_y) const;

    /// 某根手指从按下点起的位移（像素）—— 虚拟摇杆的摇杆量。
    bool GetTouchDelta(int pointer_id, float& out_dx, float& out_dy) const;

    /// 某根手指本帧的位移（像素，Tick 末尾清零）—— 转视角要的是这个。
    bool GetTouchFrameDelta(int pointer_id, float& out_dx, float& out_dy) const;

    // ---- Unity `Touch` 的元数据查询 ----------------------------------------
    //
    // ⚠️ 与上面那组"还在屏幕上的手指"查询分开，是因为 `Ended` / `Canceled`
    // 的手指**已经被移出 m_Touches** 了 —— 但 Unity 的 `Input.touches` 在抬起
    // 那一帧仍然要看得见它（否则"松手时把物体放下"写不出来）。所以抬起的手指
    // 会留一份快照到 `m_EndedThisFrame`，活到下一次 EndFrame()。

    /// 本帧"可枚举"的手指数 = 还按着的 + 本帧刚抬起/取消的。Unity 的
    /// `Input.touchCount`。与 `GetTouchCount()`（**只数还按着的**）不是一回事
    /// —— 后者是虚拟摇杆 / 相机那套内部逻辑用的，别混。
    int GetFrameTouchCount() const;

    /// 第 index 个"可枚举手指"的快照。先数还按着的（按 id 升序），再数本帧
    /// 结束的，保证同一根手指的索引在一帧内稳定。越界返回 false。
    bool GetTouchAt(int index, Touch& out_touch) const;

    /// 本帧是否有任意键（含鼠标键）按着。Unity 的 `Input.anyKey`。
    bool IsAnyKeyDown() const { return !m_PressedKeys.empty(); }

    /// 本帧是否有任意键刚按下。Unity 的 `Input.anyKeyDown`。
    ///
    /// ⚠️ 读的是 Prev 集合（见 EndFrame 的注释），与 `WasKeyPressedThisFrame`
    /// 同一时基。
    bool WasAnyKeyPressedThisFrame() const { return !m_PressedPrevFrame.empty(); }

    /// 本帧由文本输入累积出来的字符串（UTF-8）。Unity 的 `Input.inputString`。
    const std::string& GetInputString() const { return m_InputStringPrev; }

    /// 清掉本帧的轴累积（滚轮 / 光标位移 / 动作累积值）。Unity 的
    /// `Input.ResetInputAxes()`。
    ///
    /// ⚠️ 只清"累积器"，不动 `m_PressedKeys`：Unity 的语义是"把所有轴归零"，
    /// 不是"松开所有键"。用来在弹出菜单 / 切场景的那一帧丢掉残留的输入量，
    /// 否则相机会因为切场景那一帧的巨大 delta 猛甩一下。
    void ResetInputAxes();

    // ---- 虚拟摇杆 / 触摸视角（移动端）------------------------------------
    //
    // 键盘 WASD 把值写进 "Move" 的 Axis2D，鼠标 delta 写进 "Look"，
    // InputSystem::SyncGameCommands() 再把它们翻译成 GameCommand。移动端没有
    // 键盘鼠标，这条链路得在引擎里补上。
    //
    // 为什么必须是引擎内部写而不是游戏层注入：m_AccumulatedValues 在 Tick 的
    // 第一步就被 clear()，而 InputSystem::Tick() 紧接着就要读它 —— 游戏层的
    // Tick 排在后面，注入的值下一帧开头就被清掉了，永远读不到。
    //
    // 默认全关：摇杆的触发区域（左半屏？一个 UI 控件？）是玩法决策，不该由
    // 引擎硬编码。游戏层判断"这根手指按在摇杆上"之后调下面的 setter。

    void SetTouchStickEnabled(bool enabled) { m_TouchStickEnabled = enabled; }
    bool IsTouchStickEnabled() const { return m_TouchStickEnabled; }

    /// 指定哪根手指是摇杆（通常是"按在摇杆控件上"的那根）。-1 = 没有。
    void SetTouchStickPointer(int pointer_id) { m_TouchStickPointerId = pointer_id; }
    int  GetTouchStickPointer() const { return m_TouchStickPointerId; }

    /// 摇杆半径（像素）：手指偏离按下点这么多即满舵。0 = 屏幕短边的 1/4。
    void SetTouchStickRadius(float radius_pixels) { m_TouchStickRadiusPixels = radius_pixels; }
    float GetTouchStickRadius() const { return ResolveTouchStickRadius(); }

    /// Current visual state for a joystick overlay. Returns false when no
    /// stick finger is down. out_center is the press anchor, out_thumb the
    /// clamped knob centre, out_radius the full-deflection radius.
    bool GetTouchStickState(float& out_cx, float& out_cy,
                            float& out_thumb_x, float& out_thumb_y,
                            float& out_radius) const;

    /// 指定哪根手指用来转视角（本帧位移 → "Look"）。-1 = 没有。
    void SetTouchLookPointer(int pointer_id) { m_TouchLookPointerId = pointer_id; }
    int  GetTouchLookPointer() const { return m_TouchLookPointerId; }

    // ---- Mapping context stack (UE IEnhancedInputSubsystemInterface) ----

    // Add a mapping context at the given priority. If a context with the
    // same name already exists, this replaces it.
    void AddMappingContext(std::shared_ptr<InputMappingContext> context, int priority);

    // Remove a mapping context by name.
    void RemoveMappingContext(const std::string& name);

    // Remove all mapping contexts.
    void ClearMappingContexts();

    // ---- Action registration ----

    // Register an action so the system knows about it. Not strictly required
    // but useful for iteration / debugging.
    void RegisterAction(InputAction* action);

    // ---- Query helpers (for legacy migration) ----

    // Get the current value of a named action (if any context maps it).
    InputActionValue GetActionValue(const std::string& action_name) const;

    // Quick boolean check: is the action currently actuated?
    bool IsActionActive(const std::string& action_name) const;

    // ---- 按键状态查询（脚本 / 玩法层）------------------------------------
    //
    // 之前这一层只有"动作查询"（IsActionActive / GetActionValue），没有任何
    // 直接问"某个键现在是不是按着"的入口 —— m_PressedKeys 是 private，外部
    // 拿不到。于是脚本（以及任何不走 mapping context 的玩法代码）既读不到
    // 键盘，也读不到鼠标键。
    //
    // 三态是必须的，Unity 的 GetKey / GetKeyDown / GetKeyUp 就靠它区分：
    //   * IsKeyDown                —— 现在按着（持续）
    //   * WasKeyPressedThisFrame   —— 本帧刚按下（边沿）
    //   * WasKeyReleasedThisFrame  —— 本帧刚抬起（边沿）
    // 边沿集合在 Tick 末尾（Step 4）清空，所以一次按下只会在**一帧**里被读
    // 到。没这个区分，"跳一次"会变成"按住空格每帧都跳"。
    //
    // 键码用 KeyCodes::Key（GLFW 兼容值）。鼠标键也走这里：OnMouseButton 把
    // button 编成 MouseButton1 + button 塞进同一张 m_PressedKeys，所以下面的
    // 鼠标查询与键盘共用一套状态。
    /// 注意这两个"上一帧"的语义：输入事件在帧末尾 PollEvents 才投递，所以脚
    /// 本在帧 N 读到的，是帧 N-1 末尾到帧 N 开头之间发生的那次按下。比"实时"
    /// 晚一帧，这是事件投递时机决定的，不是延迟 bug。
    bool IsKeyDown(int key_code) const;
    bool WasKeyPressedThisFrame(int key_code) const;
    bool WasKeyReleasedThisFrame(int key_code) const;

    /// button 是 0-based：0 左键、1 右键、2 中键（GLFW 约定）。
    bool IsMouseButtonDown(int button) const;
    bool WasMouseButtonPressedThisFrame(int button) const;
    bool WasMouseButtonReleasedThisFrame(int button) const;

    /// 上一帧的滚轮量（见 EndFrame 的注释：帧内量在帧末才滚动成读数）。
    float GetScrollDeltaX() const { return m_ScrollPrevX; }
    float GetScrollDeltaY() const { return m_ScrollPrevY; }

    /// 上一帧的光标位移。与 `GetCursorDeltaX/Y` 的区别：后者是**收集器**（本
    /// 帧累积到现在的量），由 InputSystem::Tick 在调 Tick() 之前读走；给脚本
    /// 和玩法层读的是这个已经滚动过的值。
    double GetLastTickCursorDeltaX() const { return m_CursorDeltaPrevX; }
    double GetLastTickCursorDeltaY() const { return m_CursorDeltaPrevY; }

    /// 第 index 根手指的 pointer_id（按 id 升序，保证同一根手指的索引稳定）。
    /// 越界返回 -1。
    ///
    /// 为什么需要它：m_Touches 是 unordered_map，迭代顺序不确定，直接取"第 0
    /// 个元素"会在帧之间跳。脚本要遍历手指必须先拿到一个稳定的 id 列表。
    int GetTouchIdAt(int index) const;

    // Raw cursor position (for UI hit-testing, etc.)
    double GetCursorX() const { return m_CursorX; }
    double GetCursorY() const { return m_CursorY; }

    // Raw cursor delta in pixels (cleared each frame after Tick).
    double GetCursorDeltaX() const { return m_CursorDeltaX; }
    double GetCursorDeltaY() const { return m_CursorDeltaY; }

    // Focus mode (cursor locked/hidden for FPS camera control).
    // Kept for backward compatibility; new code should use a
    // mapping context for UI vs gameplay instead.
    bool IsFocusMode() const { return m_FocusMode; }
    void SetFocusMode(bool mode);

private:
    // Rebuild the internal lookup tables when the context stack changes.
    void RebuildMappingTable();

    /// 一根手指的状态。start_* 是按下点 —— 虚拟摇杆的圆心，位移都相对它算。
    struct TouchPoint
    {
        float x {0.0f};
        float y {0.0f};
        float start_x {0.0f};
        float start_y {0.0f};
        /// 本帧累积的位移（Tick 末尾清零）。"Look" 要的是帧内增量（与鼠标
        /// delta 同语义），而摇杆要的是相对按下点的累计位移 —— 两者不同。
        float frame_dx {0.0f};
        float frame_dy {0.0f};

        // ---- Unity `Touch` 需要的元数据 ----
        TouchPhase phase {TouchPhase::Began};
        int        tap_count {1};
        /// 不支持压力的设备恒 1.0f（Unity 的规定：`Touch.pressure` 在没有压力
        /// 数据时是 1，不是 0）。
        float      pressure {1.0f};
        /// 上一次收到这根手指事件的时间（steady_clock 秒）。`deltaTime` 是两次
        /// 事件之差，不是帧长 —— Unity 的 `Touch.deltaTime` 同理。
        double     last_event_time_s {0.0};
        float      delta_time_s {0.0f};
        bool       moved_this_frame {false};
    };

    /// 这一次按下算第几击。窗口内、且落点够近就在上一次的连击数上加一。
    /// 见 kDoubleTapSeconds / kDoubleTapSlopPx。
    int ResolveTapCount(int pointer_id, float x, float y, double now_s) const;

private:
    /// 由一份 TouchPoint 状态拼出给脚本的快照。static：不碰任何成员，单测可以
    /// 直接调。
    static Touch MakeTouch(int pointer_id, const TouchPoint& point);

    /// 把 primary 手指的位移当成鼠标光标移动累积进去。
    /// 与 OnCursorPos() 的区别：触摸的"按住拖"天然等价于桌面 focus mode 下的
    /// 鼠标拖拽，所以这里无条件累积，不看 m_FocusMode。
    void FeedCursorFromPrimaryTouch(float x, float y, bool reset_anchor);

    /// 把触摸摇杆 / 触摸视角写进 m_AccumulatedValues（Tick 内调用，见那组
    /// setter 的注释：这是唯一能写入的时机）。
    void ApplyTouchAxes();

    /// 摇杆半径：没显式给就是用屏幕短边的 1/4。
    float ResolveTouchStickRadius() const;

    /// 把一次"连续型指针输入"（鼠标移动 / 滚轮）按绑定写进 m_AccumulatedValues。
    /// 这类输入没有按下/抬起，所以不走 m_KeyToMappings（那张表靠 m_PressedKeys
    /// 查询），而是走 RebuildMappingTable() 填出来的伪键表。
    void ApplyPointerMapping(const FKeyMapping& mapping, const Vector2& raw_delta);

    // Apply modifiers from a key mapping to a value.
    InputActionValue ApplyModifiers(const FKeyMapping& mapping, const InputActionValue& value) const;

    // Get or create the default trigger for an action type.
    std::shared_ptr<InputTrigger> GetDefaultTrigger(InputAction* action);

    // ---- Raw input state ----
    std::unordered_set<int> m_PressedKeys;  // currently-held GLFW key codes

    // 本帧的按下 / 抬起边沿（收集器）。与 m_PressedKeys 的区别见上面那组查询
    // 的注释：这两个集合由 EndFrame() 滚动成 Prev 后清空，用来回答"本帧刚按下
    // 吗"。REPEAT（长按自动重复）不算按下边沿 —— 否则按住不放会每帧都触发一次
    // GetKeyDown。
    std::unordered_set<int> m_PressedThisFrame;
    std::unordered_set<int> m_ReleasedThisFrame;
    // 上一帧的边沿 —— 脚本 / 玩法层实际读到的那份。
    std::unordered_set<int> m_PressedPrevFrame;
    std::unordered_set<int> m_ReleasedPrevFrame;
    double m_CursorX = 0.0;
    double m_CursorY = 0.0;
    double m_CursorDeltaX = 0.0;
    double m_CursorDeltaY = 0.0;
    double m_LastCursorX = 0.0;
    double m_LastCursorY = 0.0;
    // 上一帧滚动出来的读数（见 GetLastTickCursorDelta* / GetScrollDelta*）。
    double m_CursorDeltaPrevX = 0.0;
    double m_CursorDeltaPrevY = 0.0;
    float  m_ScrollAccumX = 0.0f;
    float  m_ScrollAccumY = 0.0f;
    float  m_ScrollPrevX = 0.0f;
    float  m_ScrollPrevY = 0.0f;
    bool   m_FocusMode = false;
    bool   m_CursorInitialized = false;

    // ---- Touch state (mobile) ----
    // pointer_id -> 状态。pointer_id 由宿主分配，同一根手指的 down/move/up 一致。
    std::unordered_map<int, TouchPoint> m_Touches;
    int m_PrimaryTouchId {-1};  // 第一根按下的手指，被翻译成鼠标语义的那根

    // 本帧刚抬起 / 被取消的手指快照。Unity 的 `Input.touches` 在抬起那一帧仍
    // 要看得见它们（见 GetTouchAt 的注释），EndFrame() 清空。
    std::vector<std::pair<int, TouchPoint>> m_EndedThisFrame;

    // 双击判定：上一次"抬起"的时间与位置（按 pointer_id 记）。连击窗口内、
    // 且落点够近，下一次按下就把 tap_count 加一。
    std::unordered_map<int, double> m_LastTapTimeS;
    std::unordered_map<int, int>    m_LastTapCount;
    std::unordered_map<int, float>  m_LastTapX;
    std::unordered_map<int, float>  m_LastTapY;

    /// 双击窗口（秒）与落点容差（像素）。Unity 没有公开这两个数，取的是
    /// 移动端手感上常见的 300ms / 30px —— 写在具名常量里，方便调。
    static constexpr double kDoubleTapSeconds = 0.3;
    static constexpr float  kDoubleTapSlopPx  = 30.0f;

    /// 单调时钟秒数。与 ComputeFrameDelta 用的是同一个时钟。
    static double NowSeconds();

    // ---- 文本输入 ----
    // 本帧收集到的字符（UTF-8）与脚本实际读到的那份（EndFrame 滚动）。
    std::string m_InputStringAccum;
    std::string m_InputStringPrev;

    bool  m_TouchStickEnabled {false};
    int   m_TouchStickPointerId {-1};
    float m_TouchStickRadiusPixels {0.0f};
    int   m_TouchLookPointerId {-1};

    // ---- Mapping context stack ----
    std::vector<FMappingContextStackEntry> m_ContextStack;
    bool m_ContextDirty = true; // need RebuildMappingTable

    // ---- Rebuilt lookup tables ----
    // key_code -> list of FKeyMapping pointers (from all active contexts,
    // ordered by context priority).
    // 注意：下面三张表缓存的是 FKeyMapping 的裸指针，指向 context 自己的
    // m_Mappings。所以 AddMappingContext() 之后不要再对同一个 context 调
    // MapKey() —— vector 重分配会让这些指针全部悬空（且 m_ContextDirty 不会被
    // 置位，表不会重建）。想改绑定就先 Remove 再 Add。
    std::unordered_map<int, std::vector<FKeyMapping*>> m_KeyToMappings;
    // "mouse_move" and "mouse_scroll" are special pseudo-keys.
    //
    // 值必须引用 KeyCodes::MouseMoveXY / MouseScrollXY，不要在这里另写 -1 / -2：
    // -1 是 KeyCodes::Unknown（也就是 FKey::Invalid()），RebuildMappingTable()
    // 会把 code == Unknown 的绑定当成"没绑按键"直接 continue 掉。历史版本正是
    // 取了 -1 / -2，结果两张伪键表永远为空，鼠标移动与滚轮的映射从未生效。
    static constexpr int kKeyMouseMove   = KeyCodes::MouseMoveXY;
    static constexpr int kKeyMouseScroll = KeyCodes::MouseScrollXY;
    std::vector<FKeyMapping*> m_MouseMoveMappings;
    std::vector<FKeyMapping*> m_MouseScrollMappings;

    // ---- Action state ----
    // Per-action accumulated value this frame (before trigger eval).
    // Action name -> accumulated value.
    std::unordered_map<std::string, InputActionValue> m_AccumulatedValues;

    // ---- Frame timing ----
    // Anchor for the real wall-clock delta between successive Tick() calls.
    // Stores epoch-seconds from a monotonic steady_clock; 0.0 until the first
    // Tick(). m_HasTicked=false makes the first frame report 0 delta so a long
    // idle gap before the first tick can't spike a Hold trigger.
    double m_LastTickTimeS = 0.0;
    bool m_HasTicked = false;

    // Per-action trigger state (for default triggers).
    // Action name -> trigger instance.
    std::unordered_map<std::string, std::shared_ptr<InputTrigger>> m_DefaultTriggers;

    // Registered actions (for query/debug).
    std::vector<InputAction*> m_RegisteredActions;
};
