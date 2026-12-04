#pragma once

#include <EASTL/string.h>

#include <cstdint>

class Type;

/// Unity-style typed message identifier.
///
/// Mirrors Runtime/BaseClasses/MessageIdentifier.h from the Unity source tree
/// (2022.3.5f1): each engine-internal notification is a global constant with a
/// stable id, an optional script-facing parameter type, and an optimization
/// bitmask.  GameObjects will use the mask to skip broadcasts nobody listens to.
///
/// ZEngine's string-based GameObject::SendMessage / BroadcastMessage /
/// SendMessageUpwards stays as-is for the script layer -- Unity keeps both
/// mechanisms too.  This channel serves engine-internal, high-frequency
/// notifications where a string lookup per dispatch is wasteful.
///
/// Like Unity, identifiers must be declared as global constants so they are
/// registered before engine initialization.
class MessageIdentifier
{
public:
    enum Options : uint32_t
    {
        kDontSendToScripts         = 0,
        kSendToScripts             = 1u << 0,
        kDontSendToDisabled        = 1u << 2,
        kEnableMessageOptimization = 1u << 3,
    };

    using OptimizedMessageMask = uint32_t;
    enum { kMaxOptimizedMessages = 32 };

    MessageIdentifier(const char* name,
                      Options options,
                      const Type* parameter_type = nullptr,
                      const char* script_parameter_name = nullptr);

    const char*     GetName() const { return m_Name.c_str(); }
    const char*     GetScriptParameterName() const { return m_ScriptParameterName.c_str(); }
    const Type*     GetParameterType() const { return m_ParameterType; }
    uint32_t        GetOptions() const { return m_Options; }
    int             GetMessageId() const { return m_MessageId; }

    /// Zero when the message is not optimized or the 32 optimized slots are
    /// exhausted.  Callers must only read this when the optimization option is set.
    OptimizedMessageMask GetOptimizedMask() const { return m_OptimizedMask; }

    static int                     GetRegisteredCount();
    static const MessageIdentifier* FindByName(const char* name);
    static const MessageIdentifier* FindById(int id);

private:
    eastl::string        m_Name;
    eastl::string        m_ScriptParameterName;
    const Type*          m_ParameterType {nullptr};
    uint32_t             m_Options {0};
    int                  m_MessageId {-1};
    OptimizedMessageMask m_OptimizedMask {0};
};

/// Use in a header next to the message declaration:
///   ZENGINE_DECLARE_MESSAGE_IDENTIFIER(kDidAddComponent);
#define ZENGINE_DECLARE_MESSAGE_IDENTIFIER(name_) extern const MessageIdentifier name_

/// Use in exactly one .cpp:
///   ZENGINE_DEFINE_MESSAGE_IDENTIFIER(kDidAddComponent, "DidAddComponent",
///                                    MessageIdentifier::kDontSendToScripts);
#define ZENGINE_DEFINE_MESSAGE_IDENTIFIER(var_, ...) \
    const MessageIdentifier var_(__VA_ARGS__)
