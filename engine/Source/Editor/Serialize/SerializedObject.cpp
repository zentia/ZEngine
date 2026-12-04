#include "SerializedObject.h"

void SerializedObject::Init(std::vector<Object*>& objs, Object* context)
{
    // Reflection walk is intentionally NOT here: Object/Type/PropertyMeta
    // traversal belongs to the Editor layer (needs a desktop editor build).
    m_TargetCount = objs.size();
    m_Context     = context;
    m_Properties.clear();
}

void SerializedObject::AddProperty(SerializedProperty property)
{
    m_Properties.push_back(std::move(property));
}

SerializedProperty* SerializedObject::FindProperty(const std::string& property_path)
{
    for (SerializedProperty& property : m_Properties)
    {
        if (property.GetPropertyPath() == property_path)
        {
            return &property;
        }
    }
    return nullptr;
}

const SerializedProperty* SerializedObject::FindProperty(const std::string& property_path) const
{
    for (const SerializedProperty& property : m_Properties)
    {
        if (property.GetPropertyPath() == property_path)
        {
            return &property;
        }
    }
    return nullptr;
}

bool SerializedObject::HasModifiedProperties() const
{
    for (const SerializedProperty& property : m_Properties)
    {
        if (property.IsModified())
        {
            return true;
        }
    }
    return false;
}

bool SerializedObject::ApplyModifiedProperties()
{
    const bool had_changes = HasModifiedProperties();
    for (SerializedProperty& property : m_Properties)
    {
        property.ClearModifiedFlag();
    }
    return had_changes;
}

void SerializedObject::Update()
{
    for (SerializedProperty& property : m_Properties)
    {
        property.ClearModifiedFlag();
    }
}
