#pragma once

#include "SerializedProperty.h"

#include <cstddef>
#include <string>
#include <vector>

class Object;

/// Unity: SerializedObject -- the Inspector's editable view of one or more
/// Objects, with FindProperty / ApplyModifiedProperties / Update.
///
/// Scope note (Phase 5): this is the **interface skeleton**.  Walking the real
/// reflection data (Type + PropertyMetaRegistry) and writing values back into
/// live Object fields belongs to the Editor layer, which needs a desktop editor
/// build (X11/GPU) to verify -- see doc/UNITY_PARITY_ROADMAP.md §13.  Keeping
/// this class engine-type-free lets the property-editing contract be compiled
/// and unit-tested headless on this device.
class SerializedObject
{
public:
    void Init(std::vector<Object*>& objs, Object* context);

    /// Populated by the Editor layer from ZPropertyMeta for each target Object.
    void AddProperty(SerializedProperty property);

    SerializedProperty*       FindProperty(const std::string& property_path);
    const SerializedProperty* FindProperty(const std::string& property_path) const;

    size_t GetPropertyCount() const { return m_Properties.size(); }
    std::vector<SerializedProperty>& GetProperties() { return m_Properties; }
    const std::vector<SerializedProperty>& GetProperties() const { return m_Properties; }

    bool HasModifiedProperties() const;

    /// Unity: ApplyModifiedProperties().  Returns true when at least one
    /// property was modified, so the caller can register an Undo transaction.
    /// The Editor layer performs the actual write-back; here we only consume the
    /// modified flags (this keeps the skeleton headless-testable).
    bool ApplyModifiedProperties();

    /// Unity: Update() -- re-read from the live objects and clear dirty flags.
    void Update();

    size_t  GetTargetCount() const { return m_TargetCount; }
    Object* GetContext() const { return m_Context; }

private:
    std::vector<SerializedProperty> m_Properties;
    Object* m_Context {nullptr};
    size_t  m_TargetCount {0};
};
