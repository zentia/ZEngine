# 在 aarch64 Linux / Android 设备上构建 ZEngine Android 包

P0-1 的 `zbuild_android.py` 链路面向 x86_64 开发机。本文记录**在 aarch64 主机
（含 Android 手机上的 proot Ubuntu）上真正编出并安装包**的替代链路。
2026-12-04 在一台 Android 14 / aarch64 / Ubuntu 24.04 proot 设备上实跑通过：
953/953 编译单元通过，产出 31.7 MB 的 `libZGameAndroid.so` 和 33.4 MB 的已签名 APK。

## 1. 为什么不能直接用 zbuild_android.py

| 依赖 | 架构 | 在 aarch64 上 |
|---|---|---|
| NDK 的 `toolchains/llvm/prebuilt/linux-x86_64/bin/clang` | x86_64 ELF | 不能执行 |
| AGP 8.5.2 的 `aapt2-*-linux.jar` | x86_64 ELF | 不能执行；Maven 上无 `linux-arm64` 变体 |
| SDK build-tools 的 zipalign / apksigner | 原生 / Java | 用发行版 arm64 包替代 |

`engine/toolchain/android_host_clang.cmake` 就是为这种主机准备的：用宿主自己的
clang 18 + ld.lld 18，指向 NDK 的 sysroot 交叉编译。打包环节改用
`aapt`(v1) + `zipalign` + `keytool` + `apksigner`。

## 2. 前置依赖（Ubuntu 24.04 / arm64）

```bash
sudo apt-get install -y --no-install-recommends \
  cmake ninja-build make clang clang-18 lld-18 \
  glslang-tools spirv-tools libssl-dev curl unzip zip \
  libx11-dev libxrandr-dev libxinerama-dev libxcursor-dev libxi-dev \
  libglvnd-dev libvulkan-dev libglew-dev libglfw3-dev \
  libwayland-dev wayland-protocols libxkbcommon-dev \
  vulkan-validationlayers mesa-vulkan-drivers \
  openjdk-17-jdk-headless aapt zipalign apksigner
```

`lld-18` 只提供 `ld.lld-18`；若 `ld.lld` 不在 PATH，补一个软链：

```bash
command -v ld.lld || sudo ln -s /usr/bin/ld.lld-18 /usr/local/bin/ld.lld
```

## 3. 一次性下载

```bash
export DEPS=$HOME/.build-deps          # 可自定义
mkdir -p "$DEPS" && cd "$DEPS"
curl -fLO https://dl.google.com/android/repository/android-ndk-r27-linux.zip
curl -fLO https://dl.google.com/android/repository/platform-34-ext12_r01.zip
unzip -q android-ndk-r27-linux.zip
unzip -q platform-34-ext12_r01.zip -d platform-34

export NDK=$DEPS/android-ndk-r27
export JAR=$(find "$DEPS/platform-34" -name android.jar | head -1)
```

NDK 版本必须匹配 `engine/Source/Player/Android/build.gradle` 的
`ndkVersion "27.0.12077973"`（即 r27）。只对 sysroot 有需求，NDK 里的
x86_64 二进制不会被调用。

## 4. Vulkan SDK shim（必须）

`engine/CMakeLists.txt` 在 ANDROID 分支下强制要求 `VULKAN_SDK` 环境变量，
并从中取 `Include/` 与 `bin/glslangValidator`。伪造一个指向 NDK sysroot 的 shim：

```bash
mkdir -p "$DEPS/vulkan-sdk/Include" "$DEPS/vulkan-sdk/bin"
ln -sfn "$NDK/toolchains/llvm/prebuilt/linux-x86_64/sysroot/usr/include/vulkan" \
        "$DEPS/vulkan-sdk/Include/vulkan"
ln -sfn "$(command -v glslangValidator)" "$DEPS/vulkan-sdk/bin/glslangValidator"
```

## 5. 配置

