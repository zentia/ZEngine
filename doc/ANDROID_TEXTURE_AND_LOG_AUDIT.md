# Android Player：刷屏日志清理与材质贴图缺失排查

完成「首帧出画面」目标后的两项收尾，见 `doc/ANDROID_BLACKSCREEN_TRIAGE.md`
§6.14–6.17 的背景。

## 1. 每帧刷屏 DEBUG 日志（已清理，`a9ed3ad0`）

现象：09:42 那次真机日志涨到 15M / 35689 行，绝大部分是
`BindlessTonemapPass` 的调试残留：

- `BindlessTonemapPass::Draw()` 每帧 9 条 `LOG_INFO`：
  `ENTRY`、`about to begin render pass`、`Tonemap will write to backup_even`、
  **`Tonemap should write RED to backup_even, but combine_ui shows BLACK ->
  Tonemap output is lost!`**、`calling RecordBackendTonemap`、
  `RecordBackendTonemap returned`、`Tonemap render pass ended`、
  `render pass ended`，以及早退分支的 `EARLY RETURN`。
- `UpdateDx12DescriptorBinding()` / `RecordDx12DescriptorTonemap()` 每帧
  5 条（DX12 路径）：`ENTRY`、`drawing fullscreen triangle`、
  `about to CmdDraw`、`viewport/scissor`、`CmdDraw returned`。

关键：**`combine_ui shows BLACK` 那条是无条件打印的静态 DEBUG 文本，
不是运行时检测结果**。排查画面是否黑时曾把它当线索，属于误判源，
已随本次清理删除。

处理：删除上述全部每帧 `LOG_INFO`，保留一次性的初始化日志
（`DX12 descriptor tonemap ready`、`allocated bindless slot`、
`SetupFramebuffer`）与所有 `LOG_ERROR`/`LOG_WARNING`（异常路径）。
`BindlessTonemapPass::Draw()` 的渲染逻辑一字未改。

验证：Android 构建 3/3 零错误；APK 09:49 验签通过；
`.so` 内 `BindlessTonemapPass::Draw: ENTRY` /
`Tonemap should write RED` / `RecordDx12DescriptorTonemap: CmdDraw`
三个字符串计数为 **0**。

## 2. 材质贴图解析失败（根因已定位，产物未修）

现象：真机日志里大量

```
[W] [ZRender] Material: legacy texture path 'asset/objects/_textures/white.tga'
     could not be resolved to a Texture2D asset; reassign in the inspector
```

涉及 `white.tga` / `gold.tga` / `silver.tga` / `mr.tga` / `n.tga` 以及
`xiaobairen1k_*.tga` 等；源头是 `Resource/ResType/Data/Material.cpp` 的
`MigrateLegacyTexturePath()` -> `Material::AssignTextureFromAssetPath()`。
排查结论（均来自本机的项目与 APK 内容核对，**不是引擎解析 bug**）：

1. 源图确实在包里：`ZGameSmoke-project/asset/objects/_textures/` 有
   `gold.tga` / `mr.tga` / `n.tga` / `silver.tga` / `white.tga`，
   APK 内共 9 个 `.tga`、33 个图像文件。
2. **但项目里一个 `Texture2D` 导入产物都没有**：48 个 `.zasset` 全是
   mesh / shape / global / world / animation 等（magic 均为 `SSAZ`），
   且**没有 `asset/_Generated/Textures/` 目录**。
3. `AssignTextureFromAssetPath()` 的 legacy 迁移三步都只找 `.zasset`：
   - `ProjectInfo::GetGeneratedTexturePath()` -> `asset/_Generated/Textures/<rel>.zasset`
     （按 `ProjectInfoPathsSmokeTest.cpp:153` 的约定）；
   - 源图同目录同 stem 的 `.zasset` 回退；
   - content 根下相对路径的 `.zasset` 回退。
   三步都落空 -> `LOG_WARNING`，材质的 `PPtr<Texture2D>` 保持空 ->
   材质贴图不生效（画面很可能是白模/纯色）。
