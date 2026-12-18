// =============================================================================
// WaveDataTable -- editor-side schema registration (ZTopDown vertical slice).
// =============================================================================

#include "Editor/AssetPipeline/DataTableImporter/DataTableImporter.h"
#include "Runtime/Resource/Asset/Data/ZTopDown/WaveDataTable.h"

#include <cstdlib>  // strtol / strtof
#include <string>

namespace
{
    const eastl::string& zcell(const eastl::vector<eastl::string>& cells,
                               const eastl::vector<eastl::string>& headers,
                               const char* name)
    {
        static const eastl::string empty;
        for (size_t i = 0; i < headers.size(); ++i)
        {
            if (headers[i] == name)
            {
                return i < cells.size() ? cells[i] : empty;
            }
        }
        return empty;
    }

    int32_t ztoInt(const eastl::string& s)
    {
        if (s.empty())
        {
            return 0;
        }
        return static_cast<int32_t>(std::strtol(s.c_str(), nullptr, 10));
    }

    float ztoFloat(const eastl::string& s)
    {
        if (s.empty())
        {
            return 0.f;
        }
        return std::strtof(s.c_str(), nullptr);
    }
}  // namespace

REGISTER_DATA_TABLE(
    WaveDataTable,
    WaveRow,
    "Wave",
    [](WaveRow& row,
       const eastl::vector<eastl::string>& cells,
       const eastl::vector<eastl::string>& headers) {
        row.id = zcell(cells, headers, "id");
        row.wave_id = ztoInt(zcell(cells, headers, "wave_id"));
        row.enemy_id = zcell(cells, headers, "enemy_id");
        row.count = ztoInt(zcell(cells, headers, "count"));
        row.interval = ztoFloat(zcell(cells, headers, "interval"));
        row.hp_scale = ztoFloat(zcell(cells, headers, "hp_scale"));
        row.reward_scale = ztoFloat(zcell(cells, headers, "reward_scale"));
    });