```bash
export REPO=/path/to/ZEngine
cd "$REPO"
export ANDROID_NDK="$NDK"          # 必须 export：嵌套 try_compile 会重读 toolchain
export ANDROID_ABI=arm64-v8a
export ANDROID_PLATFORM=android-26
export VULKAN_SDK="$DEPS/vulkan-sdk"

cmake -S . -B build/android-arm64 -G Ninja \
  -DCMAKE_TOOLCHAIN_FILE=engine/toolchain/android_host_clang.cmake \
  -DANDROID_NDK="$NDK" \
  -DANDROID_ABI=arm64-v8a \
  -DANDROID_PLATFORM=android-26 \
  -DCMAKE_BUILD_TYPE=Release \
  -DJPH_USE_VK=OFF \
  -DUSE_CCACHE=OFF
```

`-DJPH_USE_VK=OFF` 不可省：Jolt 的 Vulkan 计算着色器需要 `dxc/glslc`，
Linux/arm64 没有该二进制（README 的 `linux_make_headless` preset 也是这么处理的）。

## 6. 编译

```bash
cmake --build build/android-arm64 --target ZGameAndroid   -j4
cmake --build build/android-arm64 --target ZRuntimeShared -j4   # 可选，供宿主插件用
```

产物：`build/android-arm64/bin/libZGameAndroid.so`（交叉构建输出到自己的构建树）。
`ZRuntimeShared` 是例外，落在 `bin/Release/libZRuntimeShared.so`。两者都是 Android
arm64 ELF —— 用 `readelf -d <so> | grep NEEDED` 区分：Android 产物依赖 `libc.so` /
`libvulkan.so` / `libc++_shared.so`，而不是 Linux 的 `ld-linux-aarch64.so.1` /
`libstdc++.so.6`。

宿主 headless 构建（可选，验证同一源码树）：

```bash
CC=clang CXX=clang++ cmake -S . -B build/headless -G Ninja \
  -DCMAKE_BUILD_TYPE=Debug \
  -DZENGINE_LINUX_WINDOW_STUB=ON -DJPH_USE_VK=OFF -DUSE_CCACHE=OFF
cmake --build build/headless --target ZRuntime -j4
```

⚠️ **不要在两棵构建树之间穿插 `cmake` 配置**：configure 会重新生成
`engine/Source/Runtime/Core/Log/generated/engine_log.h`，改动 mtime 会让另一棵树的
PCH 校验失败（`file ... has been modified since the precompiled header was built`），
表现为莫名的编译中断。先把所有 configure 做完，再开始 build。

## 7. 打包

```bash
python3 scripts/build_android_aarch64_apk.py \
  --deps "$DEPS" \
  --out /sdcard/Download/DSH-Go
```

脚本做四件事：补 Manifest 缺项 → `aapt package` 生成二进制 XML + resources.arsc
→ 追加 `.so`（STORED，自动检测并带上 `libc++_shared.so`）、项目 assets
→ `zipalign -p 4` + `apksigner` 签名验签。

`--project` 可指定别的项目目录；默认 `projects/DeviceSmoke`（空世界 fixture）。

## 8. 校验

```bash
APK=/sdcard/Download/DSH-Go/ZEngine-arm64-debug.apk
zipalign -c -p 4 "$APK"
apksigner verify --min-sdk-version 26 "$APK"
aapt dump badging "$APK"
readelf -d build/android-arm64/bin/libZGameAndroid.so | grep NEEDED
unzip -l "$APK"
```

期望：`sdkVersion:'26'`、`targetSdkVersion:'34'`、
`launchable-activity: name='android.app.NativeActivity'`、
`uses-feature: android.hardware.vulkan.level`；
`NEEDED` 只应含系统库与已随包携带的 `libc++_shared.so`。

## 9. 本轮修掉的坑