4. 导入产物的生成方是 **`Editor/AssetPipeline/TextureImporter/TextureImporter.cpp`
   的 `ImportProjectTextures()`**，由 `EditorAsset/EditorAssetManager.cpp:221`
   在 `Initialize()` 里调用（"first-time seeding of compressed+mipped
   Texture2D .zasset siblings"，幂等、跳过已存在产物）。
   它由编辑器侧驱动；本机 proot 无 X11/GPU，跑不了 ZEditor 的导入流程。

### 采用的方案：本机 headless ZEditor 导入（`f7c5b3e0`）

用户提议「Android 打包 editor.apk，在那里导入再打包」。核实后发现
**不需要移植 Editor**：`engine/CMakeLists.txt` 的 Android 分支明确
`skipping Editor/Profiler`（ZEditor 是 GLFW 桌面宿主、`add_executable`，
平台实现只有 Win/Mac/Linux），但本机已编出的 **headless ZEditor**
（`bin/Debug/ZEditor`，无 X11 显示也能跑）会走
`RegisterRuntime + RegisterEditor + START_SYSTEM()`，其中
`EditorAssetManager::Initialize()` 自动调用
`TextureImporter::ImportProjectTextures()`（`TextureImporter.cpp:770`），
其「首次播种」分支扫描 content 根下所有源图，按
`ProjectInfo::GetGeneratedTexturePath()` 生成
`<content>/_Generated/Textures/<rel>.zasset`。幂等（已存在则跳过）。

固化为 `scripts/import_project_textures.sh`：

```
scripts/import_project_textures.sh [project_dir] [zeditor_binary]
# 内部：ZEditor -p <project>/ZGameSmoke.zproject --pie 2
```

一次 60s 无人值守运行完成导入；复跑验证幂等。结果：
- **19 个 `Texture2D .zasset` 产物**（magic `SSAZ`，含 mip/压缩数据），
  覆盖 `objects/_textures/*`、角色贴图、`texture/default/*`、
  `texture/lut/*` 共 19 张源图。
- 剩余 14 张 `.hdr`（skybox irradiance/specular、brdf、spark）**不需要产物**：
  它们走 `RenderResourceBase::LoadTextureHDR` 直接读源文件，
  真机日志 `UploadIblResources: irradiance loaded TRUE` 已证实该路径可用。
- 产物与 `.zengine_asset_list` 打进 APK：`_Generated/Textures` 19 项，
  清单 417 项，APK 09:56（114.7 MB）验签 OK。

未改 `AssignTextureFromAssetPath()` 与运行时解析逻辑 —— 走的是仓库既有的
正统导入管线，与 AGENTS.md 的 `no-.meta` / `_Generated` 约定一致。
其余两条候选路径（B 打包脚本离线 cook、C 运行时源图兜底）未采用。

### 真机复验通过（09:58 启动段）

装 09:56 版并启动后，`engine_20261205_2.log` 最新段 466 行：

| 指标 | 数量 |
|---|---|
| `legacy texture path` / `could not be resolved` | **0**（贴图 warning 消失） |
| `BindlessTonemapPass::Draw: ENTRY` / `Tonemap should write RED` | **0**（刷屏日志消失） |
| `First frame presented` | 1 |
| `TickSingleThreaded: first frame completed` | 1 |
| `vkAllocateDescriptorSets failed` / `vkQueuePresentKHR failed` | 0 |
| `[E]` / `[F]` / Exception | 1（仅 `VK_LAYER_KHRONOS_validation` 不可用，无害） |

`scripts/verify_android_frame.py` 仍判 `PRESENT_OK`，`chain.present=True`；
host log 到 `frame #7620`。日志清理与贴图导入产物两项都已在真机生效，
且没有引入崩溃或 present 失败。

## 3. 产物

- 日志清理后的 APK：`/sdcard/Download/DSH-Go/ZEngine-arm64-debug.apk`（09:49，86.9 MB，验签 OK）
- 相关文档：`doc/ANDROID_BLACKSCREEN_TRIAGE.md`（黑屏全程）、
  `doc/ANDROID_AARCH64_HOST_BUILD.md`（构建链）
- 判定工具：`scripts/verify_android_frame.py`、`scripts/analyze_screencap.py`
