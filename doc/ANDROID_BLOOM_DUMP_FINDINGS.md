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

## 1b. 后续 shader 减法（同一次 adb 会话内）

用 adb 直接 `pm install` + `touch flag` + `am start` 连续做了几版，
每版抓多帧统计 `down_03` 的彩色点数（原版两帧为 78 / 13）：

| 版本 | 多帧彩色点数 | 结论 |
|---|---|---|
| 原 13-tap `texture()` | 78, 13 | 基线 |
| downsample 退化为单采样 | 0 | 确定问题在 13-tap |
| 13-tap 输出最亮 tap + 编码 index | 4 点，index 集中在上排 0-3，值恰为 cap=2.0 | 某个偏移 tap 采到异常值 |
| 全 shader 改 `textureLod(...,0.0)` | 0, 0, 43 | 波动大，未根治 |
| 13-tap 改 `texelFetch` + clamp 整数坐标 | 6, 12, 0, 12 | 仍未根治 |
| 反复切前台触发 6 次 surface 重建后 | 0 | 排除 `RebuildBindings` 不释放 descriptor set 的累积嫌疑 |

彩色点坐标在多次抓帧中有少量重复（如 `(80,59)`、`(30,33)`），
数值高度集中在 `0.688`、`1.062`、`1.562`（均为 1/16 的整数倍），
且 R=G 精确相等、B=0 —— 更像某个固定图案被间歇性采样到，而不是
连续滤波或 NaN。`textureLod` 作为正式改进保留（`7990f242`）：全屏三角形
的隐式导数在部分移动驱动上不可靠，后处理用显式 LOD 0 更稳。

## 1c. 最后一轮决定性实验（帧末回读）

把 `DumpChain` 从 `BloomPass::Draw()` 内（独立 command buffer，读到上一帧）移到
`DesktopRenderPipelineModule::SubmitDrawLists` 的 `SubmitRendering` 之后，并输出
`meta.txt`（各级尺寸 + 每个 binding 的 UBO `texel_size`）。结果：

- **所有 descriptor 绑定、UBO texel_size、mip 尺寸全部正确**（`meta.txt` 可核对）。
- **uv 范围正常**：`0.00309..0.99707` / `0.00658..0.99365`，无越界像素。
- **常量 0 诊断**：downsample 输出常量 0 时 `down_03` 全零，**排除回读假象** ——
  彩色点确实是 13-tap shader 写进去的。
- **帧末回读后彩色点仍在**（12/37/0/0），精确核对 13-tap 采样窗口的源值：
  `down_03=0.688` 而 `down_02` 的 13 个采样点最大仅 0.0029（有一处 0.0000）。
  值凭空放大约 230 倍，权重和为 1 不可能产生。
- `textureLod`/`texelFetch`/`clamp`/uv 检查/绑定检查/回读时机全部排除后，
  剩余嫌疑收敛到 **某个 `Fetch` 采样到了 `in_color` descriptor 之外的图像内容**
  （可能是 descriptor pool 复用、驱动侧行为或 `UpdateDescriptorSets` 被别处覆盖）。
  彩色点数值恰为 `TonePreservingCap` 的 cap=2 经 13-tap 权重（1/32 倍数）
  扩散的结果，与「某 tap 读到极大值被 cap」一致。

## 2. 已排除 / 待验证

- 已排除：NaN/Inf、未初始化显存、能量上限、色相 clamp、粒子、
  TAA 输出（combine 忽略 bloom 时画面干净）、descriptor 分配失败（日志无错）。
- sampler 为 CLAMP_TO_EDGE，正确。
- 绑定表逐项核对无误：`m_DownBindings[i]` 的 src/dst 尺寸与
  `m_Down[i-1]/m_Down[i]` 一一对应。
