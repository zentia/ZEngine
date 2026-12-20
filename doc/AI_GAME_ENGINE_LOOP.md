# AI 游戏引擎编排闭环（设备侧 / 手机专用）

约束：**只有手机**。没有构建主机，设备上没有 Blender、RenderDoc Python 模块、NDK、aapt2/android.jar（这些只在 `workbuddy-android` 的 `dl/` 构建机上，没打进 APK）。所以闭环收敛为：

> **手机负责"AI 编排 + 运行"，编译和出包交给 GitHub Actions 云端。**

WorkBuddy CLI 是编排者，`.mcp.json` 注册设备侧 MCP server，两个脚本只依赖 proot 自带的 **Node 22**。这一层不改两个仓库的 APK 构建。

## 分工

| 位置 | 做什么 |
| --- | --- |
| 手机 / workbuddy-android | CLI 改 spec JSON、TypeScript 脚本、关卡 YAML、shader 源；跑本地校验；触发 CI；下载产物到 `/sdcard/Download`；WebView 看效果 |
| GitHub Actions | 编译 `.so` / Emscripten wasm、打 APK、上传 artifact |

CLI 在 proot 里以 `/root/workspace` 为工作目录（宿主 `persist/workspace`），`/sdcard` 已挂进容器（`Boot.java:273,277`）。把本仓库放到 `/root/workspace/zengine` 并从那里启动 CLI，就会自动加载 `.mcp.json`。

## 准备

- Node 22：workbuddy-android 的 proot 自带，无需安装
- GitHub token：放到 `/root/workspace/.github-token`（或环境变量 `GITHUB_TOKEN`），需 `actions: write`；**不要写进仓库**
- 项目级 MCP 首次连接需批准，非交互模式用 `--settings '{"enableAllProjectMcpServers": true}'`

## 闭环

1. **AI 改文本**：`projects/WanderingBlade/art/spec/*.json`、`Scripts/*.ts`、关卡 YAML、shader 源。
2. **本地校验**（纯文本，秒级）：
   ```sh
   node scripts/ai_loop.mjs
   ```
   输出 `{"status":"ok","steps":["validate"],"validate":{"specs":[...],"scripts":[...]}}`；spec JSON 坏了会 `"status":"failed"` 并列出错误。
3. **触发云端构建**：
   ```sh
   node scripts/ai_loop.mjs --trigger                    # 校验后触发出包 workflow
   node scripts/ai_loop.mjs --trigger-only --ref main     # 跳过校验直接触发
   ```
   或直接让 CLI 调 MCP 工具 `mcp__zengine-device__trigger_build`（`validate_project`、`project_root` 同理）。
4. **看结果、迭代**：CI 产物下载到 `/sdcard/Download`；用 CLI 读运行日志、把结论回写 spec / TS / shader，回到第 1 步。

`scripts/device_mcp.mjs` 是 stdio MCP server，把 `ai_loop.mjs` 的两个函数包装成 `validate_project` / `trigger_build` / `project_root` 三个工具，只用 Node 内置模块。

## 让 CLI 接管

```sh
codebuddy --settings '{"enableAllProjectMcpServers": true}' -p \
    "校验 ZEngine 工程文本，改 planet.json 的 relief_scale，然后触发 CI 构建"
```

固定 MCP 集合用 `--mcp-config ./.mcp.json --strict-mcp-config`。

在设备上，workbuddy-android 的 CLI 已启用 `--auth password`：调 `/api/v1/*` 要带 `gateway_session` Cookie 或 `Authorization: Bearer <password>`（密码由 CLI 启动时生成，App 首次自动登录并保存 30 天会话）。

## 阶段 1：Godot Web 导出（推荐主线）

按"手机版 AI 游戏引擎"选型，引擎侧用 `games/wuxia` 的 Godot 4.3 工程（GL Compatibility、纯文本 GDScript / `.tscn`），AI 侧仍是 WorkBuddy CLI。这一步**不改 `workbuddy-android` 的 APK 构建**。

- `games/wuxia/export_presets.cfg` 新增 `Web` preset
- `.github/workflows/build_godot_web.yml`：`workflow_dispatch` → 云端 Godot 4.3 headless 导出 Web 产物 → `upload-artifact`（`wanderingblade-web-<run_number>`）
- `scripts/godot_web_serve.mjs`：设备侧 Node 静态服务（默认目录 `/sdcard/Download/DSH-Go/godot-web`、端口 18082），带 COOP/COEP 头供 wasm 多线程使用

闭环：

1. `node scripts/ai_loop.mjs --trigger-only --workflow build_godot_web.yml`
2. Actions 下载 artifact 并解压到 `/sdcard/Download/DSH-Go/godot-web`
3. `node scripts/godot_web_serve.mjs`（可用 `/api/v1/process/*` 常驻）
4. WebView 打开 `http://127.0.0.1:18082/` —— `MainActivity.routeUrl` 把本机地址留在 WebView 内
5. AI 改 `scripts/*.gd` / `scenes/*.tscn` → 重导 `.pck` → 替换 → reload

下一步才是单 APK 合并（Godot `.so` + `.pck` + dex 并入 `workbuddy-android/build.sh`，锁 `targetSdk=28`、双 Activity）。

## 出包 workflow

`.github/workflows/build_device_artifact.yml` 是设备侧 `--trigger` / MCP `trigger_build` 的默认目标：

- `on: workflow_dispatch`，`config` 可选 debug / release / relwithdebinfo，默认 release
- `ubuntu-24.04-arm` 上装 emsdk + ninja，`emcmake cmake --preset web_ninja_<config> -DPAPI_TYPE=quickjs`，构建 `ZWebLauncher`
- 收集 `ZWebLauncher.html/.js/.wasm` 并 `upload-artifact`，产物名 `zengine-web-<config>-<run_number>`，保留 14 天

在 Actions 页面把产物下载到 `/sdcard/Download`，由设备上的本地 HTTP 服务托管、WebView 打开即可。首次运行若 Emscripten 链接或子模块编译失败，按 Actions 日志调整 configure 参数。

## 已知边界 / 下一步

- 这版出的是 **Web 静态产物**，`ZWebLauncher` 目前只是验证 WebGL2 上下文与链接图的最小宿主，不是完整游戏（见 `engine/Source/WebLauncher/CMakeLists.txt`）。要让 Web 版跑起 WanderingBlade，还需把游戏工程加载接进去。
- 要拿到**可安装 APK**，需再加一个 android job：依赖 `scripts/build_android_aarch64_apk.py` 要求的 `libZGameAndroid.so`、NDK r27 的 `libc++_shared.so`、platform-34 的 `android.jar`、aapt v1 / zipalign / apksigner 和 `projects/DeviceSmoke` 工程，比 Web 线重得多。
- 设备侧跑不了 Blender 生成 glb 与 RenderDoc 截帧分析（`renderdoc-mcp` 需要 `renderdoc.so` Python 模块）；这两件事要么放进 CI，要么暂不做。
- 这是"改文本 → 云端出包 → 运行 → 再改文本"的**离线迭代**，不是运行时 AI 推理。要做运行时 AI，下一步是让 QuickJS/TS 脚本层通过本地 HTTP 调编排接口。

上一版的 `ai_loop.py`（Blender + 本地打包）只适用于构建主机，已由 `ai_loop.mjs` 取代；主机侧的重活以后可单独恢复。
