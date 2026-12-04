#pragma once

/// Tracks the *composite* enabled state (activeInHierarchy && component.enabled)
/// and de-duplicates OnEnable / OnDisable notifications.
///
/// Unity fires OnEnable/OnDisable on every composite-state change, but ZEngine
/// has two independent sources that can ask for OnEnable on a freshly loaded
/// scene: the Phase 2 AwakeFromLoadQueue, and GameObject::NotifyActiveChanged.
/// Without a shared state bit a component would receive OnEnable twice on load
/// -- exactly the kind of bug that only shows up after a cooked build.
///
/// Header-only and engine-type-free so it can be unit-tested standalone.
class LifecycleEnabledState
{
public:
    /// Returns true only when the composite state actually changed.
    /// `out_enabled` is the new state (true -> fire OnEnable, false -> OnDisable).
    bool Notify(bool enabled, bool& out_enabled)
    {
        if (enabled == m_Notified)
        {
            return false;
        }
        m_Notified  = enabled;
        out_enabled = enabled;
        return true;
    }

    bool IsNotified() const { return m_Notified; }

    /// Used when an object is destroyed: forget the state so a re-created
    /// component starts from a clean slate.
    void Reset() { m_Notified = false; }

private:
    bool m_Notified {false};
};
