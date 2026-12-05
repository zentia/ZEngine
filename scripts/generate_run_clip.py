#!/usr/bin/env python3
"""Synthesize a run cycle from the authored crouch-walk clip.

The clip format is a delta on the bind pose per bone:
  position_keys -> additive translation
  rotation_keys -> quaternion multiplied on the LEFT of the bind rotation
  scaling_keys  -> multiplicative scale

Strategy: take the authored gait as the ground truth for WHICH axis each bone
swings around, then amplify the deviation from that channel's mean pose and
add a faster cadence, a forward lean and a vertical bob. Amplifying a known
good pose keeps the local bone axes correct (hand-authoring euler axes against
this skeleton's bind matrices is error-prone).
"""
import json
import math
import os
import sys

BASE = os.path.join(os.path.dirname(__file__), "..", "engine", "asset", "objects",
                    "character", "player", "components", "animation", "data",
                    "W2_CrouchWalk_Aim_F_Loop_IP.animation_clip.json")


def quat(axis, angle):
    c, s = math.cos(angle * 0.5), math.sin(angle * 0.5)
    n = math.sqrt(sum(a * a for a in axis))
    if n < 1e-9:
        return {"x": 0.0, "y": 0.0, "z": 0.0, "w": 1.0}
    return {"x": axis[0] / n * s, "y": axis[1] / n * s, "z": axis[2] / n * s, "w": c}


def qmul(a, b):
    return {
        "x": a["w"] * b["x"] + a["x"] * b["w"] + a["y"] * b["z"] - a["z"] * b["y"],
        "y": a["w"] * b["y"] - a["x"] * b["z"] + a["y"] * b["w"] + a["z"] * b["x"],
        "z": a["w"] * b["z"] + a["x"] * b["y"] - a["y"] * b["x"] + a["z"] * b["w"],
        "w": a["w"] * b["w"] - a["x"] * b["x"] - a["y"] * b["y"] - a["z"] * b["z"],
    }


def slerp(a, b, t):
    dot = sum(a[k] * b[k] for k in ("x", "y", "z", "w"))
    bb = {k: (-v if dot < 0 else v) for k, v in b.items()}
    dot = abs(dot)
    dot = max(-1.0, min(1.0, dot))
    if dot > 0.9995:
        out = {k: a[k] + (bb[k] - a[k]) * t for k in a}
    else:
        theta = math.acos(dot)
        s = math.sin(theta)
        wa, wb = math.sin((1 - t) * theta) / s, math.sin(t * theta) / s
        out = {k: wa * a[k] + wb * bb[k] for k in a}
    n = math.sqrt(sum(v * v for v in out.values()))
    if n < 1e-8:
        return {"x": 0.0, "y": 0.0, "z": 0.0, "w": 1.0}
    return {k: v / n for k, v in out.items()}


def mean_q(ks):
    acc = {"x": 0.0, "y": 0.0, "z": 0.0, "w": 0.0}
    for q in ks:
        for k in acc: acc[k] += q.get(k, 0.0)
    q = {k: v / len(ks) for k, v in acc.items()}
    n = math.sqrt(sum(v * v for v in q.values()))
    if n < 1e-8: return {"x": 0.0, "y": 0.0, "z": 0.0, "w": 1.0}
    return {k: v / n for k, v in q.items()}


def main():
    src = os.path.abspath(BASE)
    d = json.load(open(src, encoding="utf-8"))
    channels = d["clip_data"]["node_channels"]
    src_frames = int(d["clip_data"]["total_frame"])
    out_frames = 20  # shorter cycle = faster cadence

    # How much to amplify the authored swing per bone group.
    def amp_for(name):
        if "Thigh" in name or "Calf" in name: return 1.9
        if "UpperArm" in name or "Forearm" in name: return 1.7
        if name.startswith("biped Spine") or name == "biped Pelvis": return 1.3
        return 1.15

    out_channels = []
    for ch in channels:
        name = ch["name"]
        ks = ch["rotation_keys"]
        ps = ch["position_keys"]
        rest = mean_q(ks)
        amp = amp_for(name)
        lean = quat((0, 0, 1), -0.10) if name in ("biped Spine", "biped Spine1", "biped Spine2") else None
        out = {"name": name, "position_keys": [], "rotation_keys": [], "scaling_keys": []}
        for f in range(out_frames):
            # Resample the authored cycle onto the shorter run cadence.
            src_t = f / out_frames * src_frames
            i0 = int(src_t) % src_frames
            i1 = (i0 + 1) % src_frames
            frac = src_t - int(src_t)
            q0 = {k: ks[i0 % len(ks)].get(k, 0.0) for k in ("x", "y", "z", "w")} if ks else {"x": 0.0, "y": 0.0, "z": 0.0, "w": 1.0}
            q1 = {k: ks[i1 % len(ks)].get(k, 0.0) for k in ("x", "y", "z", "w")} if ks else q0
            base = slerp(q0, q1, frac)
            q = slerp(rest, base, amp)
            if lean is not None:
                q = qmul(lean, q)
            p0 = ps[i0] if i0 < len(ps) else {"x": 0, "y": 0, "z": 0}
            p1 = ps[i1] if i1 < len(ps) else p0
            pos = {k: p0.get(k, 0.0) + (p1.get(k, 0.0) - p0.get(k, 0.0)) * frac
                   for k in ("x", "y", "z")}
            if name == "biped":
                pos["z"] = pos.get("z", 0.0) + 0.055 * abs(math.sin(2 * math.pi * f / out_frames))
            out["rotation_keys"].append({k: round(q[k], 6) for k in ("x", "y", "z", "w")})
            out["position_keys"].append({k: round(pos[k], 6) for k in ("x", "y", "z")})
            out["scaling_keys"].append({"x": 1.0, "y": 1.0, "z": 1.0})
        out_channels.append(out)

    result = {
        "node_map": d["node_map"],
        "clip_data": {"total_frame": out_frames, "node_count": len(out_channels),
                      "node_channels": out_channels},
        "skeleton_file_path": d["skeleton_file_path"],
    }
    dst = sys.argv[1] if len(sys.argv) > 1 else "/tmp/run.animation_clip.json"
    with open(dst, "w", encoding="utf-8") as f:
        json.dump(result, f, ensure_ascii=False, indent=2)
    print("wrote", dst, "frames", out_frames, "channels", len(out_channels))


if __name__ == "__main__":
    main()
