# 变异 harness 的基线欠账（决策：B，先不动）

> 2026-11-04 登记。**结论：暂不修改其余 harness（决策 B 维持）。**
> 同日晚些时候：4 条 `AX/AW` 失败已定位并修复，§4 四步验收已执行完毕 —— **见 §10**。
> 本文 §1–§9 是当时的决策快照。**§5 已做出决定：d.ts 快照补 3 个 harness，
> Windows 超时护栏暂缓 —— 见 §10.7**；除此之外决策 B 不变。

## 1. 结论与清单

| 项 | 结论 |
| --- | --- |
| 决策 | **B**：不改其余 47 个 harness，也不碰 `AX14/AX15/AX16/AW1` |
| 当前影响面 | **47 / 48** 个 `.mutate*.py` 的结论不可信（基线脏时） |
| 已修 | 仅 `.mutate_ec.py`（slice 59 专用） |
| 恢复条件 | 那 4 条 `AX/AW` 失败转绿 ⇒ `UnityParitySmokeTest.exe` rc = 0 ⇒ 47 个自动恢复有效 |
| 恢复后仍欠 | d.ts 快照保护、Windows 超时护栏（见 §5） |
| 分工 | 代码/文档由 AI 写；**编译、测试、变异运行一律由用户执行** |

⚠️ **更正上一轮的数字**：此前口头报的「35/48 是 rc-based」是粗筛低估（条件写成了
`run(<EXE>)` 或 `rc.*== 0` 的字面匹配，漏掉了 `run(A) | run(B) == 0` 这类写法）。
按「含 `NOT CAUGHT` 且**不含** `FAIL_RE`」重新精确统计：**47 个 rc-based，1 个已修**。

## 2. 环境事实

`UnityParitySmokeTest.exe` 当前基线：`3517 checks, 4 failures`，4 条恒为：

| FAIL id | 门 |
| --- | --- |
| `AX14` | the engine authors the probe asset |
| `AX15` | and it is on disk |
| `AX16` | Resources.Load reads the asset back |
| `AW1` | a synthetic wav clip exists on disk |

来源在 `UnityParitySmokeTest.cpp` 约 8771 / 8773 / 8777 / 8404 行，属另一个会话的
Resources probe / 合成 wav 切片，与 Joint 无关。**48 个 harness 全部跑这个 exe。**

## 3. 为什么 rc-based 在脏基线上必然假绿

```
基线 rc = 1（4 条已知失败）
判据：if rc_parity == 0 and rc_comp == 0: "NOT CAUGHT"  else: "caught"
  ⇒ rc 恒为 1 ⇒ 任何变异体（含 no-op、含编译后行为完全没变的）都被报成 caught
```

这是**逻辑上的必然**，不是概率问题。所以脏基线期间的任何「N/N killed」都不构成覆盖率证据。
正确判据是「有没有冒出基线集合里没有的 FAIL id」，参考实现见 §6。

## 4. 恢复条件与验收判据（由用户执行）

| 步骤 | 命令 / 观察点 | 通过条件 |
| --- | --- | --- |
| 1 | 跑 `UnityParitySmokeTest.exe` | 汇总行 `0 failures`，且**没有** `AX14/AX15/AX16/AW1` |
| 2 | 跑 `ScriptComponentSmokeTest.exe` | 失败 0 项 |
| 3 | 抽查任一旧 harness 的**基线**（未变异源码） | 输出里出现 `>>> NOT CAUGHT <<<` 或等价的"基线通过"信号 |
| 4 | 再跑该 harness 的一轮变异 | 至少有一个变异体被判 `NOT CAUGHT`（等价/未被覆盖），或全 killed 但每条都能对上专属 FAIL id |

⚠️ 第 3 步是关键：**基线自身必须被判"没被抓住"**。若基线仍被报成 caught，说明 exe 还是脏的，
后面所有结论继续作废。

## 5. 基线修绿之后仍然欠的两项保护

这两项与基线干净与否无关，属于 harness 自身的可变状态管理，B 方案暂不补：

