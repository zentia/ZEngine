#pragma once

// =============================================================================
// ScriptDataTable -- TS-side bridge for CSV-compiled DataTable assets.
// -----------------------------------------------------------------------------
// DataTableBase / DataTable<TRow> are C++-only; scripts cannot reach rows.
// This static facade exposes the read-only subset the game needs, keyed by the
// importer alias (e.g. "Enemy" -> <Project>/Assets/_Generated/Data/Enemy.zasset):
//
//   ScriptDataTable.Load("Enemy");
//   ScriptDataTable.GetInt("Enemy", "walker", "hp");
//   ScriptDataTable.GetFloat("Enemy", "walker", "speed");
//   ScriptDataTable.GetString("Enemy", "walker", "display_name");
//
// Column values are resolved through the row's TypeTree (same byte-offset walk
// the Inspector uses), so no per-wrapper bridge code is needed.
// =============================================================================

#include "Runtime/BaseClasses/Object.h"
#include "ScriptDataTable.generated.h"

ZCLASS()
class ScriptDataTable : public Object
{
    ZGENERATED_BODY(ScriptDataTable)

public:
    /// Preloads `<alias>` by its generated .zasset URL. Idempotent; returns
    /// false when the asset is missing or is not a DataTableBase subclass.
    ZFUNCTION()
    static bool Load(const eastl::string& alias);

    /// Row count of `<alias>`; 0 if not loaded.
    ZFUNCTION()
    static int GetRowCount(const eastl::string& alias);

    /// Key (id column) of row `row_index`; "" if not loaded / out of range.
    ZFUNCTION()
    static eastl::string GetRowKeyAt(const eastl::string& alias, int row_index);

    /// True if a row with key `id` exists in `<alias>`.
    ZFUNCTION()
    static bool HasRow(const eastl::string& alias, const eastl::string& id);

    /// Cell of row `id` / column `column` as int32 (accepts int32/uint32/int64/uint64). 0 on miss.
    ZFUNCTION()
    static int GetInt(const eastl::string& alias, const eastl::string& id, const eastl::string& column);

    /// Cell as float. 0.f on miss.
    ZFUNCTION()
    static float GetFloat(const eastl::string& alias, const eastl::string& id, const eastl::string& column);

    /// Cell as string (accepts string / char). "" on miss.
    ZFUNCTION()
    static eastl::string GetString(const eastl::string& alias, const eastl::string& id, const eastl::string& column);
};
