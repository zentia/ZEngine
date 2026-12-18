#pragma once

// =============================================================================
// EnemyDataTable -- ZTopDown vertical-slice enemy stats table.
// Source: <Project>/Data/Enemy.csv -> Assets/_Generated/Data/Enemy.zasset.
// =============================================================================

#include "Runtime/Core/Serialize/SerializeUtility.h"
#include "Runtime/Resource/Asset/Data/DataTable.h"

#include <EASTL/string.h>
#include <cstdint>

struct EnemyRow
{
    DECLARE_SERIALIZE(EnemyRow)

    eastl::string id;            ///< primary key; CSV column "id"
    eastl::string display_name;  ///< CSV column "display_name"
    int32_t hp = 0;              ///< CSV column "hp"
    float speed = 0.f;           ///< CSV column "speed" (units/second)
    int32_t damage = 0;          ///< CSV column "damage" (base damage on leak)
    int32_t reward = 0;          ///< CSV column "reward" (gold on kill)
    float scale = 1.f;           ///< CSV column "scale" (visual size multiplier)
};

template<typename TransferFunction>
inline void EnemyRow::Transfer(TransferFunction& transfer)
{
    transfer.Transfer(id, "id");
    transfer.Transfer(display_name, "display_name");
    transfer.Transfer(hp, "hp");
    transfer.Transfer(speed, "speed");
    transfer.Transfer(damage, "damage");
    transfer.Transfer(reward, "reward");
    transfer.Transfer(scale, "scale");
}

DECLARE_DATA_TABLE(EnemyDataTable, EnemyRow);