| 欠账 | 症状 | 后果 |
| --- | --- | --- |
| **d.ts 是第二份可变状态** | 改脚本发布面的变异体 `regen_dts()` 把**变异后**的 `zengine.d.ts` 留在盘上；后续 `NEED_DTS=False` 的变异体不刷新 | `EC40a/EC41/EC42/EC46` 成片恒红 ⇒ **存活**的变异体被伪装成 caught |
| **Windows `subprocess.run(timeout=N)` 超时不生效** | 超时后 kill 直接子进程，再 `communicate()` 一次；孙进程继承 stdout 句柄时这次调用永不返回 | 单个变异体可挂十几分钟（实测 ECM20 卡 19 分钟），且超时不算失败 |

修法要点（照抄 `.mutate_ec.py` 即可，**不要"重跑生成器"还原 d.ts** —— 那个 exe 是用变异后
头文件编出来的，非 DTS 变异体不会重建它，越刷越脏）：

- 基线时快照三份 d.ts 的**字节**，每个变异体 `finally`（含 SIGTERM 处理器）逐字节写回。
- 用 `Popen` + `communicate(timeout)`；超时后 `kill() + wait()`，**不再碰管道**；超时判
  `harness error (hung)` 且**不计入 killed**。

## 6. 参考实现索引（`.mutate_ec.py`）

行号会随编辑漂移，**以函数名为准**。

| 函数 / 常量 | 当前行 | 作用 |
| --- | --- | --- |
| `BASELINE` / `FAIL_RE` | 74 / 75 | 基线 FAIL-id 集合与提取正则 |
| `DTS_CLEAN` | 81 | 三份 d.ts 的干净字节 |
| `snapshot_dts_clean()` / `restore_dts_clean()` | 167 / 175 | 快照与写回 |
| `_capture(argv, cwd, timeout)` | 228 | 不会挂死的带超时执行 |
| `run(exe, baseline=None)` | 248 | 返回 `(rc, fail_ids, has_summary, new_ids)` |
| `build_and_run()` | 353 | 只认**新增** FAIL id 的判据 |
| `lock_is_stale()` | 571 | 陈旧锁检测（PID 存在性 + 6 小时年龄兜底） |
| `main()` 里 `=== baseline (clean sources) ===` | 641 | 基线采集 + 连跑两次的稳定性自检（顺带当 no-op 自检） |

## 7. 受影响文件清单（47 个，rc-based）

```
.mutate_ac.py    .mutate_am.py    .mutate_anim.py  .mutate_au.py    .mutate_bc.py
.mutate_cc.py    .mutate_cjoint.py .mutate_cl.py   .mutate_cm.py    .mutate_co.py
.mutate_col.py   .mutate_config.py .mutate_cp.py   .mutate_dg.py    .mutate_fr.py
.mutate_fx.py    .mutate_gz.py    .mutate_ip.py   .mutate_iv.py    .mutate_joints.py
.mutate_lm.py    .mutate_lu.py    .mutate_me.py   .mutate_mesh.py  .mutate_mf.py
.mutate_ml.py    .mutate_na.py    .mutate_nc.py   .mutate_ol.py    .mutate_pf.py
.mutate_pl.py    .mutate_pm.py    .mutate_pp.py   .mutate_qe.py    .mutate_rb.py
.mutate_rbody.py .mutate_re.py    .mutate_rv.py   .mutate_sc.py    .mutate_sd.py
.mutate_sf.py    .mutate_tc.py    .mutate_te.py   .mutate_vec.py   .mutate_vq.py
.mutate_vt.py    .mutate_ww.py
```

复算命令（只读，不构建）：

```bash
cd /e/Engine/ZEngine
for f in .mutate*.py; do
  if grep -q "NOT CAUGHT" "$f" && ! grep -q "FAIL_RE" "$f"; then echo "$f"; fi
done | wc -l
```

## 8. 待验证项 / 未完成

- ~~`AX14/AX15/AX16/AW1` 何时转绿~~ → **已转绿，见 §10**（根因不是 probe 切片本身，是 Low IL 进程写不了 `%TEMP%`）。
- ~~基线转绿后，§4 的四步验收尚未执行~~ → **已执行，见 §10**。
- **§5 已决定（见 §10.7）**：d.ts 字节快照**已补**到 3 个会刷 d.ts 的 harness；
  Windows 超时护栏**暂缓**（涉及 48 个文件 / 129 处调用，只在异常超时路径触发）。
- 本文未修改任何 harness 代码（§10 改的是两个 smoke test 夹具，不是 harness）。

## 9. 本轮产出 / 未完成 / 建议下一步

