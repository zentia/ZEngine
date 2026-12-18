# 棋盘场景生成（integration/chessboard）

> 一句话：从 AI 概念图生成可进 OSGame 现网管线的游戏棋盘场景 —— **拆建棋盘（规则几何）+ 装饰物逐一图生 3D + 按锚点拼装**。棋盘本体几何用 `zboard.py` 规则几何（ZBRD），装饰物走混元图生 3D 单体。

## 1. 架构分层：棋盘本体 vs 装饰物

这是本项目最容易被误解的一点。有三层，边界如下：

| 层 | 数据源 | 生成方式 | 状态 |
|---|---|---|---|
| **棋盘本体** | `board-spec.json`（冻结几何契约）→ `board.zbrd` | `zboard.py` 程序化规则几何（台面+包边+棋手位+天穹） | ✅ 跨皮肤复用 |
| **装饰物** | `style-pack-autumn.json` 的 `external_mesh_contract` | 混元图生 3D（单物体）→ 按 anchor 拼装 | 3/10 已就绪，7 个待生成 |
| **视觉层** | `visual-pack-autumn.json` | 天空盒/后处理/材质/光照 | ✅ |

**关键结论（2026-11-11 纠正）**：装饰物是「叠加在棋盘上」，但**棋盘本体不是用整场景图生 3D**。之前误走「混元图生整个场景」——输出是 6360 个不相连碎片（棋盘+装饰混成一锅），质量不达标。正确路线是：**棋盘本体用规则几何（zboard），装饰物逐一图生 3D，再按 anchor 拼装**。台面质感通过图生 3D 的贴图增强（不换几何）。

## 2. 现网资产规范（权威，实测探明）

秋日/整场景的产出**必须**对齐 OSGame 现网 `SceneModels` 规范，而非自建目录：

```
Assets/Art_Resources/SceneModels/ART_OS_AC<编号>[_PC|_T0x|_High|_Mid][_HD]/
├── Mesh/        M_OS_AC<编号>_<语义名>_<序号>.fbx    # 小写 .fbx 是主流
├── Material/    S_OS_AC<编号>_<语义名>_<序号>.mat    # 注意是 Material（部分老场景 Materials）
├── Texture/     T_OS_AC<编号>_<语义名>_<序号>.png    # 部分老场景 Textures
└── Animate/     （动画，部分老场景 Ani）
```

命名规律（实测 `ART_OS_AC28_PC_HD`、`ART_OS_AC01_HD`、`ART_OS_AC25_HD`）：

- **Mesh**：`M_OS_AC28_Cup_01.fbx`、`M_OS_AC28_Ground_03.fbx`、`M_OS_AC28_PC_Fans_01.fbx`
- **扩展名大小写**：小写 `.fbx` 为主流（AC28 40/42、AC25 23/30），大写 `.FBX` 是早期遗留（AC01）
- **场景引用**：`m_Mesh: {fileID: 4300000, guid: <fbx-guid>}`（type:3 子资产引用）
- **目录后缀**：`_HD` / `_High` / `_Mid` / `_PC_HD` / `_T01` 等，内部子目录名（`Mesh`/`Material` vs `Materials`、`Animate` vs `Ani`）各场景不统一

**编号约定**：现网 SceneModels 最高到 AC50；秋日 AI 生成占位编号 = **AC90**（`ART_OS_AC90_HD.unity` 场景文件已存在，但 `SceneModels/ART_OS_AC90_HD/` 目录尚未建）。

## 3. 正确路线：拆建棋盘 + 逐一生成装饰物 + 拼装（2026-11-11 定）

`zboard.py` 的几何能力 = 6 种程序化参数原语（`box`/`cylinder`/`pyramid`/`ring`/`torus`/`sphere`），
足以表达棋盘本体（连续台面 + 四段包边 + 棋手占位 + 天穹）——这些是**规则几何**，本就该程序化生成。

**路线纠正**：之前一度误判「自研 ZBRD 走不通」而转向「混元图生整个场景」，实测输出 6360 个
不相连碎片（棋盘+装饰混成一锅）、质量不达标，用户拍板回到正确路线：

