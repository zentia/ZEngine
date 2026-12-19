#!/usr/bin/env python3
"""Headless Blender builder for real-scale Forbidden City components.

    blender -b --python art/gen/build_forbidden_city.py -- \
        --spec art/spec/forbidden_city.json --out /sdcard/Download/DSH-Go/forbidden_city.glb

All parts are merged into one mesh per material (efficient for glTF/Godot).
Blender axes: X = east-west (width), Y = north-south (depth), Z = up.
"""
from __future__ import annotations

import argparse
import json
import math
import pathlib
import sys

import bpy
import addon_utils


def args_after_dashdash():
    return sys.argv[sys.argv.index("--") + 1:] if "--" in sys.argv else []


def material(name, rgba, roughness=0.85, metallic=0.0):
    m = bpy.data.materials.new(name)
    m.diffuse_color = tuple(rgba)
    m.use_nodes = True
    bsdf = m.node_tree.nodes.get("Principled BSDF")
    if bsdf:
        bsdf.inputs["Base Color"].default_value = tuple(rgba)
        bsdf.inputs["Roughness"].default_value = roughness
        bsdf.inputs["Metallic"].default_value = metallic
    return m


class MeshBuilder:
    """Accumulate boxes/quads into one mesh for a single material."""
    def __init__(self, name, mat):
        self.name, self.mat = name, mat
        self.v, self.f = [], []

    def box(self, c, s, rot=0.0):
        hx, hy, hz = s[0] / 2, s[1] / 2, s[2] / 2
        co, si = math.cos(rot), math.sin(rot)
        base = len(self.v)
        for dx, dy, dz in ((-hx, -hy, -hz), (hx, -hy, -hz), (hx, hy, -hz), (-hx, hy, -hz),
                           (-hx, -hy, hz), (hx, -hy, hz), (hx, hy, hz), (-hx, hy, hz)):
            self.v.append((c[0] + dx * co - dy * si, c[1] + dx * si + dy * co, c[2] + dz))
        for q in ((0, 3, 2, 1), (4, 5, 6, 7), (0, 1, 5, 4),
                  (1, 2, 6, 5), (2, 3, 7, 6), (3, 0, 4, 7)):
            self.f.append(tuple(base + k for k in q))

    def quad(self, a, b, c, d):
        base = len(self.v)
        self.v.extend((tuple(a), tuple(b), tuple(c), tuple(d)))
        self.f.append((base, base + 1, base + 2, base + 3))

    def commit(self, root):
        mesh = bpy.data.meshes.new(self.name)
        mesh.from_pydata(self.v, [], self.f)
        mesh.update()
        o = bpy.data.objects.new(self.name, mesh)
        bpy.context.collection.objects.link(o)
        o.data.materials.append(self.mat)
        o.parent = root
        for p in mesh.polygons:
            p.use_smooth = False
        return o


def hip_roof(gold, ridge, cx, cy, w, d, eave_y, ridge_y, lift, tile_spacing):
    """Chinese hip roof: 4 slopes with upturned eaves, ridge, hip ridges."""
    hw, hd, rhw = w / 2, d / 2, w * 0.30
    a = (cx - rhw, cy, ridge_y)
    b = (cx + rhw, cy, ridge_y)
    p0 = (cx - hw, cy - hd, eave_y + lift)
    p1 = (cx + hw, cy - hd, eave_y + lift)
    p2 = (cx + hw, cy + hd, eave_y + lift)
    p3 = (cx - hw, cy + hd, eave_y + lift)
    # slopes (front/back/left/right), double sided by adding reversed quads
    for q in ((a, b, p2, p1), (b, a, p0, p3), (a, p3, p2, b), (b, p1, p0, a)):
        gold.quad(q[0], q[1], q[2], q[3])
    ridge.box((cx, cy, ridge_y + 0.5), (rhw * 2 + 2.0, 1.6, 1.2))
    # hip ridges
    for s in (-1, 1):
        ridge.box((cx + s * (hw + rhw) / 2, cy - (hd) / 2, (ridge_y + eave_y + lift) / 2),
                  (1.2, math.hypot(hw - rhw, hd), 1.0),
                  rot=math.atan2(hd, hw - rhw))
    # glazed tile rows along the front/back slopes
    n = max(4, int(w / tile_spacing))
    for k in range(n):
        x = cx - hw + (k + 0.5) * w / n
        for sy in (-1, 1):
            y0 = cy + sy * rhw * 0.0
            y1 = cy + sy * hd
            z0, z1 = ridge_y, eave_y + lift
            gold.box((x, (y0 + y1) / 2, (z0 + z1) / 2 + 0.25),
                     (0.32, math.hypot(y1 - y0, z1 - z0), 0.32),
                     rot=0.0)
    # chiwen (鸱吻) at ridge ends + small ridge beasts
    for s in (-1, 1):
        ridge.box((cx + s * (rhw + 0.8), cy, ridge_y + 1.8), (1.4, 1.4, 3.2))
        for k in range(5):
            ridge.box((cx + s * (rhw - k * 1.6), cy, ridge_y + 0.9), (0.9, 0.9, 0.9))