| 现象 | 根因 | 处理 |
|---|---|---|
| `Android: No '*-gcc' compiler found in CMAKE_ANDROID_STANDALONE_TOOLCHAIN` | CMake 3.28 的 Platform/Android 模块从 `CMAKE_SYSROOT` 反推 standalone toolchain 并找 gcc（NDK r27 没有） | toolchain 里 `set(CMAKE_SYSTEM_VERSION 1)`，让 CMake 跳过自带编译器探测，由 toolchain 自己的 clang 负责；真实 API level 由 `CMAKE_<LANG>_COMPILER_TARGET` 与 `_z_api_lib_dir` 承载 |
| 链接报 `R_AARCH64_ADR_PREL_PG_HI21 ... recompile with -fPIC` | 静态库未用 PIC 编译，却被链进共享库 | toolchain 里 `set(CMAKE_POSITION_INDEPENDENT_CODE ON)` 并在 flags 加 `-fPIC` |
| `Vulkan_GLSLC_EXECUTABLE-NOTFOUND` | Jolt 计算着色器需要 dxc/glslc | `-DJPH_USE_VK=OFF` |
| `Critical configuration VULKAN_SDK environment variable not set` | engine/CMakeLists 的 ANDROID 分支要求 SDK 布局 | 第 4 节的 shim |
| aapt 报 `does not have package attribute` / APK 无 minSdk | AGP 的 namespace + manifest merger 注入，aapt v1 不会 | 打包脚本补 `package` / `uses-sdk` / `extractNativeLibs` |
| 真机启动闪退：`dlopen failed: cannot locate symbol "__emutls_v._ZN3JPH13ProfileThread9sInstanceE"` | 宿主 clang 对 Android target 默认 emulated TLS，`thread_local` 生成 `__emutls_v.*` / `__emutls_get_address` 引用；Jolt 的 TU 用原生 ELF TLS 定义同一个 `sInstance`，包装变量始终无定义。共享库链接允许 UND，所以链接期不报错，运行时 `dlopen` 才失败 | toolchain 全局 `-fno-emulated-tls`（bionic API 21+ 支持 ELF TLS）；`readelf -Ws <so> \| grep emutls` 应无 UND。建议 CI 对共享库加 `-Wl,--no-undefined` 把这类问题挡在链接期 |
| 改了 toolchain 的 `_z_compile_flags` 却不生效 | 它走 `CMAKE_<LANG>_FLAGS_INIT`，只在首次配置时初始化 cache；已有构建树里 `CMAKE_CXX_FLAGS` 保留旧值 | 改 flags 后删除 `build/android-arm64` 重新 configure（本来 flags 变了也要全量重编） |
| 第二次启动闪退：`dlopen failed: TLS symbol "(null)" ... using IE access model` | mimalloc 的 CMake 默认给自己加 `-ftls-model=initial-exec`，生成 IE 型 TLS 重定位（`R_AARCH64_TLS_TPR`）；NativeActivity 是 dlopen `.so`，Android linker 拒绝 IE 模型 | toolchain 里 `set(MI_LOCAL_DYNAMIC_TLS ON CACHE BOOL ... FORCE)`，启用 mimalloc 自带的 dlopen 兼容开关；`readelf -r <so>` 应只剩 `R_AARCH64_TLSDESC` |
| 启动闪退：`Failed to initialize system 'ProjectInfo', rolling back` | `AssetIsDirectory()` 只用 `AAssetManager_openDir()` 判目录，部分 Android 版本对普通文件也返回非空 AAssetDir，APK 里的 `.zproject` 被建成空目录，文件内容没落盘 | `AndroidMain.cpp` 改为先用 `AAssetManager_open()` 试探（能打开即文件）；打包脚本加每次变化的 `.zengine_build_stamp` 让覆盖安装重新解压；旧项目目录要先 `rm -rf` |
| `[F] [ZVulkan] vk create device` | `VulkanRHI.cpp` 把 `samplerAnisotropy` / `fragmentStoresAndAtomics` / `independentBlend` / `multiViewport` / `geometryShader` 无条件置 TRUE；移动 GPU 不支持时 `vkCreateDevice` 返回 `VK_ERROR_FEATURE_NOT_PRESENT` | 逐项按 `supported_device_features` 开启；补 VkResult / 扩展列表日志，并在 bindless 失败时去掉 descriptor-indexing 链降级重试 |
| 启动静默退出：`FORTIFY: fseeko: null FILE*` | `DebugDrawFont::LoadFont()` 在 `fopen` 失败时只构造 `std::runtime_error` 而**没有 throw**，随即 `fseek(NULL)` 被 Android libc FORTIFY abort | 字体缺失时发布空白图集并早退；`stbtt_InitFont` 失败同样处理。调试字体是可选资源，缺失不应拖垮整个 player |
| 带内容项目只解出 2/391 个文件，关卡打不开 | `AAssetManager_openDir()` 对嵌套目录的枚举在部分设备上不可靠（对文件返回空目录 / 对真目录返回 nullptr），子目录整棵丢失 | 打包脚本写 `assets/zengine/.zengine_asset_list` 显式清单；`AndroidMain.cpp` 优先按清单逐项 `open()` 解压并为每个文件建父目录，旧包回退到目录遍历 |
| 移动端 Vulkan 永远 headless、不建 swapchain | `VulkanRHI` 用 `GetMainWindow()` 判 headless（移动端无引擎窗口，恒为空），且 `CreateWindowSurface()` 因此早退；`ZPlayer_Boot` 又把 host window 设到 `START_SYSTEM()` 之后 | headless 判定改用 `GetNativeWindowHandle()`（与 DX12/Metal 一致）；host window 提前到 `START_SYSTEM()` 之前；`CreateWindowSurface()` 在 Android/OHOS 跳过 `GetMainWindow()` 检查，由 `CreateVulkanSurface` 的 Android 分支用 `GetHostWindowHandle()` 建 `VkSurfaceKHR` |
| IBL / 相机 / 字体全部走默认值，画面无内容 | `ConfigManager` 从 `CommandSystem::getConfigFilePath()` 取 ini，移动端默认是 `/system/bin/ZEditor.ini`；`CommandSystem::Initialize()` 又无条件覆盖 `ZPlayer_Boot` 写入的宿主预设 | 把 `engine/configs/deployment/ZEditor.ini` 打进项目镜像；`ZPlayer_Boot` 把 ini 路径指向项目根；`CommandSystem::Initialize()` 改为「命令行 > 宿主预设 > 默认」，不再覆盖。修后 14 张 IBL 全部加载成功 |

