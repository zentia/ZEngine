#!/usr/bin/env python3
"""实验：对 Hunyuan3D glb 做朝向摆正实验，渲染对照图。

背景：Hunyuan3D-2.1 shape-only 产物朝向不统一（有的 Y-up 有的 Z-up），
本脚本对每个装饰物做「绕 X 轴 ±90°」两种候选转换，渲染三视角对照，
帮助判断哪个朝向正确。

用法（WSL 内跑）：
  /root/hy3d-venv/bin/python /mnt/e/Engine/ZEngine/integration/chessboard/tools/fix_orientation_experiment.py \
      --out-dir /mnt/e/Engine/ZEngine/integration/chessboard/build/orientation_cmp
"""
import argparse
import os
import subprocess
import sys

import numpy as np
import trimesh

ASSETS = [
    "autumn_maple_tree", "wood_cart", "stone_table", "rock_ledge",
    "swing_animal", "lantern_trunk", "bird_nest", "bamboo_hat",
    "fence_stones", "autumn_leaves",
]

RENDER = "/mnt/d/vllm/.workbuddy/scripts/render_3d_preview.py"


def rotate_x(verts, deg):
    r = np.radians(deg)
    c, s = np.cos(r), np.sin(r)
    R = np.array([[1, 0, 0], [0, c, -s], [0, s, c]], dtype=np.float64)
    return verts @ R.T


def bounds(verts):
    lo = verts.min(axis=0)
    hi = verts.max(axis=0)
    return lo, hi


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--glb-dir", default="/mnt/e/Engine/ZEngine/integration/chessboard/assets/external_meshes")
    ap.add_argument("--out-dir", default="/mnt/e/Engine/ZEngine/integration/chessboard/build/orientation_cmp")
    ap.add_argument("--only", default=None, help="逗号分隔的 asset 列表，只处理这些")
    args = ap.parse_args()

    os.makedirs(args.out_dir, exist_ok=True)
    only = set(args.only.split(",")) if args.only else None

    summary = []
    for name in ASSETS:
        if only and name not in only:
            continue
        glb = os.path.join(args.glb_dir, name + ".glb")
        if not os.path.isfile(glb):
            summary.append((name, "MISSING"))
            continue
        mesh = trimesh.load(glb, force="scene")
        ms = [g for g in mesh.geometry.values() if isinstance(g, trimesh.Trimesh)]
        mesh = trimesh.util.concatenate(ms)
        verts = mesh.vertices.astype(np.float64)

        # 三种候选：原始 / 绕X+90 / 绕X-90
        cands = {"orig": verts, "rotx+90": rotate_x(verts, 90), "rotx-90": rotate_x(verts, -90)}
        line = [name]
        for label, v in cands.items():
            lo, hi = bounds(v)
            size = hi - lo
            # 记录 Y 轴占比（越小越"扁平落地"）
            yfrac = size[1] / max(size.max(), 1e-9)
            line.append(f"{label}:X={size[0]:.2f}Y={size[1]:.2f}Z={size[2]:.2f}(yfrac={yfrac:.2f})")
            # 导出临时 glb 并渲染
            tmp = os.path.join(args.out_dir, f"{name}_{label}.glb")
            out_mesh = trimesh.Trimesh(vertices=v, faces=mesh.faces, process=False)
            out_mesh.export(tmp)
            png = os.path.join(args.out_dir, f"{name}_{label}.png")
            subprocess.run([
                sys.executable, RENDER, "--glb", tmp, "--out", png,
                "--title", f"{name} {label}", "--max-faces", "5000",
            ], check=False, capture_output=True)
        summary.append(" | ".join(line))
        print(" | ".join(line), flush=True)

    print("\n=== SUMMARY (Y 轴占比越接近预期越好) ===", flush=True)
    for s in summary:
        print(s, flush=True)


if __name__ == "__main__":
    sys.exit(main())
