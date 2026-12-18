#!/usr/bin/env python3
"""把 Hunyuan3D shape-only 的 glb 按目标面数做 quadric decimation。

背景：Hunyuan3D-2.1 shape 阶段 octree_resolution=256 会输出 40~80 万面的高密
网格，而棋盘装饰物基准是单资产 6 万面以内（对标现网整场景 Tris 58.3k）。
fast_simplification 的 simplify 用 quadric error metric，能在保持连续表面的
前提下把面数降到 target，不产生 render_3d_preview.py 里提到的「随机抽面把
网格打散成孤立三角形」问题。

本脚本必须在 WSL 内跑（trimesh / fast_simplification 装在 /root/hy3d-venv）。
输入/输出路径用 WSL 视角（/mnt/d/... 或 /mnt/e/...）。

用法：
  /root/hy3d-venv/bin/python /mnt/e/Engine/ZEngine/integration/chessboard/tools/decimate_glb.py \
      --in /mnt/d/vllm/.workbuddy/outputs/3d/bamboo_hat.glb \
      --out /mnt/d/vllm/.workbuddy/outputs/3d/bamboo_hat.dec.glb \
      --target-faces 60000
"""

import argparse
import json
import os
import sys
import time

import numpy as np
import trimesh


def decimate(source: str, target_faces: int, out: str) -> dict:
    t0 = time.time()
    scene = trimesh.load(source, force="scene")
    meshes = [g for g in scene.geometry.values() if isinstance(g, trimesh.Trimesh)]
    if not meshes:
        raise ValueError("no Trimesh geometry in %s" % source)
    mesh = trimesh.util.concatenate(meshes)

    src_verts = len(mesh.vertices)
    src_faces = len(mesh.faces)
    print("[dec] source vertices=%d faces=%d" % (src_verts, src_faces), flush=True)

    if src_faces <= target_faces:
        # 已经达标，直接复制（不重采样，避免无谓的顶点重排）。
        mesh.export(out)
        print("[dec] already under target, copied as-is", flush=True)
        return {
            "in": source, "out": out, "target_faces": target_faces,
            "src_vertices": src_verts, "src_faces": src_faces,
            "out_vertices": src_verts, "out_faces": src_faces,
            "simplified": False, "seconds": round(time.time() - t0, 2),
        }

    import fast_simplification

    verts, faces = fast_simplification.simplify(
        np.ascontiguousarray(mesh.vertices, dtype=np.float64),
        np.ascontiguousarray(mesh.faces, dtype=np.int32),
        target_count=target_faces,
    )
    verts = np.asarray(verts)
    faces = np.asarray(faces, dtype=np.int64)
    out_mesh = trimesh.Trimesh(vertices=verts, faces=faces, process=False)
    out_mesh.export(out)

    result = {
        "in": source, "out": out, "target_faces": target_faces,
        "src_vertices": src_verts, "src_faces": src_faces,
        "out_vertices": int(len(verts)), "out_faces": int(len(faces)),
        "simplified": True, "seconds": round(time.time() - t0, 2),
    }
    print("[dec] -> vertices=%d faces=%d (%.1fs)" % (
        result["out_vertices"], result["out_faces"], result["seconds"]), flush=True)
    return result


def main() -> int:
    ap = argparse.ArgumentParser(description="glb quadric decimation")
    ap.add_argument("--in", dest="in_path", required=True)
    ap.add_argument("--out", required=True)
    ap.add_argument("--target-faces", type=int, required=True)
    args = ap.parse_args()

    if not os.path.isfile(args.in_path):
        print("[FAIL] input not found: %s" % args.in_path)
        return 1
    os.makedirs(os.path.dirname(args.out), exist_ok=True)

    result = decimate(args.in_path, args.target_faces, args.out)
    stats_path = os.path.splitext(args.out)[0] + ".dec.stats.json"
    with open(stats_path, "w", encoding="utf-8") as f:
        json.dump(result, f, ensure_ascii=False, indent=2)
    print("DECIMATE_DONE", flush=True)
    return 0


if __name__ == "__main__":
    sys.exit(main())
