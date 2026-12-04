#pragma once

/// Unity: MonoBehaviour::Start() runs exactly once, just before the first
/// Update, and only while the component is active+enabled.  A component that is
/// disabled at load keeps its Start pending until it becomes active.
///
/// Phase 2's AwakeFromLoadQueue invoked Start() directly in its third pass;
/// that is too early.  This gate separates "queued at load" (MarkPending) from
/// "invoked on first eligible frame" (TryInvoke).  Header-only and
/// engine-type-free so it can be unit-tested standalone.
class StartGate
{
public:
    /// Called by the load queue's kStart pass.  Does NOT invoke Start().
    void MarkPending() { m_Pending = true; }

    bool IsPending() const { return m_Pending; }
    bool IsCalled() const { return m_Called; }

    /// Called every frame by GameObject::Tick.  Returns true exactly once,
    /// when the component is pending and its composite enabled state is true.
    bool TryInvoke(bool composite_enabled)
    {
        if (!m_Pending || m_Called || !composite_enabled)
        {
            return false;
        }
        m_Pending = false;
        m_Called  = true;
        return true;
    }

    /// Used when an object is destroyed / re-created.
    void Reset()
    {
        m_Pending = false;
        m_Called  = false;
    }

private:
    bool m_Pending {false};
    bool m_Called  {false};
};
