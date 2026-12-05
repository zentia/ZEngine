# Android Player：帧率排查与诊断工具

## 1. 现象与结论

用户反馈「太卡」。实测约 **3 FPS**（20 秒 60 帧，`frame #` 日志每 60 帧一条），
CPU 占用 165%，场景只有 8 个可见物体、30 个 render entity。

**根因是我自己引入的诊断开销**：`BloomPass::DumpChain` 由
`DesktopRenderPipelineModule::SubmitDrawLists` 在帧末调用，内部每帧执行
`std::filesystem::exists("/sdcard/Download/DSH-Go/zengine-dump.flag")`。
`/sdcard` 是 FUSE 挂载，单次调用约 **300 ms**，直接把每帧拖到 3 FPS。
引擎本身（命令录制、等待 fence、GPU 提交）合计只有约 1 ms。

修复：把触发文件轮询改为每 300 帧一次（`4a82e062`），平摊开销约 0.1 ms。
诊断能力保留 —— 放 flag 文件后最多 300 帧内触发抓帧。

## 2. 分段计时工具

`RenderSystem::TickSingleThreaded` 与 `DesktopRenderPipelineModule::SubmitDrawLists`
里加了 `clock_gettime(CLOCK_MONOTONIC)` 计时，每 60 帧汇总写文件，
Android shell 可直接读，不需要 PC 或 profiler：

- `/sdcard/Download/DSH-Go/zengine-logs/zengine-perf.log`
  `avg_ms total / render(TickRenderThread) / rhi(TickRHIThread) / fps`
- `zengine-perf-stages.log`
  `wait(WaitForFences) / reset(ResetCommandPool) / exec(PrepareBeforePass+ExecuteAll) /
  submit(SubmitRendering)`
- `zengine-perf-tail.log`
  `after_t4`（SubmitRendering 之后到帧末，含诊断轮询）

## 3. 排查数据（关键步骤）

| 版本 | total | render | rhi | fps |
|---|---|---|---|---|
| 诊断版（每帧 exists） | 300.88 | 3.77 | 297.12 | 3.3 |
| 同上，细分 | - | - | - | `after_t4=311.59` |
| 每 30 帧轮询 | 18~22 | 0.3~0.6 | 17~21 | 45~59 |
| 每 300 帧轮询 | ~10 | ~1 | ~9 | ~100 |
| 每 300 帧 + TAA/bloom 全开 | ~15.8 | ~1.2 | ~14.6 | **~63** |

细分结论：`wait`/`reset`/`exec` 均 <1 ms，`submit` 约 7~11 ms，
`after_t4` 从 311 ms 降到 0.1 ms。瓶颈既不在 CPU 逻辑也不在 GPU，
而在帧末的文件系统轮询。

关 TAA+bloom 的减法实验当时仍是 3 FPS，也印证与后处理无关。

## 4. 交付状态

- 最终配置：`enable_taa=true` / `enable_bloom=true` / `enable_fxaa=false`。
- 帧率约 63 FPS（波动 47~65，屏幕 120 Hz），双编译链零错误、验签通过。
- 计时诊断与轮询诊断都保留为代码，随时可复现。
