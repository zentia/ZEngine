#pragma once

// =============================================================================
// ProjectScaffoldSuite — CLI 项目脚手架
// -----------------------------------------------------------------------------
// 用法：
//   ZEditor -batchmode -suite=create-project --name=MyProject [--parent=D:\Projects]
//
// 在 --parent 目录下创建 MyProject/，生成完整的 ZEngine 项目脚手架：
//   - MyProject.zproject
//   - Scripts/          (空，用户写 .ts 的地方)
//   - Shaders/          (空)
//   - Data/             (空)
//   - Textures/         (空)
//   - Models/           (空)
//   - Assets/           (空)
//   - AssetRegistry/    (空)
//   - Intermediate/     (gitignored)
//   - tsconfig.json
//   - package.json
//   - .gitignore
//   - Intermediate/Typings/zengine.d.ts
//
// 如果省略 --parent，默认在当前工作目录创建。
// 如果目标目录已存在，报错退出（不覆盖）。
// =============================================================================

#include "Editor/ToolSuite/ToolSuite.h"

namespace ZEditor
{
    class ProjectScaffoldSuite final : public IToolSuite
    {
    public:
        const ToolSuiteDesc& Desc() const override;
        int RunBatch(const std::vector<std::string>& args) override;
        int RunInteractive(const std::filesystem::path& project_file,
                           const std::vector<std::string>& args) override;
    };
}   // namespace ZEditor
