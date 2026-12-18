#include "EnemyDataTable.h"

// Runtime-side instantiation only; the CSV-import schema registration
// (REGISTER_DATA_TABLE) lives in the editor sibling
// Editor/AssetPipeline/DataTableImporter/ZTopDown/EnemyDataTableEditor.cpp.

IMPLEMENT_DATA_TABLE(EnemyDataTable, EnemyRow);