| 段 | 内容 |
| --- | --- |
| 本轮产出 | 本文（B 决策、精确影响面 47/48、恢复条件、验收判据、参考实现索引、受影响清单） |
| 未完成（登记当时） | 4 条 `AX/AW` 失败仍红；47 个 harness 结论仍不可信；§4 验收未跑 —— **均已闭环，见 §10** |
| 建议下一步 | §4 已验收；§5 已决定并部分落地（§10.7）；若某个 harness 真挂住，按 `.mutate_ec.py::_capture` 只改它一个 |

---

## 10. 落地记录 · 基线恢复与 §4 验收（2026-11-04）

### 10.1 根因（与 Joint 切片和 probe 逻辑都无关）

两个 smoke test 都往 `std::filesystem::temp_directory_path()` 现写 probe 文件
（`UnityParitySmokeTest.cpp` 的 `zengine_resources_probe.scene` /
`zengine_audio_parity_tone.wav`；`ScriptComponentSmokeTest.cpp` 的临时工程）。

本机 dev build 以**低完整性级别（Low IL）**运行，只能写带 `Low Mandatory Level`
标签的目录：`AppData\LocalLow\ZEngine\Logs`（BqLog 写得进去）和整个
`E:\Engine\ZEngine\build` 树都带该标签，而系统 `%TEMP%`
（`AppData\Local\Temp`，默认 Medium IL）没有。实测 PowerShell / .NET（High IL）
在 `%TEMP%` 里建同名文件成功、ACL 也是当前用户 FullControl —— 不是目录权限坏，
是**进程 IL 与目录标签不匹配**。

后果：`fopen` / `ofstream` 一律失败 ⇒ `WriteObjectsToYaml` 返回 false、
`Resources.Load` 读不到、`BakeTestClip` 返回空 ⇒ 4 条恒红、基线 rc=1。
`ScriptComponentSmokeTest.exe` 因同一原因在 stage 阶段 FATAL、**rc=77**（§4 第 2 步
原先也过不了）。把 `TMP/TEMP` 指到 build 树下时两个 exe 立刻全绿，据此定位。

### 10.2 修复（不动任何 harness、不动任何断言）

给五个 smoke test 各加一个 `EnsureWritableTempDir(argv[0])`，在 `main()` 最开头
（后三个是 §10.5 复盘后补的）：

1. 往系统 temp 写一个 probe 文件探测可写性；可写就原样返回。
2. 不可写则取 exe 同目录（build 树）下的 `_smoke_tmp`，`create_directories` 并验证，
   再用 `_putenv_s("TMP"/"TEMP")`（POSIX 侧 `TMPDIR` / `setenv`）重定向进程内环境。
3. 后续所有 `temp_directory_path()` / `GetTemporaryCachePath()` 自动落到该目录。

改动文件：

- `engine/Source/Runtime/Function/Framework/Test/UnityParitySmokeTest.cpp`
- `engine/Source/Runtime/Scripting/ScriptVM/Test/ScriptComponentSmokeTest.cpp`
- `engine/Source/Runtime/Scripting/ScriptVM/Test/ScriptVMSmokeTest.cpp`
- `engine/Source/Runtime/Scripting/ScriptVM/Test/ScriptComponentPrefabTest.cpp`
- `engine/Source/Runtime/Scripting/ScriptVM/Test/ScriptHmrSmokeTest.cpp`

基线修复阶段 47 个 harness 一行未改（§10.7 补 d.ts 快照时才动了其中 3 个）；
没有放宽或删除任何断言；checks 反而从 **3517 涨到 3579**
（原本被 `if (clip_path.empty()) return;` / `if (first == nullptr) return;` 提前跳过
的 62 条现在真的跑到了）。

### 10.3 §4 四步验收结果

均在**系统默认 `TMP/TEMP`、无外部环境变量**下执行；两个 exe 串行跑。

