#include "Editor/Serialize/SerializedObjectFactory.h"

#include "Editor/Serialize/SerializedObject.h"
#include "Runtime/BaseClasses/Object.h"
#include "Runtime/BaseClasses/PropertyMeta.h"
#include "Runtime/BaseClasses/Type.h"

void PopulateSerializedObject(SerializedObject& so,
                              std::vector<Object*>& objs,
                              Object* context)
{
    so.Init(objs, context);

    for (Object* obj : objs)
    {
        if (obj == nullptr)
        {
            continue;
        }

        // ZClassPropertyMeta registers exactly one class; bases register their
        // own.  Walk the whole chain so inherited annotated fields appear too.
        for (const Type* type = obj->GetType(); type != nullptr; type = type->base)
        {
            const ZClassPropertyMeta* cls = PropertyMetaRegistry::FindClass(type);
            if (cls == nullptr)
            {
                continue;
            }
            for (size_t i = 0; i < cls->count; ++i)
            {
                const ZPropertyMeta& meta = cls->properties[i];
                if (meta.serializedName == nullptr)
                {
                    continue;
                }
                so.AddProperty(SerializedProperty(
                    meta.serializedName,
                    SerializedProperty::ValueType::kGeneric,
                    std::string()));
            }
        }
    }
}
