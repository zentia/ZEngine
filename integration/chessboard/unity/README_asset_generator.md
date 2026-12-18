# 装饰资产生成（图生 3D）Unity 插件架构

## 一句话

让美术在 Unity 里「一句话 + 选位置 + 定高度」→ 提交 → 图生 3D 资产自动生成并接管进棋盘。

## 分层（关键）

```
┌─ Unity EditorWindow（美术界面）─────────────────────────────┐
│  Assets/Editor/ZEngineChessboard/ZDecoGeneratorWindow.cs     │
│  菜单 ZEngine/棋盘/装饰资产生成                                │
└──────────────────────┬──────────────────────────────────────┘
                       │ Process.Start 调本地 Python
┌──────────────────────▼──────────────────────────────────────┐
│  integration/chessboard/tools/consume_requests.py            │
│   --submit    收单 → build/asset-requests/<id>.request.json  │
│   --json-list JSON 输出队列状态（窗口解析）                    │
│   --next      派单（打印 ImageGen/混元/接管三步指令）          │
│   --import    接管混元 glb → style-pack-autumn.json           │
└──────────────────────┬──────────────────────────────────────┘
                       │
┌──────────────────────▼──────────────────────────────────────┐
│  混元图生 3D 生成（当前 = WorkBuddy 短时 token + 每日额度）     │
│  拿到长期 API 后 → 换成长期 key，窗口内全自助                  │
└─────────────────────────────────────────────────────────────┘
```

## 状态机

```
queued → designing → generating → importing → asset_ready / failed
```

美术提交后看到「排队中」，Agent 派单后依次推进，最终「已完成」。

## 为什么做成 UPM package 而非放 Assets/Editor/

- OSGame 的约定是「扩展包放 `Program/GameScripts/Packages/<name>/`，manifest.json 用
  `file:../../Program/GameScripts/Packages/<name>` 引用」，与
  `com.tencent.osgame.timeline` / `com.tencent.osgame.common` 一致。
- Editor 脚本用独立 asmdef（`includePlatforms: ["Editor"]`），不混进 Assets 的
  默认 Assembly-CSharp-Editor，也不受 GameScriptBuilder 编 Scripts.dll 的约束。

## 部署位置（UPM package）

```
G:/OSGame/Client_proj/Program/GameScripts/Packages/com.tencent.osgame.deco-generator/
├── package.json
└── Editor/
    ├── com.tencent.osgame.deco-generator.editor.asmdef
    └── ZDecoGeneratorWindow.cs
```

并在 `Project/Packages/manifest.json` 加：
```json
"com.tencent.osgame.deco-generator": "file:../../Program/GameScripts/Packages/com.tencent.osgame.deco-generator"
```

## 路径配置

窗口顶部两个字段（存 EditorPrefs，第一次填后记住）：

- **Python**：默认 `python`（PATH 里的 python.exe）
- **chessboard 目录**：默认自动猜 `E:/Engine/ZEngine/integration/chessboard`（找
  `tools/consume_requests.py`）

## 将来切换到长期 API（全自助）的改动点

现在「生成」这一步由 WorkBuddy 执行（混元短时 token + 每日 5 次额度）。拿到
混元长期 API 后，只需改 Python 侧一个地方，Unity 窗口和 Web 页**无需任何改动**：

1. `tools/hunyuan3d.py` 的 token 来源：`--token` 默认读 `BUDDY_CLOUD_TOKEN`，
   改成读长期 key（环境变量或配置文件）。
2. 可能换 endpoint（如果长期 API 不是同一个 TC3 端点）。
3. `consume_requests.py` 加一个 `--generate` 命令，在派单后直接调
   `hunyuan3d.py`（不用等 WorkBuddy 手动执行）。

改完这三处，美术在窗口点「提交」后就是全自动闭环。

## 相关文件

- 窗口源码：`integration/chessboard/unity/ZDecoGeneratorWindow.cs`（单一真源）
- 部署位置：`G:/OSGame/Client_proj/Program/GameScripts/Packages/com.tencent.osgame.deco-generator/`
- 收单/消费：`integration/chessboard/tools/consume_requests.py`
- 混元图生 3D：`integration/chessboard/tools/hunyuan3d.py`
- Web 提交页（另一入口）：`integration/chessboard/web/asset-generate.html`
