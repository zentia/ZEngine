#pragma once

#include "Runtime/Function/Framework/Message/MessageIdentifier.h"

/// Unity-side equivalents (Runtime/BaseClasses/GameObject.cpp):
///   DEFINE_MESSAGE_IDENTIFIER(kDidAddComponent,    ("OnDidAddComponent",    kDontSendToScripts, TypeOf<Component>()));
///   DEFINE_MESSAGE_IDENTIFIER(kDidRemoveComponent, ("OnDidRemoveComponent", kDontSendToScripts, TypeOf<Component>()));
/// ZEngine's Type is registered at runtime, so the parameter type is left null
/// (the payload is still a Component*); scripts receive these through the
/// existing string-based SendMessage path, not this typed channel.
ZENGINE_DECLARE_MESSAGE_IDENTIFIER(kDidAddComponent);
ZENGINE_DECLARE_MESSAGE_IDENTIFIER(kDidRemoveComponent);
