# Android Player：bloom 链回读抓帧的数值结论

配套：`doc/ANDROID_BLOOM_ARTIFACTS_TRIAGE.md`（减法实验）、
`doc/ANDROID_RENDERDOC_CAPTURE.md`（RenderDoc 适配）。

## 0. 怎么拿到的（无 PC）

`mcp__phone__android_shell`（adb 后端）在本轮可用，于是：
```
cp  APK  /data/local/tmp/zengine.apk && pm install -r ...
touch /sdcard/Download/DSH-Go/zengine-dump.flag
am start -W -n com.zengine.player/android.app.NativeActivity
```
`BloomPass::DumpChain()` 检测到 flag，把整条链回读为 RGBA16F 原始文件
到 `/sdcard/Download/DSH-Go/zengine-dump/`，共 13 个文件 41 MB，然后删 flag。
分析工具：`scripts/analyze_bloom_dump.py`（半浮点统计）、
`scripts/dump_to_png.py`（Reinhard 映射成 PNG）。

## 1. 逐级统计（抓到的这一帧）

| stage | 尺寸 | NaN/Inf/负 | max | 饱和色相像素 | 平均亮度 |
|---|---|---|---|---|---|
| down_00 | 1296x610 | 0 | 0.954 | 0 | 0.000876 |
| down_01 | 648x305 | 0 | 0.495 | 0 | 0.000876 |
| down_02 | 324x152 | 0 | 0.196 | 0 | 0.000877 |
| **down_03** | 162x76 | 0 | **1.75** | **168** | 0.004799 |
| down_04 | 81x38 | 0 | 0.864 | 127 | 0.004228 |
| down_05 | 40x19 | 0 | 0.576 | 32 | 0.003371 |
| up_00 | 1296x610 | 0 | 2.0 | 64785 | 0.013512 |
| up_01..04 | ... | 0 | 2.0 | 递减 | ... |
| combine | 2592x1220 | 0 | 4.293 | 24210 | 0.066591 |

**结论 1**：全链没有 NaN、Inf、负值，也没有 >16 的极值。之前几轮针对
NaN 传播、未初始化显存、能量上限、逐通道 clamp 色偏的修复方向全都不对。
`up_*` 的 max 恰好停在 2.0，即 `clamp_max=2` 生效，值是被正常限幅的。

**结论 2**：`down_00/01/02` 干净，**脏值首次出现在 down_03**（162x76），
随后逐级扩散：`up_00` 的 PNG 里能看到绿/蓝/黄/红椭圆光斑，正是用户画面
里那些斑块。`down_03` 的 14 个彩色点映射到 `up_00`（8x）后，
**14/14 邻域都有亮值**，确认是同源放大。

**结论 3（最关键）**：`down_03` 的彩色点**不是 13-tap 滤波能产生的**。
例如 `(64,15)` 处 down_03 = (1.562, 1.562, 0)，而 down_02 对应 5x5
邻域 max 仅 0.0091；`(64,16)` 处邻域全为 0 却出现 0.688。
13-tap 权重和为 1，不可能凭空放大 ~170 倍。数值本身也很特别：
`0.6875=11/16`、`1.5625=25/16`、`0.875=14/16`，且 R=G 精确相等、B=0，
像是某个固定图案/错误图像被采样，而不是随机噪声。

**结论 4**：连续抓两帧对比，`down_03` 彩色点分别为 78 个和 13 个，
**坐标零重合**，说明是动态随机图案，不是静态贴图。

## 2. 已排除 / 待验证

- 已排除：NaN/Inf、未初始化显存、能量上限、色相 clamp、粒子、
  TAA 输出（combine 忽略 bloom 时画面干净）、descriptor 分配失败（日志无错）。
- sampler 为 CLAMP_TO_EDGE，正确。
- 绑定表逐项核对无误：`m_DownBindings[i]` 的 src/dst 尺寸与
  `m_Down[i-1]/m_Down[i]` 一一对应。
- **待验证的关键假设**：值出现在 `down_02 -> down_03` 这一次
  `DrawStage(kPipelineDownsample, m_DownBindings[2], m_Down[3])`。
  已编译好「downsample 退化为单采样」的诊断版 APK（未提交、未安装），
  用于区分是 13-tap 的 Fetch 采样越界/读错图，还是该 framebuffer/binding
  本身指向错误图像。
- 另一处需核实：`DumpChain` 在 `Draw()` 末尾用 `BeginSingleTimeCommands`
  独立提交，回读发生在主 command buffer 的前后顺序需要确认，
  避免把「读取时机」误判成「写入错误」。

## 3. 下一步

1. 装诊断版、重新触发 dump，比较 `down_03` 彩色点是否消失。
2. 若消失 -> 13-tap 的采样坐标/尺寸问题（`texel_size` 或 uv）。
3. 若仍在 -> 检查 `m_Down[3]` 的 framebuffer / image / descriptor
   是否与其它 target 复用，以及 `UpdateDescriptorSets` 是否被覆盖。
4. 定位后做正式修复，再把 `enable_bloom` 保持 true 复验。

## 4. 资产与工具

- 抓到的原始数据：`/sdcard/Download/DSH-Go/zengine-dump/`、
  对照帧 `zengine-dump2/`。
- 触发文件：`/sdcard/Download/DSH-Go/zengine-dump.flag`（一次性）。
- 分析脚本：`scripts/analyze_bloom_dump.py`、`scripts/dump_to_png.py`。
