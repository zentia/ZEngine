"""本地 Hunyuan3D-2.1 生成后端（WSL 侧调用封装）。

把「混元图生 3D / 文生 3D」从 WorkBuddy 云端短时 token 能力，切换到本机 WSL
里的开源 Hunyuan3D-2.1 shape-only 本地推理。脚本本体在
D:/vllm/.workbuddy/scripts/{generate_3d,text_to_3d}.py，必须在 WSL 内以
root 身份执行（venv / 源码 / 模型缓存都在 /root 下），故本模块只负责拼
`wsl.exe -u root` 命令并透传 stdout。

产物约定：
  * 输出目录（WSL 视角）  /mnt/d/vllm/.workbuddy/outputs/3d
  * 输出目录（Windows 视角） D:/vllm/.workbuddy/outputs/3d
  * 每个资产产出 <name>.glb / <name>.obj / <name>.ply / <name>.stats.json

生成器：
  * generate_3d  —— 图生 3D（--image 一张概念图/物件图）
  * text_to_3d  —— 文生 3D（--prompt 文字，内部 sd-turbo 文生图 → shape）

用法：
  python tools/hunyuan3d_local.py text --prompt "a sword" --name sword --steps 20
  python tools/hunyuan3d_local.py image --image /path/to.png --name hat --steps 30
"""

from __future__ import annotations

import argparse
import json
import os
import subprocess
import sys

# WSL 内脚本路径（Linux 视角）
SCRIPT_DIR_WSL = "/mnt/d/vllm/.workbuddy/scripts"
VENV_PYTHON_WSL = "/root/hy3d-venv/bin/python"

# 降采样脚本（chessboard 自带的，WSL 视角路径）
DECIMATE_SCRIPT_WSL = "/mnt/e/Engine/ZEngine/integration/chessboard/tools/decimate_glb.py"

# 默认目标面数：棋盘装饰物单资产 6 万面以内（对标现网整场景 Tris 58.3k）。
DEFAULT_TARGET_FACES = 60000

# 输出目录：Windows 视角（本脚本运行于 MSYS/Windows）
WIN_OUT_DIR = "D:/vllm/.workbuddy/outputs/3d"
# 输出目录：WSL 视角（传给 WSL 内脚本）
WSL_OUT_DIR = "/mnt/d/vllm/.workbuddy/outputs/3d"

WSL_EXE = "wsl.exe"


def _run_wsl(cmd: str, timeout: int | None = None) -> subprocess.CompletedProcess:
    """以 root 身份在 WSL 内执行一条命令，返回 CompletedProcess。"""
    full = [WSL_EXE, "-u", "root", "-e", "bash", "-lc", cmd]
    return subprocess.run(
        full, capture_output=True, text=True, timeout=timeout,
        encoding="utf-8", errors="replace")


def _sh_quote(value: str) -> str:
    """把值包进单引号，转义内部单引号（bash 单引号内不能直接含单引号）。"""
    return "'" + value.replace("'", "'\"'\"'") + "'"


def _wsl_script(script: str, args: list[str]) -> str:
    """拼出 WSL 内调用脚本的命令串（单引号包裹脚本路径以抗空格）。

    关键：脚本内部用 os.environ.setdefault 强设了失效代理
    http://127.0.0.1:52111，且 sd-turbo 权重已本地缓存——所以必须在调用前
    置 HF_HUB_OFFLINE=1 / TRANSFORMERS_OFFLINE=1，让 huggingface_hub 走本地
    缓存、不碰代理。否则 from_pretrained 的 HEAD 校验会因代理 Connection
    refused 而失败。
    """
    prelude = "export HF_HUB_OFFLINE=1; export TRANSFORMERS_OFFLINE=1; "
    parts = [VENV_PYTHON_WSL, SCRIPT_DIR_WSL + "/" + script]
    parts += args
    return prelude + " ".join(parts)


def generate_image(image: str, name: str, steps: int = 30, **kw) -> dict:
    """图生 3D：--image 必须是 WSL 可见路径（/mnt/d/... 或 /root/...）。"""
    args = ["--image", _sh_quote(image), "--name", name,
            "--steps", str(steps), "--out-dir", WSL_OUT_DIR]
    for key in ("octree_resolution", "guidance"):
        if key in kw:
            args += ["--" + key.replace("_", "-"), str(kw[key])]
    return _invoke("generate_3d.py", args, name, kw.get("target_faces"))


def generate_text(prompt: str, name: str, steps: int = 20, **kw) -> dict:
    """文生 3D：prompt → sd-turbo 文生图 → Hunyuan3D shape。"""
    args = ["--prompt", _sh_quote(prompt), "--name", name,
            "--steps", str(steps), "--out-dir", WSL_OUT_DIR]
    for key in ("octree_resolution", "guidance", "seed", "t2i_model"):
        if key in kw:
            args += ["--" + key.replace("_", "-"), str(kw[key])]
    if kw.get("no_rembg"):
        args += ["--no-rembg"]
    return _invoke("text_to_3d.py", args, name, kw.get("target_faces"))


