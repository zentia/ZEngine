#pragma once

#include <cstdint>
#include <vector>

/// Mirrors Unity's Runtime/BaseClasses/BaseObject.h AwakeFromLoadMode
/// (kDefaultAwakeFromLoad == 0).  ZEngine only needs the two modes that affect
/// component lifecycle today; the editor-only flags are omitted.
enum class AwakeFromLoadMode : uint8_t
{
    kDefault     = 0,
    kInstantiate = 1,
};

/// Unity runs Awake/OnEnable/Start as three global passes; within each pass the
/// AwakeFromLoadQueue orders objects by queue index.  ZEngine's queue keeps both
/// axes: DispatchAll() loops phase-major, queue-minor.
enum class LifecyclePhase : uint8_t
{
    kAwake = 0,
    kOnEnable,
    kStart,
    kCount,
};

/// Mirrors Unity's Runtime/Serialize/AwakeFromLoadQueue.h queue enum, reduced to
/// the queues ZEngine actually has component types for.  The ordering comments
/// there are the contract: Rigidbody before Collider, MeshFilter before
/// ParticleSystem, Animator last among physics/mesh, scripts always last.
enum AwakeQueueIndex
{
    kManagersQueue = 0,
    kTransformQueue,
    kRigidbodyQueue,
    kColliderQueue,
    kMeshFilterQueue,
    kParticleQueue,
    kAnimatorQueue,
    kComponentQueue,
    kScriptedObjectQueue,
    kMaxQueues,
};

/// Unity: class AwakeFromLoadQueue (AwakeFromLoadQueue.h).
///
/// Deliberately engine-type-free: items are (void*, function pointer) pairs so
/// this file can be compiled and tested standalone and does not depend on
/// Object / Component / Type.  Component supplies a static thunk that forwards
/// to its virtual lifecycle hooks.
class AwakeFromLoadQueue
{
public:
    using InvokeFn  = void (*)(void* user, LifecyclePhase phase, AwakeFromLoadMode mode);
    /// Optional liveness probe.  Unity allows destroying an object from inside
    /// Awake / OnEnable (GameObject.cpp:514), so a queued item can be stale by
    /// the time its turn comes.  A null probe means "always alive" (legacy items).
    using IsAliveFn = bool (*)(void* user);

    struct Item
    {
        void*      user;
        InvokeFn   invoke;
        IsAliveFn  is_alive;
    };

    /// queue_index is clamped into [0, kMaxQueues) so a component returning an
    /// out-of-range GetAwakeQueue() degrades to the default queue instead of
    /// indexing out of bounds.
    void Add(void* user, InvokeFn invoke, int queue_index,
             IsAliveFn is_alive = nullptr);

    /// Three global passes (Awake -> OnEnable -> Start), each in queue order.
    void DispatchAll(AwakeFromLoadMode mode);

    void Clear();

    size_t GetItemCount(int queue_index) const
    {
        if (queue_index < 0 || queue_index >= kMaxQueues)
        {
            return 0;
        }
        return m_Queues[queue_index].size();
    }

private:
    std::vector<Item> m_Queues[kMaxQueues];
};