## 10. 已知限制

- **空世界包**：`projects/DeviceSmoke` 故意不写 `startup_level`，`Build/Android/Bundles`
  为空。`PlayerShell::PreparePackagedRuntime()` 对找不到打包内容是宽容的，引擎仍会
  完整 boot（Vulkan swapchain / 帧循环可验），但没有关卡内容。要出带内容的包，
  仍需在带 GPU 的桌面 ZEditor 里跑 `bundle.build android` / `asset.cook android`。
- **无 GUI 的资源打包入口缺失**：`-batchmode` 目前只有 LuaMemPreview / SpineCook 两个
  套件，`bundle.build` 是编辑器内控制台命令。若要把移动端做成一等公民，应补一个
  headless 的 AssetBundle suite。
- **没有 Android CI**：`.github/workflows/` 里没有 Android job，静态自检
  `scripts/check_mobile_packaging.py`（61 项）只查一致性。本文这条链目前是手工
  验证，建议补一个 aarch64 job 防止腐烂。
- **真机（部分验证）**：APK 已装到设备，冷启动共暴露两个 TLS 缺陷，均已修复并
  覆盖安装：① `dlopen failed: cannot locate symbol "__emutls_v._ZN3JPH13ProfileThread9sInstanceE"`
  （emulated TLS 与 Jolt 的 ELF TLS 不一致）；② `TLS symbol "(null)" ... using IE access model`
  （mimalloc 的 initial-exec TLS 模型不被 dlopen 接受）。见第 9 节。
  ③ 让日志落盘后（`android_main` 把 `XDG_STATE_HOME` 指到 `externalDataPath`，
  并用 `run-as` 读 `/sdcard/Android/data/<pkg>/files/ZEngine/logs/`）定位到第三个缺陷：
  `AssetIsDirectory()` 只用 `AAssetManager_openDir()` 判目录，部分 Android 版本对普通
  文件也返回非空 AAssetDir，`.zproject` 被建成空目录 → `no .zproject found` →
  `ProjectInfo` 初始化 fatal。改为先用 `AAssetManager_open()` 试探；打包脚本另加
  每次变化的 `.zengine_build_stamp` 强制覆盖安装后重新解压（旧目录需先清）。
  ④ 真机**完整 boot 并加载真实关卡成功**（13:23）：`vkCreateDevice` 通过（VulkanRHI 把
  5 个 feature 改为按设备能力开启，并在 bindless 失败时降级重试）；`DebugDrawFont` 补了
  空白图集早退，避免 `FORTIFY: fseeko: null FILE*` abort；打包脚本写显式文件清单，
  `AndroidMain.cpp` 按清单解压（`AAssetManager_openDir()` 对嵌套目录不可靠，曾只解出
  2/391 个文件）。用 `engine/ZGameSmoke.zproject` + `engine/asset/`（52 MB，48 个
  `.zasset`）作项目镜像打进 APK 后日志：
  `extracted 391 asset files` / `All systems initialized successfully` /
  `loading level: asset/level/1-1.scene` / `NavMesh::Build: 1014/1024 walkable cells` /
  `OpenScene: loaded` / `GameInstance: level loaded` / `PlayerController possessed object 1` /
  `ZPlayer: booted` / `ZPlayer: surface resized to 2592x1220`，全程无 `[F]`，进程持续存活。
  再把 VulkanRHI 的 headless 判定改成 `GetNativeWindowHandle()`、把 host window 提前到
  `START_SYSTEM()` 之前、并让 `CreateWindowSurface()` 在移动端不因无 GenericWindow 早退后，
  `vkCreateAndroidSurfaceKHR` 路径可用、物理设备选择通过。present 链路是通的 ——
  无 `vkQueuePresentKHR failed` / acquire 失败，`m_Headless=false` 后 `CreateSwapchain`
  与 `vkQueuePresentKHR` 都执行。
  ⑤ 补全局配置后内容全部加载成功（13:51）：把 `ZEditor.ini` 打进项目镜像，
  `ZPlayer_Boot` 将 `CommandSystem::getConfigFilePath()` 指向项目根的 ini，并修
  `CommandSystem::Initialize()` 不再无条件把宿主预设重置成 `/system/bin/ZEditor.ini`。
  日志：`Configuration file: .../zengine_project/ZEditor.ini`、irradiance/specular 各
  6 张 + BRDF LUT 全部 `TRUE`，`null RHIImageView` 消失，无 `[F]`，关卡加载、
  `RenderSystem: Game / Render / RHI parallel dispatch`、进程持续存活。
  但 `screencap` 仍抓到全黑：Vulkan swapchain 可能是独立硬件合成层，截图工具读不到，
  **需设备目视确认**，不要仅凭截图断言「没渲染」。
  静态证据：`readelf -Ws <so> | grep emutls` 无 UND 项，`readelf -r <so>` 的 TLS
  重定位只剩 161 个 `R_AARCH64_TLSDESC`（无 IE/LE 型）。
- 这条链路**不替代** `zbuild_android.py`：在 x86_64 开发机上仍应走标准 Gradle 链。
