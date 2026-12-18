#include "Runtime/Scripting/ScriptDataTable/ScriptDataTable.h"

#include "Runtime/BaseClasses/Type.h"
#include "Runtime/BaseClasses/TypeManager.h"
#include "Runtime/Core/Base/Macro.h"
#include "Runtime/Core/Serialize/TypeTree.h"
#include "Runtime/Project/ProjectInfo.h"
#include "Runtime/Resource/Asset/AssetManager.h"
#include "Runtime/Resource/Asset/Data/DataTable.h"

#include <EASTL/hash_map.h>
#include <EASTL/string.h>
#include <filesystem>
#include <string>

namespace
{
    // Alias -> loaded table. ObjectManager owns the Object; we only cache the
    // pointer. Function-local static (same discipline as ScriptResources.cpp).
    eastl::hash_map<eastl::string, const DataTableBase*>& TableCache()
    {
        static eastl::hash_map<eastl::string, const DataTableBase*> cache;
        return cache;
    }

    const DataTableBase* FindTable(const eastl::string& alias)
    {
        if (alias.empty())
        {
            return nullptr;
        }

        const auto& cache = TableCache();
        const auto it = cache.find(alias);
        if (it != cache.end())
        {
            return it->second;
        }

        const ProjectInfo* project = GET_SYSTEM(ProjectInfo);
        if (project == nullptr)
        {
            return nullptr;
        }

        // Compiled product lives at <Project>/Assets/_Generated/Data/<alias>.zasset
        // (AGENTS.md "Data pipeline").
        std::filesystem::path product = project->GetProjectContent() / "_Generated" / "Data";
        product /= std::string(alias.c_str()) + ".zasset";

        AssetManager* asset_manager = GET_SYSTEM(AssetManager);
        if (asset_manager == nullptr || !std::filesystem::exists(product))
        {
            return nullptr;
        }

        const std::string type_name = asset_manager->GetAssetTypeName(product);
        if (type_name.empty())
        {
            return nullptr;
        }

        const Type* type = TypeManager::GetInstance().ClassNameToType(type_name.c_str());
        if (type == nullptr)
        {
            return nullptr;
        }

        // Must actually be a DataTableBase subclass (walk the parent chain --
        // same discipline as the Inspector's ResolveDataTableType).
        const Type* base_type = TypeOf<DataTableBase>();
        bool is_table = false;
        for (const Type* cursor = type; cursor != nullptr; cursor = cursor->base)
        {
            if (cursor == base_type)
            {
                is_table = true;
                break;
            }
        }
        if (!is_table)
        {
            return nullptr;
        }

        std::filesystem::path mutable_path = product;  // ReadObject takes non-const ref
        Object* object = asset_manager->ReadObject(mutable_path, type);
        if (object == nullptr)
        {
            return nullptr;
        }

        TableCache()[alias] = static_cast<const DataTableBase*>(object);
        return TableCache()[alias];
    }

    struct ColumnInfo
    {
        bool found = false;
        uint32_t byte_offset = 0;
        int32_t byte_size = 0;
        std::string type_string;
    };

    ColumnInfo FindColumn(const DataTableBase* table, const eastl::string& column)
    {
        ColumnInfo info;
        if (table == nullptr || column.empty())
        {
            return info;
        }

        TypeTree tree;
        table->fillRowTypeTree(tree);
        for (TypeTreeIterator child = tree.Root().Children(); !child.IsNull(); child = child.Next())
        {
            if (column == child.Name().c_str())
            {
                info.found = true;
                info.byte_offset = child.HasByteOffset() ? child.ByteOffset() : 0;
                info.byte_size = child.ByteSize();
                info.type_string = child.Type().c_str();
                return info;
            }
        }
        return info;
    }

    // Same accepted cell-type spellings as the Inspector's DTFormatCell.
    bool IsIntType(const std::string& t)
    {
        return t == "int" || t == "SInt32" || t == "uint32_t" || t == "UInt32" || t == "int64_t" ||
               t == "SInt64" || t == "uint64_t" || t == "UInt64";
    }

    bool IsFloatType(const std::string& t) { return t == "float"; }

    bool IsStringType(const std::string& t) { return t == "string" || t == "char"; }
}  // namespace

bool ScriptDataTable::Load(const eastl::string& alias)
{
    return FindTable(alias) != nullptr;
}

int ScriptDataTable::GetRowCount(const eastl::string& alias)
{
    const DataTableBase* table = FindTable(alias);
    return table != nullptr ? static_cast<int>(table->rowCount()) : 0;
}

eastl::string ScriptDataTable::GetRowKeyAt(const eastl::string& alias, int row_index)
{
    const DataTableBase* table = FindTable(alias);
    if (table == nullptr || row_index < 0)
    {
        return {};
    }
    return table->rowKeyAt(static_cast<size_t>(row_index));
}

bool ScriptDataTable::HasRow(const eastl::string& alias, const eastl::string& id)
{
    const DataTableBase* table = FindTable(alias);
    return table != nullptr && table->rowDataByKey(id) != nullptr;
}

int ScriptDataTable::GetInt(const eastl::string& alias, const eastl::string& id, const eastl::string& column)
{
    const DataTableBase* table = FindTable(alias);
    if (table == nullptr)
    {
        return 0;
    }
    const void* row = table->rowDataByKey(id);
    if (row == nullptr)
    {
        return 0;
    }
    const ColumnInfo col = FindColumn(table, column);
    if (!col.found || !IsIntType(col.type_string))
    {
        return 0;
    }
    const void* cell = static_cast<const uint8_t*>(row) + col.byte_offset;
    if (col.type_string == "int" || col.type_string == "SInt32")
    {
        return *reinterpret_cast<const int32_t*>(cell);
    }
    if (col.type_string == "uint32_t" || col.type_string == "UInt32")
    {
        return static_cast<int>(*reinterpret_cast<const uint32_t*>(cell));
    }
    if (col.type_string == "int64_t" || col.type_string == "SInt64")
    {
        return static_cast<int>(*reinterpret_cast<const int64_t*>(cell));
    }
    return static_cast<int>(*reinterpret_cast<const uint64_t*>(cell));
}

float ScriptDataTable::GetFloat(const eastl::string& alias, const eastl::string& id, const eastl::string& column)
{
    const DataTableBase* table = FindTable(alias);
    if (table == nullptr)
    {
        return 0.f;
    }
    const void* row = table->rowDataByKey(id);
    if (row == nullptr)
    {
        return 0.f;
    }
    const ColumnInfo col = FindColumn(table, column);
    if (!col.found || !IsFloatType(col.type_string))
    {
        return 0.f;
    }
    const void* cell = static_cast<const uint8_t*>(row) + col.byte_offset;
    return *reinterpret_cast<const float*>(cell);
}

eastl::string ScriptDataTable::GetString(const eastl::string& alias, const eastl::string& id, const eastl::string& column)
{
    const DataTableBase* table = FindTable(alias);
    if (table == nullptr)
    {
        return {};
    }
    const void* row = table->rowDataByKey(id);
    if (row == nullptr)
    {
        return {};
    }
    const ColumnInfo col = FindColumn(table, column);
    if (!col.found || !IsStringType(col.type_string))
    {
        return {};
    }
    const void* cell = static_cast<const uint8_t*>(row) + col.byte_offset;
    if (col.type_string == "string")
    {
        return reinterpret_cast<const eastl::string*>(cell)->c_str();
    }
    // char
    const char c = *reinterpret_cast<const char*>(cell);
    if (c == 0)
    {
        return {};
    }
    return eastl::string(&c, 1);
}