| 步 | 判据 | 结果 |
| --- | --- | --- |
| 1 | `UnityParitySmokeTest.exe` 汇总 `0 failures`、无 4 条 AX/AW | **PASS** — `rc=0`，`3579 checks, 0 failures` |
| 2 | `ScriptComponentSmokeTest.exe` 失败 0 项 | **PASS** — `rc=0`，`总计 210 项检查，失败 0 项`（修复前 `rc=77`） |
| 3 | 旧 harness 在未变异源码上输出 `>>> NOT CAUGHT <<<` | **PASS** — 导入 `.mutate_ac.py` 调 `build_and_run()`，两个 exe 均 rc=0，判据输出 `NOT CAUGHT` |
| 4 | 该 harness 跑一轮变异 | **PASS** — `py .mutate_ac.py ACM04` ⇒ `1/1 caught`；FAIL id 专属且对得上：`AC7`/`AC8`（Hermite 切线 dt 缩放）、`W1`（曲线端到端）；源码已还原 |

验收后重新编译恢复未变异基线并复验：`BUILD_RC=0/0`、`EXE_RC=0/0`，仍是
`3579 checks, 0 failures` / `210 项检查，失败 0 项`。

### 10.4 结论与剩余欠账

- **决策 B 基本维持**：基线修复阶段 47 个 rc-based harness 一行未改；基线转绿后
  它们按原判据 `(rc_parity | rc_comp) == 0` 自动恢复有效，无需逐个修。已抽查
  `.mutate_ac.py` / `.mutate_am.py` 两个 harness 的未变异基线均为 `NOT CAUGHT`、
  三个 exe 全 rc=0；**未全量复跑 47 个**。§10.7 只为补 d.ts 快照动了其中 3 个。
- **§5 两项保护已做出决定，见 §10.7**：d.ts 字节快照已补，Windows 超时护栏暂缓。
- 注：两个 exe **并行**运行会偶发 Jolt `No jobs available` 断言（各 +1 failure，
  变成 `2 failures`）；串行跑即消失。是线程池抖动，不是基线脏。

---

### 10.5 补记 · 复盘 harness 实际引用的 exe（同日）

复盘 47 个 harness 引用的 exe 后发现，§10.2 起初只覆盖了其中两个：

| exe | 被引用次数 | 默认环境 | 处置 |
| --- | --- | --- | --- |
| `UnityParitySmokeTest.exe` | 48 | 已修 → rc=0 | §10.2 |
| `ScriptComponentSmokeTest.exe` | 32 | 已修 → rc=0 | §10.2 |
| `ScriptVMSmokeTest.exe` | 11 | **rc=1**，`[FAIL] G1 临时模块目录可写` | **已补修** |
| `ScriptTsChainSmokeTest.exe` | 4 | rc=0，31 项 0 失败 | 无需改 |

`ScriptVMSmokeTest.cpp:470` 的 `js_root` 也建在 `temp_directory_path()` 下，
`WriteTempModule()` 写不进去 ⇒ G1 恒红。已按 §10.2 同一手法补
`EnsureWritableTempDir`（该 exe 原本是 `int main()` 无参，改成带 `argv`），
重编后 `rc=0`、`总计 121 项检查，失败 0 项`。抽查依赖它的 `.mutate_am.py`：
三个 exe 全 rc=0、未变异基线 `NOT CAUGHT`。依赖它的 11 个 harness 是
`.mutate_am/bc/cl/fr/gz/lu/nc/sf/vec/vt/ww.py`。

**另外两个同根因的 exe（不被 47 个 harness 引用）—— 已一并补齐**：

- `ScriptComponentPrefabTest.exe` — 修复前 `rc=77`，stage 阶段 `FATAL: 读不到/写不出 HostedMover.ts`
- `ScriptHmrSmokeTest.exe` — 修复前 `rc=1`，`[FAIL] H3/H4/H5`（HMR 回落与 accept）

两者在把 `TMP/TEMP` 指到 build 树后都变 `rc=0`，确认是同一个 Low IL / `%TEMP%`
问题，不是功能回归。已按同一手法补 `EnsureWritableTempDir`
（`ScriptHmrSmokeTest.cpp` 原本是 `int main()` 无参，改成带 `argv`），重编后均 rc=0。

---

### 10.6 全量复验（系统默认 TMP/TEMP、无外部环境变量、串行）

| exe | rc | 汇总 |
| --- | --- | --- |
| `UnityParitySmokeTest` | 0 | `3579 checks, 0 failures` |
| `ScriptComponentSmokeTest` | 0 | `210 项检查，失败 0 项` |
| `ScriptVMSmokeTest` | 0 | `121 项检查，失败 0 项` |
| `ScriptTsChainSmokeTest` | 0 | `31 项检查，失败 0 项` |
| `ScriptComponentPrefabTest` | 0 | 无 FAIL / FATAL 行（原 rc=77） |
| `ScriptHmrSmokeTest` | 0 | `57 checks, 0 failures`（原 rc=1） |