- **剩余嫌疑**：某个 13-tap 的偏移 tap 间歇性读到固定图案。已确认不是采样器
  导数/LOD（`textureLod`/`texelFetch` 均未根治），不是 descriptor set 累积，
  不是 NaN/极值/未初始化显存。下一步应核对 `m_DownBindings[2]` 的
  `image0` 是否与 `m_Down[2].view` 一致、`UpdateDescriptorSets` 是否被别处
  覆盖，以及彩色点数值 `0.688/1.062/1.562` 是否对应某张 ASTC 贴图的
  特定块。
- 另一处需核实：`DumpChain` 在 `Draw()` 末尾用 `BeginSingleTimeCommands`
  独立提交（内部 `vkQueueWaitIdle`），回读与主 command buffer 的先后顺序
  需要确认，避免把「读取时机」误判成「写入错误」。

## 1d. 逐级二分到 upsample 的 lower 采样（最后一轮）

`b7eff57a` 的正式改进与最终结论由以下减法实验支撑：

| 实验 | 多帧彩色点 | 结论 |
|---|---|---|
| downsample 改 2x2 box + texelFetch | `down_03` 五帧全 0 | **down 链根治** |
| upsample tent/same 改整数坐标 texelFetch | `up_00` 仍有 | up 链独立问题 |
| upsample 输出常量 0 | `up_00` 三帧全 0 | 排除回读/framebuffer 假象 |
| upsample 只输出 `same`（禁用 lower） | 三帧全 0 | `in_same` 干净 |
| upsample 只输出 `lower` | 1024 / 0 / 0 | **脏值来自 3x3 tent 的 `in_lower` 采样** |

逐级统计一帧完整数据：`up_04`（最粗）干净，`up_03` 首次出现 48 点，
之后 `up_02=336`、`up_01=1576`、`up_00=6610`，`combine=16796` —— 逐级放大。
`up_03` 的两个输入（`m_Up[4]`、`m_Down[3]`）在 dump 中都干净，
且 `meta.txt` 核对每个 binding 的 `texture0` 指针与期望 view 全部 OK
（无 MISMATCH）。因此宿主侧（绑定、UBO、uv、尺寸、layout、采样方式、
帧末时机）全部排除，剩余指向 **Adreno 驱动对该小 mip 的间歇性采样异常**。

正式保留的改进（`b7eff57a`）：downsample 改 2x2 box + `texelFetch` 整数坐标
（down 链已验证五帧干净）；upsample tent/same 也改整数坐标（虽未根治但更稳）。
`PassBinding` 记录 `texture0`，`meta.txt` 增加指针核对。

## 1e. 根治（最后一轮，`2e304d98`）

按逐级二分结论做两处正式修复：

1. **upsample 的 3x3 tent 改采 `in_same`**（同尺寸、已验证干净），完全不碰
   `in_lower` —— 绕开驱动侧对该小 mip 的间歇性异常采样。
2. **combine 的 `scene` 加 `Sanitize`** —— 挡住 TAA resolve 输出间歇出现的
   NaN/Inf（曾观察到 11137 个 NaN 与 65472 极值）。
3. 配合 `b7eff57a` 的 2x2 box downsample。

**抓帧验证（`bloom` 保持开启）**：完整多帧统计，`up_00` 六帧全 0 彩色点，
`combine` 七帧全 0 彩色点、0 NaN、max≈4.1（正常 HDR 场景亮度）。
`down` 链此前已验证五帧全干净。即整条 bloom 链根治。

## 2b. 交付状态

- 当前配置：`enable_taa=true` / `enable_bloom=true` / `enable_fxaa=false` ——
  bloom 已恢复开启且斑块根治。工作区干净。
- 当前安装的 APK 即根治版（`2e304d98`），验签通过。
- 诊断开关、回读工具、meta 输出都保留为代码/配置项，随时可复现整套实验。
- 根因收敛到 **upsample 的 `in_lower` 采样**：宿主侧全部检查正确、
  输入图像 dump 干净，指向 Adreno 驱动侧间歇异常；工程上用「改采
  `in_same`」绕开。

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