def _invoke(script: str, args: list[str], name: str,
            target_faces: int | None) -> dict:
    cmd = _wsl_script(script, args)
    print("[wsl] %s" % cmd, flush=True)
    proc = _run_wsl(cmd, timeout=None)  # 首次下载权重可能数分钟
    # 透传 WSL 侧 stdout / stderr
    if proc.stdout:
        print(proc.stdout, end="")
    if proc.stderr:
        print("[wsl-stderr] " + proc.stderr, file=sys.stderr, end="")

    ok = proc.returncode == 0 and "DONE" in (proc.stdout or "")
    stats_path = os.path.join(WIN_OUT_DIR, name + ".stats.json")
    glb_path = os.path.join(WIN_OUT_DIR, name + ".glb")
    result = {
        "ok": ok,
        "returncode": proc.returncode,
        "name": name,
        "glb": glb_path if os.path.isfile(glb_path) else None,
        "stats": None,
    }
    if os.path.isfile(stats_path):
        with open(stats_path, "r", encoding="utf-8") as f:
            result["stats"] = json.load(f)

    # 可选降采样：shape 阶段 octree_resolution=256 会产出 40~80 万面，远超装饰物
    # 6 万面基准，接管理由前压到 target_faces。
    if ok and target_faces and result["glb"]:
        result = _decimate(result, target_faces)
    return result


def _decimate(result: dict, target_faces: int) -> dict:
    """对生成的 glb 做 quadric decimation，产出 <name>.dec.glb 并改指向。"""
    name = result["name"]
    src_glb = result["glb"]  # Windows 路径
    # 转 WSL 路径：D:/x -> /mnt/d/x，E:/x -> /mnt/e/x
    wsl_src = _win_to_wsl(src_glb)
    dec_name = name + ".dec.glb"
    wsl_out = WSL_OUT_DIR + "/" + dec_name
    cmd = "%s %s --in %s --out %s --target-faces %d" % (
        VENV_PYTHON_WSL, DECIMATE_SCRIPT_WSL, _sh_quote(wsl_src),
        _sh_quote(wsl_out), target_faces)
    print("[decimate] %s" % cmd, flush=True)
    proc = _run_wsl(cmd, timeout=None)
    if proc.stdout:
        print(proc.stdout, end="")
    if proc.stderr:
        print("[wsl-stderr] " + proc.stderr, file=sys.stderr, end="")

    dec_win = os.path.join(WIN_OUT_DIR, dec_name)
    if proc.returncode == 0 and os.path.isfile(dec_win):
        result["glb"] = dec_win
        result["decimated"] = True
        result["target_faces"] = target_faces
        # 读降采样后的统计，覆盖 stats（faces/vertices 更新）
        dec_stats = os.path.join(WIN_OUT_DIR, name + ".dec.stats.json")
        if os.path.isfile(dec_stats):
            with open(dec_stats, "r", encoding="utf-8") as f:
                result["dec_stats"] = json.load(f)
    else:
        result["decimated"] = False
        print("[decimate] FAILED (returncode=%s), keep original glb"
              % proc.returncode, file=sys.stderr)
    return result


def _win_to_wsl(path: str) -> str:
    """D:/x/y -> /mnt/d/x/y；E:/x/y -> /mnt/e/x/y。"""
    drive = path[0].lower()
    rest = path[2:].replace("\\", "/")
    return "/mnt/%s%s" % (drive, rest)


def main() -> int:
    ap = argparse.ArgumentParser(description="本地 Hunyuan3D-2.1 生成后端")
    sub = ap.add_subparsers(dest="mode", required=True)

    p_text = sub.add_parser("text", help="文生 3D")
    p_text.add_argument("--prompt", required=True)
    p_text.add_argument("--name", required=True)
    p_text.add_argument("--steps", type=int, default=20)

    p_img = sub.add_parser("image", help="图生 3D")
    p_img.add_argument("--image", required=True)
    p_img.add_argument("--name", required=True)
    p_img.add_argument("--steps", type=int, default=30)

    args = ap.parse_args()
    if args.mode == "text":
        result = generate_text(args.prompt, args.name, args.steps)
    else:
        result = generate_image(args.image, args.name, args.steps)

    if result["ok"]:
        print("OK %s -> %s" % (result["name"], result["glb"]))
        if result["stats"]:
            s = result["stats"]
            print("  vertices=%s faces=%s watertight=%s" % (
                s.get("vertices"), s.get("faces"), s.get("is_watertight")))
        return 0
    print("FAILED %s (returncode=%s)" % (result["name"], result["returncode"]))
    return 1


if __name__ == "__main__":
    raise SystemExit(main())
