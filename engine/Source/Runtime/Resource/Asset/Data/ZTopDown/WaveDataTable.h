#pragma once

// =============================================================================
// WaveDataTable -- ZTopDown vertical-slice wave composition table.
// One row per spawn entry; rows sharing the same wave_id form one wave.
// Source: <Project>/Data/Wave.csv -> Assets/_Generated/Data/Wave.zasset.
// =============================================================================

#include "Runtime/Core/Serialize/SerializeUtility.h"
#include "Runtime/Resource/Asset/Data/DataTable.h"

#include <EASTL/string.h>
#include <cstdint>

struct WaveRow
{
    DECLARE_SERIALIZE(WaveRow)

    eastl::string id;          ///< primary key; CSV column "id"
    int32_t wave_id = 0;       ///< CSV column "wave_id" (wave number, 1-based)
    eastl::string enemy_id;    ///< CSV column "enemy_id" (Enemy.csv key)
    int32_t count = 0;         ///< CSV column "count" (spawns in this entry)
    float interval = 0.f;      ///< CSV column "interval" (seconds between spawns)
    float hp_scale = 1.f;      ///< CSV column "hp_scale" (hp multiplier for this wave)
    float reward_scale = 1.f;  ///< CSV column "reward_scale" (reward multiplier)
};

template<typename TransferFunction>
inline void WaveRow::Transfer(TransferFunction& transfer)
{
    transfer.Transfer(id, "id");
    transfer.Transfer(wave_id, "wave_id");
    transfer.Transfer(enemy_id, "enemy_id");
    transfer.Transfer(count, "count");
    transfer.Transfer(interval, "interval");
    transfer.Transfer(hp_scale, "hp_scale");
    transfer.Transfer(reward_scale, "reward_scale");
}

DECLARE_DATA_TABLE(WaveDataTable, WaveRow);
