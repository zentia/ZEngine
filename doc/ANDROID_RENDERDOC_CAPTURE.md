# Android Player：RenderDoc 抓帧与分析

目标：用 RenderDoc 抓一帧，定位 `doc/ANDROID_BLOOM_ARTIFACTS_TRIAGE.md`
里未根治的 bloom 彩色斑块到底是哪一级 mip 开始变脏。

## 1. 引擎侧已做的适配

- **`VK_LAYER_PATH` 覆盖已修**（`VulkanRHI.cpp`）：Android 也定义
  `__linux__`，旧代码会执行 `setenv("VK_LAYER_PATH",
  "ZENGINE_VK_LAYER_PATH", 1)`（宏未定义被 stringize 成无效路径），
  覆盖 Android 系统 GPU-debug-layer 的发现机制，导致 RenderDoc 注入的
  `VK_LAYER_RENDERDOC_Capture` 找不到。现在 Android/OHOS 分支不设该变量。
- **`VK_EXT_debug_utils` 已启用**，`VulkanRHI::PushEvent` / `PopEvent`
  会把命名区域写进抓帧。`BloomPass::Draw` 为每一级加了 label：
  `Bloom.Prefilter`、`Bloom.Downsample[i]`、`Bloom.Upsample[j]`、
  `Bloom.Combine`；`MainCameraPass` 另有 `BasePass` / `Deferred Lighting` /
  `Sky Pass` / `Forward Lighting`，`BindlessTonemapPass` 等也有标记。
  这些名字直接显示在 RenderDoc 的事件树上，是逐级排查的抓手。
- APK 已满足官方前提：`android:debuggable="true"`、
  `android:extractNativeLibs="true"`、`uses-feature
  android.hardware.vulkan.level=1`，Vulkan 后端，Android >= 6.0。
  包名 `com.zengine.player`，NativeActivity，库名 `ZGameAndroid`。

参考（RenderDoc 官方）：
[How do I use RenderDoc on Android?](https://renderdoc.org/docs/how/how_android_capture.html)

## 2. 主机侧前提

1. PC 装 RenderDoc（版本自带 `renderdoccmd` 与 Android 工具），并装
   Android SDK platform-tools（`adb` 在 PATH 或 `ANDROID_HOME`）。
2. 手机开启开发者选项 / USB 调试。**本机是 Xiaomi Redmi（HyperOS）**，
   RenderDoc 官方文档特别提示：Xiaomi 需要登录开发者账号并打开
   「USB 调试（安全设置）」才能写入 `gpu_debug_*` 全局设置；否则会报
   `AndroidLayerConfFailed`。
3. `adb devices` 能看到设备。**注意**：本会话里无线调试常自动关闭，
   `mcp__phone__android_shell` 曾多次 `connectFailed`；抓帧前先确认
   adb 稳定，必要时用有线或切 Shizuku 后端做设置。
4. Android Studio 若开着会抢占 adb，关掉或禁用其 ADB integration。

## 3. 抓帧步骤

1. PC 打开 RenderDoc，左下角 **Remote Context** 下拉选设备。
   首次会安装并启动 RenderDoc 的 Android 端 app（图标带绿勾即连上）。
   若列表里没有设备，等几秒（定期扫描），仍没有就检查 SDK 配置。
2. **先装并启动** `/sdcard/Download/DSH-Go/ZEngine-arm64-debug.apk`
   （`android:debuggable=true`）。
3. RenderDoc 里 `File -> Attach to Running Instance` 或
   `Launch Application` 浏览包选 `com.zengine.player`。
   启动慢的话在 Settings -> Android 调大 **Max Connection Timeout**。
4. 让相机静止或拖动到出现斑块的状态，点 **Capture Frame(s) Immediately**
   （或按 F12 / 定义的 capture key）。抓一帧即可。
5. 抓到的 `.rdc` 会出现在 RenderDoc 里；也可从设备
   `sdcard/RenderDoc/` 或 RenderDoc 的 capture 目录取回。

RenderDoc 会自动设置这些全局项，无需手工：
```
enable_gpu_debug_layers=1
gpu_debug_app=com.zengine.player
gpu_debug_layer_app=org.renderdoc.renderdoccmd.arm64
gpu_debug_layers=VK_LAYER_RENDERDOC_Capture
gpu_debug_layers_gles=libVkLayer_GLES_RenderDoc.so
debug.rdoc.IGNORE_LAYERS=0
```
若报错说这些设置没写进去，多半就是 Xiaomi 的安全设置没开。

## 4. 抓到后如何定位斑块

1. 事件树里找 `Bloom` 区域，按 label 顺序逐级点：
   `Bloom.Prefilter` -> `Bloom.Downsample[0..n]` ->
   `Bloom.Upsample[n..0]` -> `Bloom.Combine`。
2. 每级看 **Output attachment** 的纹理视图：
   - 如果某一级 Downsample/Upsample 的输出里首次出现饱和彩色椭圆，
     就是该级的输入或 tent 滤波有问题（对应 `bloom_downsample.frag` /
     `bloom_upsample.frag`）。
   - 如果所有 mip 都干净、只有 `Bloom.Combine` 输出有斑块，
     问题在 combine 的 wide gather / 最终加法（`bloom_combine.frag`）。
   - 这与 `ANDROID_BLOOM_ARTIFACTS_TRIAGE.md` 的减法实验结论一致：
     combine 忽略 bloom 时画面干净。
3. 用 **Texture Viewer** 的像素拾取读脏区域 RGBA 值，判断是否 NaN、Inf
   或只是偏大；配合 Histogram / Range 控件看动态范围。
4. 需要时选中某个 draw 用 **Shader Debug** 或查看 SPIR-V 与
   descriptor 绑定，确认 `BloomUB` 的 `combine_params.z`（clamp_max）
   等常量正确。
5. 修完重新编译 shader（`--target ZShaderCompile`）与 APK，重复抓帧对照。

## 5. 已知限制

- 目前 `enable_bloom=false`（收尾决定），要复现斑块需先把项目
  `asset/global/rendering.global.json` 的 `enable_bloom` 改回 true 重打包。
- Android 粒子、`DebugDrawManager` 等在 Player 上是 no-op，抓帧里看不到。
- 单线程渲染、单 Game 视口，事件树比桌面 Editor 简洁。
