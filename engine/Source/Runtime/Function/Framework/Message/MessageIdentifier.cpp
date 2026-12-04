#include "Runtime/Function/Framework/Message/MessageIdentifier.h"

#include <EASTL/vector.h>

namespace
{
    /// Function-local static: global MessageIdentifier constants may be
    /// initialized from any translation unit, so the registry must be
    /// constructed on first use rather than relying on cross-TU init order.
    struct MessageRegistry
    {
        eastl::vector<const MessageIdentifier*> by_id;
        int next_optimized_bit {0};
    };

    MessageRegistry& GetMessageRegistry()
    {
        static MessageRegistry registry;
        return registry;
    }
}  // namespace

MessageIdentifier::MessageIdentifier(const char* name,
                                     Options options,
                                     const Type* parameter_type,
                                     const char* script_parameter_name)
    : m_Name(name != nullptr ? name : "")
    , m_ScriptParameterName(script_parameter_name != nullptr ? script_parameter_name : "")
    , m_ParameterType(parameter_type)
    , m_Options(static_cast<uint32_t>(options))
{
    MessageRegistry& registry = GetMessageRegistry();

    m_MessageId = static_cast<int>(registry.by_id.size());
    registry.by_id.push_back(this);

    // Unity reserves one bit per optimized message in a UInt32 mask held by
    // each GameObject.  Exhausting the 32 slots degrades to a plain broadcast
    // (mask 0) rather than failing to register.
    if ((m_Options & kEnableMessageOptimization) != 0 &&
        registry.next_optimized_bit < kMaxOptimizedMessages)
    {
        m_OptimizedMask = static_cast<OptimizedMessageMask>(1u << registry.next_optimized_bit);
        ++registry.next_optimized_bit;
    }
}

int MessageIdentifier::GetRegisteredCount()
{
    return static_cast<int>(GetMessageRegistry().by_id.size());
}

const MessageIdentifier* MessageIdentifier::FindByName(const char* name)
{
    if (name == nullptr)
    {
        return nullptr;
    }
    for (const MessageIdentifier* message : GetMessageRegistry().by_id)
    {
        if (message->m_Name.compare(name) == 0)
        {
            return message;
        }
    }
    return nullptr;
}

const MessageIdentifier* MessageIdentifier::FindById(int id)
{
    const eastl::vector<const MessageIdentifier*>& by_id = GetMessageRegistry().by_id;
    if (id < 0 || static_cast<size_t>(id) >= by_id.size())
    {
        return nullptr;
    }
    return by_id[static_cast<size_t>(id)];
}
