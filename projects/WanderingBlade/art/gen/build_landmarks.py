#!/usr/bin/env python3
"""Bake real-world Chinese landmarks into local-metre GLBs for the 1:1 surface.

    blender -b --python art/gen/build_landmarks.py -- \
        --art-dir art --spec art/spec/landmarks.json --out-dir /sdcard/Download/DSH-Go/landmarks

Local frame matches surface_world.gd: X east, Y up, Z north (Blender Y = -Z).
"""
from __future__ import annotations

import argparse
import json
import math
import pathlib
import sys

import bpy
import addon_utils
import numpy as np


def args_after_dashdash():
    return sys.argv[sys.argv.index("--") + 1:] if "--" in sys.argv else []


def material(name, tex_path):
    m = bpy.data.materials.new(name)
    m.use_nodes = True
    bsdf = m.node_tree.nodes.get("Principled BSDF")
    if tex_path is not None and tex_path.exists():
        tex = m.node_tree.nodes.new("ShaderNodeTexImage")
        tex.image = bpy.data.images.load(str(tex_path), check_existing=True)
        tex.extension = "REPEAT"
        m.node_tree.links.new(tex.outputs["Color"], bsdf.inputs["Base Color"])
    bsdf.inputs["Roughness"].default_value = 0.85
    return m


class MB:
    def __init__(self, name, mat, tile):
        self.name, self.mat, self.tile = name, mat, tile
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
        uv = mesh.uv_layers.new(name="UVMap")
        for poly in mesh.polygons:
            n = poly.normal
            for li in poly.loop_indices:
                co = mesh.vertices[mesh.loops[li].vertex_index].co
                if abs(n.z) >= 0.5:
                    u, v = co.x / self.tile, co.y / self.tile
                elif abs(n.x) >= 0.5:
                    u, v = co.y / self.tile, co.z / self.tile
                else:
                    u, v = co.x / self.tile, co.z / self.tile
                uv.data[li].uv = (u, v)
        o = bpy.data.objects.new(self.name, mesh)
        bpy.context.collection.objects.link(o)
        o.data.materials.append(self.mat)
        o.parent = root


def to_local(lon_deg, lat_deg, L):
    """degrees -> local metres: X east, Z north (Blender Y = -Z)."""
    dx = (lon_deg - L["lon"]) * 111320.0 * math.cos(math.radians(L["lat"]))
    dz = (lat_deg - L["lat"]) * 111320.0
    return dx, dz


def hip_roof(gold, ridge, cx, cy, w, d, eave, top, lift):
    hw, hd, rhw = w / 2, d / 2, w * 0.30
    a, b = (cx - rhw, cy, top), (cx + rhw, cy, top)
    p = [(cx - hw, cy - hd, eave + lift), (cx + hw, cy - hd, eave + lift),
         (cx + hw, cy + hd, eave + lift), (cx - hw, cy + hd, eave + lift)]
    for q in ((a, b, p[2], p[1]), (b, a, p[0], p[3]),
              (a, p[3], p[2], b), (b, p[1], p[0], a)):
        gold.quad(*q)
    ridge.box((cx, cy, top + 0.6), (rhw * 2 + 2, 1.6, 1.2))
    for k in range(max(4, int(w / 1.2))):
        x = cx - hw + (k + 0.5) * w / max(4, int(w / 1.2))
        gold.box((x, cy, (top + eave + lift) / 2 + 0.3), (0.3, d, 0.3))
    for s in (-1, 1):
        ridge.box((cx + s * (rhw + 0.8), cy, top + 1.8), (1.4, 1.4, 3.0))


def build_square(B, L):
    red, gold, paint, stone, pave, wood, water = (B[k] for k in
        ("red", "gold", "painting", "stone", "pave", "wood", "water"))
    # 880 x 500 m square paving
    pave.box((0, 0, 0.15), (L["square_width"], L["square_depth"], 0.3))
    stone.box((0, 0, 0.36), (16, L["square_depth"], 0.12))
    # 天安门城楼 (north end): red base + double-eave roof
    cy = 180.0
    red.box((0, cy, 12), (66, 37, 24))
    wood.box((0, cy - 19, 12), (66, 1.2, 24))
    paint.box((0, cy, 24.6), (68, 39, 1.2))
    hip_roof(gold, paint, 0, cy, 72, 42, 25, 33, 2.4)
    hip_roof(gold, paint, 0, cy, 64, 36, 34, 40, 1.8)
    # 金水桥 + 内金水河
    water.box((0, 130, 0.2), (120, 10, 0.25))
    for i in range(5):
        x = (i - 2) * 18
        stone.box((x, 130, 1.2), (8, 14, 0.8))
    # 华表
    for s in (-1, 1):
        stone.box((s * 46, 110, 5), (1.6, 1.6, 10))
        stone.box((s * 46, 110, 10.6), (3.2, 3.2, 1.2))
    # 人民英雄纪念碑
    stone.box((0, -30, 19), (14, 14, 38))
    stone.box((0, -30, 1.2), (30, 30, 2.4))
    # 人民大会堂 (west) / 国博 (east): colonnaded blocks
    for s in (-1, 1):
        x = s * 300
        stone.box((x, 0, 20), (170, 120, 40))
        for k in range(12):
            xx = x - 80 + k * 15
            wood.box((xx, -62, 20), (1.4, 1.4, 38))
        paint.box((x, 0, 42), (174, 124, 2.0))
    # 正阳门 (south end) simplified
    red.box((0, -230, 12), (44, 24, 24))
    hip_roof(gold, paint, 0, -230, 50, 30, 25, 32, 2.0)


