# Android Player：彩色斑块 / 闪烁排查记录

配套文档：`doc/ANDROID_BLACKSCREEN_TRIAGE.md`（黑屏与首帧）、
`doc/ANDROID_TEXTURE_AND_LOG_AUDIT.md`（贴图导入与日志）。

## 1. 现象

用户依次反馈：
- 「拖动相机的时候会有很多像是粒子的闪烁点」
- 「拖不拖都有了」（装 TAA 版之后）
- 录屏抽帧显示：大面积饱和彩色椭圆/圆角矩形、带彩色描边、模糊光晕、
  过曝白条，叠加在正常几何之上；前几帧干净，随后出现，静止也存在。

**结论：不是粒子。** 场景里确有一个 `Emitter`（`ParticleComponent`，
`particle.prefab`），但 Android 上 `ParticlePass` 六个入口全部 no-op
（编译后 4 字节 `ret`），另一条 `ParticleGpuRenderer::Draw` 全仓无调用者。

## 2. 已确认的事实链（按实验顺序）

| 实验 | 结果 | 推论 |
|---|---|---|
| 读日志 + 抽帧 | `RenderPipeline: TAA disabled`、`assets unchanged ... skipping extract` | 覆盖安装根本没重新解包，手机跑旧资产 |
| 修资产指纹（清单带真实大小 + build stamp 内容入哈希） | `extracted 440`、`TAA enabled` | 配置与 ASTC overlay 才真正生效 |
| 接上 TAA（含补 `GetProjectionMatrixForAspect` 透视分支缺失的 `ApplyTaaJitter`） | 彩色斑块从「拖动才有」变「一直有」 | TAA history 把瞬时伪影累积住 |
| 关 bloom 的减法实验 | **画面干净** | 根因锁定在 bloom 链 |
| combine 忽略 bloom，只输出 `scene`，bloom 链照跑 | **画面干净** | `scene`（TAA 输出）干净，脏值来自 bloom 项 |
| 全链有限性检查 + 逐通道 clamp | 仍有斑块 | 逐通道 clamp 自身造饱和色偏 |
| 改保色调亮度缩放 `TonePreservingCap` | 仍有斑块 | 不是色偏问题 |
| mip 目标 `LOAD_OP_DONT_CARE` -> `LOAD_OP_CLEAR` | 仍有斑块 | 不是未初始化显存 |
| firefly clamp + specular AA（法线导数提升 roughness） | 仍有斑块 | 不是单纯的高光走样 |
| 收紧能量：TAA cap 64->4、bloom cap 16->2、AA 系数 0.25->1.0 | 仍有斑块 | 不是能量上限 |

## 3. 修复过的问题（都已验证编译/验签）

- `b8f44378` 资产指纹纳入真实大小与 build stamp 内容，修复覆盖安装不重解包
  （之前清单 `size` 恒为 0，`Fingerprint` 只哈希文件名+0）。
- `d2fa1e68` TAA 贯通：`m_EnableTaa` -> `RenderPipelineInitInfo` -> `EnableTaa`，
  game camera `SetTaaEnabled`，补透视分支 jitter。
- `95d41f52` TAA 两个 `R16F` 目标改 `LOAD_OP_CLEAR`；shader 对
  current/邻域/history 做有限性检查；`reset` 时直接赋 current，避免
  `mix(history,current,1.0)` 的 `NaN*0` 陷阱。
- `97e2786a` firefly clamp + specular AA。
- `3951f7c7` bloom mip 目标改 `LOAD_OP_CLEAR`。
- `545fad5b` bloom 四个 shader 全链 `Sanitize`（有限性检查 + 用上
  一直没被读的 `clamp_max`）。
- `a3161641` 限幅改保色调缩放。
- `dd92e0ac` 收紧能量上限 + TAA 残留逐通道 clamp 改保色调。
- `ddf95bb6` 加 `enable_bloom` 配置开关（诊断用）。

## 4. 当前状态与收尾决定

- 最终配置 `asset/global/rendering.global.json`：`enable_taa=true`、
  `enable_bloom=false`、`enable_fxaa=false`。
- **用户决定关 bloom 收尾**：`enable_bloom=false` 是唯一实测无斑块的配置，
  代价是没有 bloom 辉光。最终包 17:51（143.7 MB，验签 OK），包内配置
  已核对为 `enable_taa=true` / `enable_bloom=false` / `enable_fxaa=false`。
- `enable_bloom` / `enable_taa` 保留为配置项，日后若要恢复辉光，改配置
  重新打包即可，无需改代码。
- 未排除的方向：bloom 的 `m_Up`/`m_Down` binding 与尺寸匹配、
  wide gather 的 `texel_size`、TAA resolve 输出与 bloom 输入之间的
  layout/descriptor 衔接。这些需要更细的逐 stage 减法（输出单级 mip 看
  哪一级开始出现脏值），尚未执行。
- 其它遗留：Android 粒子仍禁用；无线调试通道不稳；`enable_bloom`
  诊断开关与 `enable_taa` 都保留为配置项，可直接切换。

## 5. 复现与判定工具

- 一键判决：`scripts/verify_android_frame.py`（`PRESENT_OK` 等）
- 截图分析：`scripts/analyze_screencap.py`
- 导入 + ASTC cook：`scripts/import_project_textures.sh`
- 打包：`scripts/build_android_aarch64_apk.py`（含 cooked 产物 overlay）
- 真机日志：`/sdcard/Download/DSH-Go/zengine-logs/`
