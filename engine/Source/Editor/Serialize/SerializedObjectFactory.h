#pragma once

#include <vector>

class Object;
class SerializedObject;

/// Unity: constructing a SerializedObject walks the reflected fields of its
/// target objects.  ZEngine splits that into:
///   * SerializedObject -- an engine-type-free value container (headless-testable),
///   * PopulateSerializedObject -- this Editor-only reflection bridge, which
///     needs the full Object / Type / PropertyMeta definitions.
///
/// Populates one SerializedProperty per annotated field along the whole type
/// hierarchy (bases register their own ZClassPropertyMeta).  Values are left
/// empty: reading from live Object fields and applying modifications back needs
/// the Inspector layer, which requires a desktop editor build to verify
/// (see doc/UNITY_PARITY_ROADMAP.md §14).
void PopulateSerializedObject(SerializedObject& so,
                              std::vector<Object*>& objs,
                              Object* context);