def build_river(B, L, features):
    water, stone, pave, wood, gold, paint, red = (B[k] for k in
        ("water", "stone", "pave", "wood", "gold", "painting", "red"))
    width = L["width"]
    reach = L["reach_km"] * 1000.0
    pts = []
    for feat in features:
        p = feat["properties"]
        nm = (p.get("name") or "") + " " + (p.get("name_en") or "")
        if not any(n.lower() in nm.lower() for n in L["river_names"]):
            continue
        geom = feat["geometry"]
        lines = geom["coordinates"] if geom["type"] == "MultiLineString" else [geom["coordinates"]]
        for line in lines:
            for lon_deg, lat_deg in line:
                x, z = to_local(lon_deg, lat_deg, L)
                if abs(x) < reach and abs(z) < reach:
                    pts.append((x, z))
    if len(pts) < 2:
        # Fallback: a straight local reach if Natural Earth has no nearby points.
        pts = [(-reach, 0), (0, 0), (reach, 0)]
    pts.sort(key=lambda q: q[0])
    # Thin to at most 60 points, then ribbon the centreline.
    if len(pts) > 60:
        pts = pts[::max(1, len(pts) // 60)]
    prev = None
    for x, z in pts:
        cur = (x, -z, 0.4)
        if prev is not None:
            px, pz, _ = prev
            water.quad((px, -pz - width / 2, 0.4), (x, -z - width / 2, 0.4),
                       (x, -z + width / 2, 0.4), (px, -pz + width / 2, 0.4))
            # levees / banks
            for s in (-1, 1):
                stone.box(((px + x) / 2, -((pz + z) / 2) + s * (width / 2 + 12), 1.2),
                          (math.hypot(x - px, z - pz) + 4, 20, 2.0))
        prev = cur
    # A bridge across the river + approach paving
    mx, mz = pts[len(pts) // 2]
    stone.box((mx, -mz, 6), (18, width + 60, 2.4))
    for k in range(9):
        xx = mx - (width + 40) / 2 + k * (width + 40) / 8
        wood.box((xx, -mz, 8), (1.2, 18, 4))
    pave.box((mx, -mz - width / 2 - 80, 0.2), (120, 120, 0.3))
    print("RIVER", L["name"], "points", len(pts))


def build_one(spec, L, tex_dir, rivers, out_dir):
    bpy.ops.wm.read_factory_settings(use_empty=True)
    tiles = {"gold": 4.0, "painting": 3.0, "pave": 2.0, "stone": 2.0,
             "red": 6.0, "wood": 2.0, "water": 8.0, "green": 3.0}
    mats = {}
    B = {}
    for k, tex in spec["palette"].items():
        m = material(k, tex_dir / (tex + ".png"))
        mats[k] = m
        B[k] = MB("LM_" + k, m, tiles.get(k, 4.0))
    if L["kind"] == "square":
        build_square(B, L)
    else:
        build_river(B, L, rivers)
    root = bpy.data.objects.new("Landmark_" + L["name"], None)
    bpy.context.collection.objects.link(root)
    for b in B.values():
        b.commit(root)
    out = out_dir / (L["name"] + ".glb")
    bpy.ops.export_scene.gltf(filepath=str(out),
                              export_format=spec["export"]["format"],
                              export_apply=spec["export"]["apply_modifiers"],
                              use_selection=False)
    print("GENERATED", out, "objects=", len(bpy.data.objects))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--art-dir", required=True)
    ap.add_argument("--spec", required=True)
    ap.add_argument("--out-dir", required=True)
    a = ap.parse_args(args_after_dashdash())
    spec = json.loads(pathlib.Path(a.spec).read_text())
    art = pathlib.Path(a.art_dir).resolve()
    tex_dir = art / spec["texture_dir"]
    rivers = json.loads((art / "rivers.geojson").read_text())["features"]
    out_dir = pathlib.Path(a.out_dir)
    out_dir.mkdir(parents=True, exist_ok=True)
    addon_utils.enable("io_scene_gltf2", default_set=False, persistent=False)
    for L in spec["landmarks"]:
        build_one(spec, L, tex_dir, rivers, out_dir)


if __name__ == "__main__":
    main()
