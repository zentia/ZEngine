# Android Player：第三人称远景抖动排查

## 1. 现象

用户反馈「拉到最远视角的时候开始抖」。adb `screencap` 连续抓帧做像素差
（`/tmp/pngdiff.py` 思路：纯标准库解 PNG，比较两帧平均差与阈值像素数）：

| 配置 | 平均差 | >30 的像素 |
|---|---|---|
| TAA 开，最远(12) | 10.9~11.4 | ~17 万 |
| TAA 开，距离 6 | 7.8 | 11 万 |
| **TAA 关** | **0.000** | 0 |
| **禁 jitter（保留 TAA），收敛后** | **0.000** | 0 |
| blend 0.10 -> 0.05 | 30.9（更差） | 43 万 |
| 禁 reprojection，收敛后 | 0.000 | 0 |

相机日志 `tp diag changed=0/60`（desired 完全静止）、`TAA diag changed=0/60`
（矩阵静止），所以不是相机位置抖。抖动全屏分布、几何边缘更强。

## 2. 根因

`RenderResourcePerFrame::UpdatePerFrameBuffer` 每帧都调
`camera->AdvanceTaaJitter()`，即使相机完全静止。而 `TAAPass` 的
`clip_to_world = inverse(m_CurrentViewProjection)` 与
`world_to_prev_clip = m_PreviousViewProjection` 都含各自帧的 jitter，
于是静止时 reprojection 仍把 history 采到略不同的亚像素位置。
`taa.frag` 的 blend=0.10 与 variance clipping 无法在这种逐帧漂移下收敛，
每帧输出都在变 —— 表现为全屏闪烁，远景几何边缘多时更明显。

辅助验证：
- 关 TAA 或禁 jitter 后完全静止。
- 禁 reprojection（`prev_uv = in_uv`）收敛后也静止。
- 降低 blend 更信任漂移的 history，抖动反而更大。
- `AdvanceTaaJitter` 的 jitter 幅度本身正常（约 1 像素 NDC），
  `UpdatePerFrame` 的 previous 也确实落后一帧。

## 3. 修复（`b4fe1678`）

在 `UpdatePerFrameBuffer` 里缓存上一帧的 `view_matrix`，只有矩阵变化时才
`AdvanceTaaJitter`。静止时 jitter 冻结，`clip_to_world` 与
`world_to_prev_clip` 完全一致，history 收敛；相机运动时仍推进 Halton 序列，
保留完整亚像素超采样抗锯齿。

## 4. 实机复测与交付状态

静置 8 秒后连抓两帧：`11.430 -> 0.000`（>30 的像素 171698 -> 0），抖动根治。
拖动验证：刚拖完平均差 19.79（jitter 正常生效、画面在动），
停止 4 秒后立刻回到 0.000 —— 运动时超采样保留，静止时收敛。

最终配置：第三人称、`enable_taa=true` / `enable_bloom=true`、
轨道距离调回 6，帧率约 40~47 FPS，双编译链零错误、验签通过。
最终版连抓两帧仍为 0.000。截图 `tp-final.png`、`final1/2.png` 等。