六个 exe 全部 `rc=0`、FAIL/FATAL 行 0 条 ⇒ **Low IL / `%TEMP%` 这条线闭环**。
§4 四步验收的结论不受影响（那四步在补这两个 exe 之前已跑完）。

注：`EnsureWritableTempDir` 在 5 个测试二进制里各有一份（彼此不链接，无冲突）；
若后续要收敛重复，可抽成公共 header，但不是当前必要项。

---

### 10.7 §5 决定：d.ts 快照已补，Windows 超时护栏暂缓（2026-11-04）

**先纠正一个数字**：此前说的"22 个 harness 含 d.ts 逻辑"是把注释里出现 `d.ts`
字样也算进去了。精确统计：真正会 `regen_dts()` 的只有 **4 个**文件，其中
`.mutate_ec.py` 已修，剩下 3 个是 `.mutate_cjoint.py` / `.mutate_config.py` /
`.mutate_joints.py`。它们的 `DTS_PATHS` 完全一致（3 份 `zengine.d.ts`）。

污染路径是确定的：`build()` 用**变异后**的 `ScriptTsChainSmokeTest.exe` 刷 d.ts，
循环里只还原源码、不还原 d.ts，只在整轮收尾 `build(refresh_dts=True)` 刷回 ⇒
中间所有 `NEED_DTS=False` 的变异体都读脏 d.ts，脚本门禁恒红 ⇒ 存活变异体被
伪装成 caught。

**决定一：补 d.ts 字节快照（已落地，3 个文件）**

照 `.mutate_ec.py` 的语义，但用更省的自愈形式：

- 加 `DTS_CLEAN` + `snapshot_dts_clean()` / `restore_dts_clean()`（逐字节写回，
  不重跑生成器 —— 生成器 exe 是用变异后头文件编的，越刷越脏）。
- `cjoint` / `config` 原本就有基线阶段 `build(refresh_dts=True)`，快照采在它
  **之后**；`joints` 没有基线阶段，循环前先 `regen_dts()` 再快照。
- `build_and_run()` 开头调 `restore_dts_clean()`，保证每个变异体开始前 d.ts 是
  干净基线；NEED_DTS 的变异体之后仍会 regen 出供自己用的（变异后）d.ts，
  下一个变异体开头又写回。中途被 kill 也能自愈：下次启动重新 regen + 快照。

未改 `finally` / 信号处理器，改动共 3 处 × 3 文件。

验证：

- `py -m py_compile` 3 个文件通过，lints 无错。
- 零编译调用链检查：人为污染第一份 d.ts 后调 `build_and_run()`，三个 harness
  在 `build` 被调用时都已恢复干净（`restored_before_build=[True]`），盘上三份
  d.ts 字节与基线一致。
- 实跑 `py .mutate_config.py CFM30`（改 `ScriptBinding.cpp` 发布面）：
  `1/1 killed`，FAIL id 专属（`CF42` / `CF46`），源码与三份 d.ts 均还原，
  git 无残留改动。

**决定二：Windows 超时护栏暂不全量补（登记为已知风险）**

1. 暴露面完全不同：48 个 harness 里共 129 处
   `subprocess.run(..., timeout=N, capture_output=True)`，且**没有共享模块**
   （48 个文件各自 `import subprocess`）。全量替换等于重写所有 harness，
   直接推翻决策 B，而每个 harness 的 build/run 结构都不一样，回归风险远大于收益。
2. 严重性不同：d.ts 污染是**常态路径且直接产出错误结论**（假绿）；超时挂住是
   **异常路径**（正常变异不超时），只会拖时间，不会把存活变异体判成 caught。
3. 已有止损：`.mutate_ec.py::_capture()` 是现成参考实现（`Popen` +
   `communicate(timeout)`，超时后 `kill()+wait()` 且**不再碰管道**，判
   `harness error (hung)` 且不计入 killed），§6 有函数索引。将来哪个 harness
   真挂了，按它**只改那一个**即可，不必铺开到 48 个。

**决策 B 的准确表述**：47 个 harness 中只有 3 个因补 d.ts 快照被改动；
其余 44 个仍一行未改。
