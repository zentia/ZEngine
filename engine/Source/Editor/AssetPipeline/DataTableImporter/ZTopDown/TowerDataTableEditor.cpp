// =============================================================================
// TowerDataTable -- editor-side schema registration (ZTopDown vertical slice).
// =============================================================================

#include "Editor/AssetPipeline/DataTableImporter/DataTableImporter.h"
#include "Runtime/Resource/Asset/Data/ZTopDown/TowerDataTable.h"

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
    TowerDataTable,
    TowerRow,
    "Tower",
    [](TowerRow& row,
       const eastl::vector<eastl::string>& cells,
       const eastl::vector<eastl::string>& headers) {
        row.id = zcell(cells, headers, "id");
        row.display_name = zcell(cells, headers, "display_name");
        row.cost = ztoInt(zcell(cells, headers, "cost"));
        row.damage = ztoInt(zcell(cells, headers, "damage"));
        row.fire_rate = ztoFloat(zcell(cells, headers, "fire_rate"));
        row.range = ztoFloat(zcell(cells, headers, "range"));
        row.projectile_speed = ztoFloat(zcell(cells, headers, "projectile_speed"));
        row.projectile_scale = ztoFloat(zcell(cells, headers, "projectile_scale"));
    });
