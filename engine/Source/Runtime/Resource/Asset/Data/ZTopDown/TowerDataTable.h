#pragma once

// =============================================================================
// TowerDataTable -- ZTopDown vertical-slice tower stats table.
// Source: <Project>/Data/Tower.csv -> Assets/_Generated/Data/Tower.zasset.
// =============================================================================

#include "Runtime/Core/Serialize/SerializeUtility.h"
#include "Runtime/Resource/Asset/Data/DataTable.h"

#include <EASTL/string.h>
#include <cstdint>

struct TowerRow
{
    DECLARE_SERIALIZE(TowerRow)

    eastl::string id;               ///< primary key; CSV column "id"
    eastl::string display_name;     ///< CSV column "display_name"
    int32_t cost = 0;               ///< CSV column "cost" (gold to build)
    int32_t damage = 0;             ///< CSV column "damage" (per projectile)
    float fire_rate = 0.f;          ///< CSV column "fire_rate" (shots/second)
    float range = 0.f;              ///< CSV column "range" (attack radius)
    float projectile_speed = 0.f;   ///< CSV column "projectile_speed" (units/second)
    float projectile_scale = 1.f;   ///< CSV column "projectile_scale" (visual size)
};

template<typename TransferFunction>
inline void TowerRow::Transfer(TransferFunction& transfer)
{
    transfer.Transfer(id, "id");
    transfer.Transfer(display_name, "display_name");
    transfer.Transfer(cost, "cost");
    transfer.Transfer(damage, "damage");
    transfer.Transfer(fire_rate, "fire_rate");
    transfer.Transfer(range, "range");
    transfer.Transfer(projectile_speed, "projectile_speed");
    transfer.Transfer(projectile_scale, "projectile_scale");
}

DECLARE_DATA_TABLE(TowerDataTable, TowerRow);