1. **拆建棋盘本体**：`zboard.py` 规则几何（core_slab 连续台面 + frame 包边 + anchor 棋手位 + sky）
2. **逐一生成装饰物**：10 个单体逐一混元图生 3D（枫树/推车/石桌/石崖/秋千/灯阵/鸟巢/斗笠/围栏/落叶）
3. **拼装**：`unity_scene.py` 按 style-pack 的 anchor 摆放，asset_ready 走 ExternalMeshRoot 运行时 binder

台面质感用图生 3D 的**贴图**增强（不换几何）；装饰物可复用（一份 glb 多处 anchor 引用）。

### 秋日链路完整命令（已跑通）

```bash
# 1) 秋日 zbrd（棋盘本体 + 10 装饰物 box 代理）
python zboard.py --style style-pack-autumn.json --no-visual \
    --out build/board-autumn.zbrd --manifest-out build/board-autumn.manifest.json

# 2) 烘焙秋日装饰物 .asset + 材质到 trunk
python tools/bake_zbrd_decorations.py --zbrd build/board-autumn.zbrd \
    --out G:/OSGame/.../Assets/ZEngineChessboard
python tools/bake_zbrd_materials.py --style style-pack-autumn.json \
    --template G:/OSGame/.../ZEngineChessboard/Materials/zboard_deco_maple.mat \
    --out G:/OSGame/.../Assets/ZEngineChessboard

# 3) 生成秋日场景（--assets 读 trunk 实际 guid）
python unity_scene.py --zbrd build/board-autumn.zbrd \
    --manifest build/board-autumn.manifest.json \
    --out build/ART_OS_AC90_HD.autumn.unity \
    --assets G:/OSGame/.../Assets/ZEngineChessboard --no-visual

# 4) 部署到 trunk（先 --verify-only，再 --apply）
python tools/deploy_to_trunk.py --style autumn --verify-only
python tools/deploy_to_trunk.py --style autumn --apply
```

## 4. 装饰物图生 3D 路线（逐一生成，非整场景）

### 单体装饰物：参考图 → 混元 glb

```
输入：assets/scene_concepts/autumn_board_scene_clean.jpg（去 UI 后的原画，2.5D 斜俯视）
命令：python tools/hunyuan3d.py \
        --image assets/scene_concepts/autumn_board_scene_clean.jpg \
        --out assets/scene_concepts/autumn_board_scene.hunyuan.glb \
        --face-count 1000000 \
        --pbr
产出：整场景单 mesh glb（nodes=1，混元是单体重建）
```

> 原始原画 `autumn_board_scene.jpg` 右上角有「控件展示」UI 标签（眼睛图标 + 文字），
> 已用 PIL 局部天空渐变填充去除，得到 `autumn_board_scene_clean.jpg`（改动仅限右上角
> x∈[920,1035] y∈[8,48]，其余画面 100% 保留，正常缩放下无修补痕迹）。

**混元图生 3D 的本质约束**（实测确认）：

- 接口只有 `Model` / `ImageBase64` / `FaceCount`（上限 150 万）/ `Prompt` / `EnablePBR`
- **一张图 → 一个单 mesh**（`nodes=1, meshes=1`），不是「多物体场景」
- 每日 **5 次**提交硬限制
- token 来源 `BUDDY_CLOUD_TOKEN`（WorkBuddy 短时，~1h 有效）
- **输出是归一化单位模型**（约 1 米级），需场景侧缩放（见下）

### 整场景 FBX 落盘与缩放（2026-11-11 实测）

- **超 65k 顶点必须拆分**：整场景 glb 单 mesh 619,610 顶点，老式 meta 被 Unity 强制
  16 位索引，超 65,535 必拆 MeshPart 导致 fileID 丢失。`glb_to_fbx.py` 在导出前
  按面片拆成 10 个子 mesh（`node_0_part00..09`），fileID 用 4300000+N 序列。
- **缩放（单位语义）**：混元输出包围盒约 1.058×0.32×0.48 米，等比放大到棋盘格子区
  宽 15.05 米，**缩放倍数 14.224953**（米->米）。缩放烘焙进 FBX 几何，场景 Transform
  恒 1:1。⚠️ **FBX 顶点单位是厘米，不是米**：`glb_to_fbx.py` 内部会把 `--scale`
  的「米->米倍数」再 ×100 转成厘米数值存进顶点（`--scale 14.224953` 实际写的是
  ±800 厘米）。Unity 对 UnitScaleFactor=1.0 的 FBX 默认按 1 单位 = 1 厘米导入，
  现网 `M_OS_AC28_PC_Qipan_01.fbx` 顶点 ±996 就是厘米数值（= 9.96 米）。曾误把
  顶点当「米数值」烘焙（±8），Unity 读成 8 厘米、缩小 100 倍导致「显示太小」，
  已改为脚本内统一 ×100（2026-11-11）。
