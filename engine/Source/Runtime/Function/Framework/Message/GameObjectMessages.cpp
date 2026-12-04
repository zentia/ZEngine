#include "Runtime/Function/Framework/Message/GameObjectMessages.h"

// Include the declarations first: a namespace-scope `const` would otherwise
// get internal linkage and fail to satisfy the extern declarations in the
// header.  With the extern declaration visible, these definitions are external.
ZENGINE_DEFINE_MESSAGE_IDENTIFIER(kDidAddComponent, "OnDidAddComponent",
                                  MessageIdentifier::kDontSendToScripts);
ZENGINE_DEFINE_MESSAGE_IDENTIFIER(kDidRemoveComponent, "OnDidRemoveComponent",
                                  MessageIdentifier::kDontSendToScripts);
