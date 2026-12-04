#pragma once

#include <cstdlib>
#include <string>
#include <utility>

/// Unity: SerializedProperty -- one field of a SerializedObject, exposed to the
/// Inspector with a stable property path ("m_LocalPosition.x",
/// "m_Components[2]", ...).
///
/// ZEngine's PropertyModification already encodes primitive values as text, so
/// this class stores the same textual representation.  It is header-only and
/// engine-type-free (no Object / Type / PropertyMeta include) so the property
/// editing contract can be unit-tested headless; the Editor layer bridges it to
/// the reflection metadata (ZPropertyMeta) and to live Object fields.
class SerializedProperty
{
public:
    enum class ValueType
    {
        kInteger,
        kFloat,
        kBool,
        kString,
        kObjectReference,
        kGeneric,
    };

    SerializedProperty() = default;

    SerializedProperty(std::string property_path, ValueType type, std::string value)
        : m_PropertyPath(std::move(property_path))
        , m_Type(type)
        , m_Value(std::move(value))
    {
    }

    const std::string& GetPropertyPath() const { return m_PropertyPath; }
    ValueType          GetValueType() const { return m_Type; }

    /// Textual value, matching PropertyModification's encoder/decoder.
    const std::string& GetStringValue() const { return m_Value; }

    /// Returns true only when the value actually changed (Unity's
    /// "commit the same value" is a no-op and must not dirty the object).
    bool SetStringValue(const std::string& value)
    {
        if (value == m_Value)
        {
            return false;
        }
        m_Value    = value;
        m_Modified = true;
        return true;
    }

    // Unity-style convenience accessors.  Numeric setters compare *numerically*:
    // std::to_string(1.5f) is "1.500000", so a plain string compare against a
    // stored "1.5" would falsely mark the property dirty on a no-op edit.
    int   GetIntValue() const { return std::atoi(m_Value.c_str()); }
    bool  SetIntValue(int value)
    {
        if (GetIntValue() == value)
        {
            return false;
        }
        return SetStringValue(std::to_string(value));
    }
    float GetFloatValue() const { return static_cast<float>(std::atof(m_Value.c_str())); }
    bool  SetFloatValue(float value)
    {
        if (GetFloatValue() == value)
        {
            return false;
        }
        return SetStringValue(std::to_string(value));
    }
    bool  GetBoolValue() const { return m_Value == "1" || m_Value == "true"; }
    bool  SetBoolValue(bool value)
    {
        if (GetBoolValue() == value)
        {
            return false;
        }
        return SetStringValue(value ? "1" : "0");
    }

    bool IsModified() const { return m_Modified; }
    void ClearModifiedFlag() { m_Modified = false; }

    /// Used by SerializedObject::Update() when re-reading from the live Object.
    void ResetValue(std::string value)
    {
        m_Value    = std::move(value);
        m_Modified = false;
    }

private:
    std::string m_PropertyPath;
    ValueType   m_Type {ValueType::kGeneric};
    std::string m_Value;
    bool        m_Modified {false};
};