- ⚠️ **待微调**：模型包围盒中心约 (0.04, 0.24)，缩放后中心偏离棋盘格子区中心
  (-5.912, -6.3)，需在 Unity 里确认是否要平移居中。

### 二阶段：整场景单 mesh → 独立 FBX（暂缓，后续做）

单 mesh 拆成现网那种可复用 FBX，本质是**网格分割**，三条子路径：

| 路径 | 做法 | 粒度 | 质量 |
|---|---|---|---|
| A. 连通分量切分 | 按三角形连通性自动切不相连物体 | 自动，粗 | 只拆「物理不相连」的物体 |
| B. Blender 半自动 | `separate by loose parts` + 手动选区 | 人工，可控 | 最接近现网 |
| C. 语义分割再切 | SAM 等反向映射到 mesh 顶点 | 自动，细 | 技术重 |

**决策：A + B 组合**（连通分量自动粗拆 + Blender 兜底精拆）。

## 5. 关键文件地图

| 文件 | 职责 |
|---|---|
| `zboard.py` | ZBRD 自研几何（已弃用，仅供历史） |
| `external_mesh.py` | 装饰物 glb 接管 + manifest 生成（`manifest_name_for_style` 隔离多主题） |
| `restore_scene.py` | 装饰物 glb → FBX 落盘 + 场景装配（`--to-fbx` + `--ac-code`） |
| `tools/hunyuan3d.py` | 混元图生 3D 封装（`--image` / `--face-count` / `--pbr`） |
| `tools/consume_requests.py` | 资产生成队列消费入口 |
| `tools/deploy_to_trunk.py` | 部署到 OSGame trunk |
| `style-pack-autumn.json` | 秋日装饰物契约（10 资产） |
| `assets/scene_concepts/` | 整场景 AI 原画 + 混元 glb（新建） |

## 6. 命名函数（restore_scene.py，已对齐现网）

```
semantic_name('autumn_maple_tree')  -> 'AutumnMapleTree'
fbx_mesh_name('AC90', 'autumn_maple_tree', 1) -> 'M_OS_AC90_AutumnMapleTree_01.fbx'
fbx_tex_name ('AC90', 'autumn_maple_tree', 1) -> 'T_OS_AC90_AutumnMapleTree_01.png'
fbx_mat_name ('AC90', 'autumn_maple_tree', 1) -> 'S_OS_AC90_AutumnMapleTree_01.mat'
```

manifest 隔离：`style-pack-autumn.json` → `external_mesh.autumn.manifest.json`（不覆盖星海）。

## 7. 待办

- [x] 棋盘本体规则几何（`zboard.py --style style-pack-autumn.json` → board-autumn.zbrd）
- [x] 秋日装饰物 .asset 烘焙 + 材质补齐（`tools/bake_zbrd_decorations.py` / `bake_zbrd_materials.py`）
- [x] 秋日场景生成（`unity_scene.py` → `build/ART_OS_AC90_HD.autumn.unity`，100 文档）
- [x] `deploy_to_trunk.py` 支持秋日（`--style autumn`）
- [ ] 装饰物 7 个 reference_ready 生成 glb（混元额度恢复后，逐一图生 3D）
- [ ] 棋盘台面图生 3D 贴图增强（额度恢复后，`_AlbedoMap` 铺台面贴图）
- [ ] 部署 + Unity 验证（`deploy_to_trunk.py --style autumn --apply`，见下）

### Unity 验证步骤（部署后手动执行）

1. **关闭 Unity Editor**（部署会覆盖场景文件，需在关闭状态）
2. `python tools/deploy_to_trunk.py --style autumn --apply`
3. 用稳定 Editor（`G:/OSGame/Client_proj/UnityEngine`）打开 `Assets/Scenes/pvp/ART_OS_AC90_HD.unity`
4. 确认：只有一个 `Artist` 根；`BoardMesh` 下 core_slab + 4 frame + 2 anchor + 10 装饰物；
   `ExternalMeshRoot` 存在（3 个 asset_ready 装饰物运行时 binder）；Console 无 Missing Prefab
