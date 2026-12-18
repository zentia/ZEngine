#include "TowerDataTable.h"

// Runtime-side instantiation only; the CSV-import schema registration
// (REGISTER_DATA_TABLE) lives in the editor sibling
// Editor/AssetPipeline/DataTableImporter/ZTopDown/TowerDataTableEditor.cpp.

IMPLEMENT_DATA_TABLE(TowerDataTable, TowerRow);
