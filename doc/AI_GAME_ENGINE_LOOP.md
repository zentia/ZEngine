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
   node scripts/ai_loop.mjs --trigger                    # 校验后触发
   node scripts/ai_loop.mjs --trigger-only --workflow build_android.yml --ref main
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

## 已知边界 / 下一步

- 目前 zengine 唯一支持 `workflow_dispatch` 的是 `packaged_player_e2e.yml`（Windows 上的打包玩家 E2E，**不产出可下载 artifact**）。因此现在的 `--trigger` 验证的是"手机 → CI"链路；要拿到可安装包，需新增一个出包 workflow（`ubuntu-24.04-arm` 上跑 `scripts/build_android_aarch64_apk.py` 或 Emscripten 构建 + `upload-artifact`）。
- 设备侧跑不了 Blender 生成 glb 与 RenderDoc 截帧分析（`renderdoc-mcp` 需要 `renderdoc.so` Python 模块）；这两件事要么放进 CI，要么暂不做。
- 这是"改文本 → 云端出包 → 运行 → 再改文本"的**离线迭代**，不是运行时 AI 推理。要做运行时 AI，下一步是让 QuickJS/TS 脚本层通过本地 HTTP 调编排接口。

上一版的 `ai_loop.py`（Blender + 本地打包）只适用于构建主机，已由 `ai_loop.mjs` 取代；主机侧的重活以后可单独恢复。