def build(spec):
    bpy.ops.wm.read_factory_settings(use_empty=True)
    L, D = spec["layout"], spec["detail"]
    mats = {k: material(k, v, roughness=(0.45 if k == "gold" else 0.85),
                        metallic=(0.25 if k == "gold" else 0.0))
            for k, v in spec["palette"].items()}
    B = {k: MeshBuilder("FC_" + k, m) for k, m in mats.items()}
    red, gold, paint, stone, wood = (B[k] for k in ("red", "gold", "painting", "stone", "wood"))

    ph = L["podium_height"]
    # Three-tier xumizuo podium (须弥座)
    for i in range(3):
        s = 1.0 - i * 0.02
        stone.box((0, 0, ph * (i + 0.5) / 3),
                  ((L["hall_width"] + 8) * s, (L["hall_depth"] + 8) * s, ph / 3))
        stone.box((0, 0, ph * (i + 1) / 3 - 0.25),
                  ((L["hall_width"] + 9.5) * s, (L["hall_depth"] + 9.5) * s, 0.5))
    # stairs (踏跺) on the south
    for i in range(9):
        stone.box((0, -L["hall_depth"] / 2 - 6 - i * 0.8, ph - i * ph / 12),
                  (18, 1.6, ph / 6))
    # balustrades around the podium
    n = max(8, int((L["hall_width"] + 8) * 2 / D["baluster_spacing"]))
    for k in range(n):
        x = -(L["hall_width"] + 8) / 2 + (k + 0.5) * (L["hall_width"] + 8) / n
        for sy in (-1, 1):
            stone.box((x, sy * (L["hall_depth"] + 8) / 2, ph + 0.9), (0.5, 0.5, 1.8))
            stone.box((x, sy * (L["hall_depth"] + 8) / 2, ph + 0.5), (2.6, 0.3, 0.8))

    # Hall body (red walls) + dark wooden column grid
    bh = L["hall_body_height"]
    zc = ph + bh / 2
    red.box((0, 0, zc), (L["hall_width"], L["hall_depth"], bh))
    for i in range(12):
        x = -L["hall_width"] / 2 + i * L["hall_width"] / 11
        for sy in (-1, 1):
            wood.box((x, sy * (L["hall_depth"] / 2 + 0.4), zc), (0.9, 0.9, bh))
    # dougong brackets (斗拱): layered blocks above each column
    ncol = max(2, int(L["hall_width"] / D["bracket_spacing"]))
    for i in range(ncol + 1):
        x = -L["hall_width"] / 2 + i * L["hall_width"] / ncol
        for sy in (-1, 1):
            y = sy * (L["hall_depth"] / 2 + 0.6)
            for layer, (w, h, dz) in enumerate(((2.8, 0.5, 0.0), (3.6, 0.45, 0.55), (2.2, 0.45, 1.1))):
                paint.box((x, y, ph + bh + 0.4 + dz), (w, 1.3, h))
            wood.box((x, y, ph + bh + 1.9), (1.0, 2.4, 0.9))
    # door/window lattice on the south facade
    for i in range(11):
        x = -L["hall_width"] / 2 + (i + 0.5) * L["hall_width"] / 11
        for j in range(3):
            wood.box((x + (j - 1) * 0.8, -L["hall_depth"] / 2 - 0.25, ph + 7), (0.18, 0.2, 10))
        for j in range(6):
            wood.box((x, -L["hall_depth"] / 2 - 0.25, ph + 3 + j * 1.6), (2.6, 0.2, 0.16))

    # Double-eave hip roof (重檐庑殿顶)
    hip_roof(gold, paint, 0, 0, L["hall_width"] + 8, L["hall_depth"] + 8,
             ph + bh - 2.0, ph + bh + 5.0, 2.6, D["tile_spacing"])
    hip_roof(gold, paint, 0, 0, L["hall_width"] + 2, L["hall_depth"] + 2,
             ph + bh + 7.0, ph + bh + 13.0, 2.2, D["tile_spacing"])

    # Palace walls (961 x 753 m footprint)
    wx, wy, wt, wh = L["footprint_x"], L["footprint_y"], L["wall_thickness"], L["wall_height"]
    red.box((0, -wy / 2, wh / 2), (wx, wt, wh))
    red.box((0, wy / 2, wh / 2), (wx, wt, wh))
    red.box((-wx / 2, 0, wh / 2), (wt, wy, wh))
    red.box((wx / 2, 0, wh / 2), (wt, wy, wh))
    for s in (-1, 1):
        gold.box((s * wx / 2, 0, wh + 1.0), (wt + 2, wy, 1.4))
        gold.box((0, s * wy / 2, wh + 1.0), (wx, wt + 2, 1.4))

    # Corner towers (角楼), simplified cross-ridge double eaves
    for k in range(D["corner_towers"]):
        s = -1 if k == 0 else 1
        cx, cy = s * (wx / 2 - 30), s * (wy / 2 - 30)
        red.box((cx, cy, wh + 5), (14, 14, 10))
        hip_roof(gold, paint, cx, cy, 18, 18, wh + 9, wh + 14, 1.6, 1.4)
        hip_roof(gold, paint, cx, cy, 13, 13, wh + 14, wh + 18, 1.2, 1.2)

    root = bpy.data.objects.new(spec["name"], None)
    bpy.context.collection.objects.link(root)
    for b in B.values():
        b.commit(root)
    return root


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--spec", required=True)
    ap.add_argument("--out", required=True)
    a = ap.parse_args(args_after_dashdash())
    spec = json.loads(pathlib.Path(a.spec).read_text())
    addon_utils.enable("io_scene_gltf2", default_set=False, persistent=False)
    build(spec)
    out = pathlib.Path(a.out)
    out.parent.mkdir(parents=True, exist_ok=True)
    bpy.ops.export_scene.gltf(filepath=str(out),
                              export_format=spec["export"]["format"],
                              export_apply=spec["export"]["apply_modifiers"],
                              use_selection=False)
    print(f"GENERATED {out} objects={len(bpy.data.objects)} "
          f"faces={sum(len(o.data.polygons) for o in bpy.data.objects if o.type == 'MESH')}")


if __name__ == "__main__":
    main()
