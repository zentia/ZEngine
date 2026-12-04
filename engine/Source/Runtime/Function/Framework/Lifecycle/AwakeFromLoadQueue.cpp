#include "Runtime/Function/Framework/Lifecycle/AwakeFromLoadQueue.h"

void AwakeFromLoadQueue::Add(void* user, InvokeFn invoke, int queue_index,
                             IsAliveFn is_alive)
{
    if (user == nullptr || invoke == nullptr)
    {
        return;
    }
    if (queue_index < 0 || queue_index >= kMaxQueues)
    {
        queue_index = kComponentQueue;
    }
    m_Queues[queue_index].push_back(Item {user, invoke, is_alive});
}

void AwakeFromLoadQueue::DispatchAll(AwakeFromLoadMode mode)
{
    // Unity: AwakeFromLoadAllQueues() walks the queues in order.  ZEngine adds
    // the phase-major loop so OnEnable/Start observe the same queue ordering as
    // Awake, and so no component's OnEnable runs before another component's
    // Awake (a classic source of "works in editor, breaks on load" bugs).
    for (int phase = 0; phase < static_cast<int>(LifecyclePhase::kCount); ++phase)
    {
        const LifecyclePhase current_phase = static_cast<LifecyclePhase>(phase);
        for (int queue_index = 0; queue_index < kMaxQueues; ++queue_index)
        {
            for (Item& item : m_Queues[queue_index])
            {
                // Unity: an earlier Awake/OnEnable may have destroyed this
                // object.  Skip stale items instead of calling into freed memory.
                if (item.is_alive != nullptr && !item.is_alive(item.user))
                {
                    continue;
                }
                item.invoke(item.user, current_phase, mode);
            }
        }
    }
}

void AwakeFromLoadQueue::Clear()
{
    for (int queue_index = 0; queue_index < kMaxQueues; ++queue_index)
    {
        m_Queues[queue_index].clear();
    }
}
