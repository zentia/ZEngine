#!/usr/bin/env python3
"""Headless Blender generator for the Wandering Blade open world.

Mirrors the height function of native/WanderingBlade.cpp (TerrainH / WaterMask),
but as a real DCC asset: one continuous 320x320 grid split into grass/rock/snow/
water meshes, plus distant mountains, stone roads and region landmarks.

    blender -b --python art/gen/build_world.py -- \
        --spec art/spec/world.json --out /sdcard/Download/DSH-Go/world.glb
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


def material(name, rgba, roughness=0.85):
    m = bpy.data.materials.new(name)
    m.diffuse_color = tuple(rgba)
    m.use_nodes = True
    bsdf = m.node_tree.nodes.get("Principled BSDF")
    if bsdf:
        bsdf.inputs["Base Color"].default_value = tuple(rgba)
        bsdf.inputs["Roughness"].default_value = roughness
    return m


def box(name, loc, size, mat, rot=(0, 0, 0), parent=None):
    bpy.ops.mesh.primitive_cube_add(size=1.0, location=loc, rotation=rot)
    o = bpy.context.object
    o.name = name
    o.scale = size
    o.data.materials.append(mat)
    if parent:
        o.parent = parent
    return o


def cone(name, loc, r1, r2, depth, mat, vertices=8, parent=None):
    bpy.ops.mesh.primitive_cone_add(vertices=vertices, radius1=r1, radius2=r2,
                                    depth=depth, location=loc)
    o = bpy.context.object
    o.name = name
    o.data.materials.append(mat)
    if parent:
        o.parent = parent
    return o


def cylinder(name, loc, radius, depth, mat, vertices=8, parent=None):
    bpy.ops.mesh.primitive_cylinder_add(vertices=vertices, radius=radius, depth=depth,
                                        location=loc)
    o = bpy.context.object
    o.name = name
    o.data.materials.append(mat)
    if parent:
        o.parent = parent
    return o


def terrain_h(x, y):
    r = math.hypot(x, y)
    flat = min(1.0, max(0.0, (r - 22.0) / 28.0))
    h = (1.7 * math.sin(x * 0.035) * math.cos(y * 0.031)
         + 3.1 * math.sin((x + y) * 0.014)
         + 1.2 * math.cos(x * 0.09 + y * 0.07)) * flat
    h += max(0.0, y - 58.0) * 0.27
    h += max(0.0, -x - 72.0) * 0.10
    h -= 3.0 * math.exp(-((y + 95.0) ** 2) / 900.0)
    d1 = ((x - 62) / 34) ** 2 + ((y + 66) / 26) ** 2
    d2 = ((x + 112) / 30) ** 2 + ((y - 58) / 23) ** 2
    d3 = ((x - 12) / 17) ** 2 + ((y - 28) / 13) ** 2
    h -= 7.0 * math.exp(-d1 * 2) + 7.0 * math.exp(-d2 * 2) + 5.0 * math.exp(-d3 * 2)
    cy = -96.0 + 16.0 * math.sin(x * 0.020)
    h -= 4.0 * math.exp(-((y - cy) ** 2) / 160.0)
    return h


def water_mask(x, y):
    cy = -96.0 + 16.0 * math.sin(x * 0.020)
    if abs(y - cy) < 13.5:
        return True
    d1 = ((x - 62) / 34) ** 2 + ((y + 66) / 26) ** 2
    d2 = ((x + 112) / 30) ** 2 + ((y - 58) / 23) ** 2
    d3 = ((x - 12) / 17) ** 2 + ((y - 28) / 13) ** 2
    return d1 < 0.9 or d2 < 0.9 or d3 < 0.9


def build_terrain(spec, mats, root):
    t = spec["terrain"]
    n, e = t["grid"], t["extent"]
    step = e / n
    xs = [-e / 2 + i * step for i in range(n + 1)]
    verts = [(x, y, terrain_h(x, y)) for y in xs for x in xs]
    groups = {k: [] for k in ("grass", "rock", "snow", "water")}
    for j in range(n):
        for i in range(n):
            a = j * (n + 1) + i
            b, c, d = a + 1, a + n + 2, a + n + 1
            cx, cy = (xs[i] + xs[i + 1]) / 2, (xs[j] + xs[j + 1]) / 2
            hm = sum(verts[k][2] for k in (a, b, c, d)) / 4
            if water_mask(cx, cy):
                key = "water"
            elif hm > 12.0 or (cy > 58 and hm > 7.0):
                key = "snow"
            elif hm > 6.0 or abs(verts[c][2] - verts[a][2]) > 2.0:
                key = "rock"
            else:
                key = "grass"
            groups[key].append((a, b, c, d))
    for key, faces in groups.items():
        if not faces:
            continue
        mesh = bpy.data.meshes.new(f"Terrain_{key}")
        mesh.from_pydata(verts, [], faces)
        mesh.update()
        o = bpy.data.objects.new(f"Terrain_{key}", mesh)
        bpy.context.collection.objects.link(o)
        o.data.materials.append(mats[key])
        o.parent = root


def build_landmarks(spec, mats, root):
    t = spec["terrain"]
    # 22 distant mountains around the playable area.
    for i in range(t["mountain_count"]):
        a = 2 * math.pi * i / t["mountain_count"]
        rad = 172 + (i % 4) * 14
        x, y = math.cos(a) * rad, math.sin(a) * rad
        h = 24 + (i * 7) % 22
        cone(f"DistantMountain_{i}", (x, y, h / 2 - 4), 16 + (i % 3) * 4,
             0.0, h, mats["snow"] if i % 3 == 0 else mats["rock"], vertices=6, parent=root)
    # Four stone roads.
    for ri, (frm, to) in enumerate(spec["roads"]):
        dx, dy = to[0] - frm[0], to[1] - frm[1]
        length = math.hypot(dx, dy)
        segs = max(1, int(length / t["road_segment"]))
        for s in range(segs):
            u = (s + 0.5) / segs
            x, y = frm[0] + dx * u, frm[1] + dy * u
            z = terrain_h(x, y) + 0.16
            box(f"Road_{ri}_{s}", (x, y, z),
                (t["road_segment"] * (abs(dx) / length) + t["road_width"] * (abs(dy) / length),
                 t["road_segment"] * (abs(dy) / length) + t["road_width"] * (abs(dx) / length),
                 0.12), mats["stone"], parent=root)
    # Mountain Gate paifang at (0,-16).
    for s in (-1, 1):
        cylinder(f"Gate_Pillar_{s}", (s * 3.4, -16, 3.0), 0.32, 6.0, mats["pillar"], parent=root)
    box("Gate_Beam", (0, -16, 5.6), (8.4, 0.9, 0.5), mats["pillar"], parent=root)
    box("Gate_Eaves", (0, -16, 6.15), (9.6, 1.6, 0.28), mats["roof"], parent=root)
    box("Gate_Plaque", (0, -16.55, 5.6), (3.0, 0.12, 0.9), mats["stone"], parent=root)
    # Five-storey pagoda at Ancient Pagoda region (-95,-25).
    px, py = -95, -25
    for f in range(5):
        z = terrain_h(px, py) + 1.6 + f * 3.0
        box(f"Pagoda_Floor_{f}", (px, py, z), (7.0 - f * 0.8, 7.0 - f * 0.8, 2.8),
            mats["wood"], parent=root)
        box(f"Pagoda_Eaves_{f}", (px, py, z + 1.6), (9.0 - f * 0.8, 9.0 - f * 0.8, 0.35),
            mats["roof"], parent=root)
    cone("Pagoda_Spire", (px, py, terrain_h(px, py) + 17.5), 0.9, 0.0, 3.0,
         mats["stone"], vertices=6, parent=root)
    # Bamboo Sea around (85,10).
    for i in range(24):
        a = 2 * math.pi * i / 24
        rad = 6 + (i % 4) * 3
        x, y = 85 + math.cos(a) * rad, 10 + math.sin(a) * rad
        cylinder(f"BambooSea_{i}", (x, y, terrain_h(x, y) + 3.2), 0.11, 6.4,
                 mats["bamboo"], vertices=6, parent=root)
    # River Ford: bridge, dock, boat at (0,-95).
    for k in range(9):
        x = -20 + k * 5
        box(f"Bridge_Plank_{k}", (x, -95, terrain_h(x, -95) + 0.7), (4.6, 6.0, 0.3),
            mats["wood"], parent=root)
    box("Dock", (12, -95, terrain_h(12, -95) + 0.5), (8, 5, 0.4), mats["wood"], parent=root)
    box("Boat", (16, -100, terrain_h(16, -100) + 0.3), (5.5, 2.0, 0.9), mats["wood"], parent=root)
    # Village near (40,-40): three houses with tiled roofs.
    for i in range(3):
        x, y = 36 + i * 7, -38 - (i % 2) * 6
        z = terrain_h(x, y)
        box(f"Village_House_{i}", (x, y, z + 1.5), (5, 4, 3), mats["wood"], parent=root)
        box(f"Village_Roof_{i}", (x, y, z + 3.25), (6.4, 5.4, 0.5), mats["roof"], parent=root)
    # Water surfaces for river and lakes (flat, slightly above the basins).
    for i, (x, y, w, h) in enumerate([(0, -96, 300, 27), (62, -66, 68, 52),
                                      (-112, 58, 60, 46), (12, 28, 34, 26)]):
        box(f"Water_{i}", (x, y, -1.4), (w, h, 0.2), mats["water"], parent=root)


def build(spec):
    bpy.ops.wm.read_factory_settings(use_empty=True)
    mats = {k: material(k, v) for k, v in spec["palette"].items()}
    root = bpy.data.objects.new(spec["name"], None)
    bpy.context.collection.objects.link(root)
    build_terrain(spec, mats, root)
    build_landmarks(spec, mats, root)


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
    print(f"GENERATED {out} objects={len(bpy.data.objects)} materials={len(bpy.data.materials)}")


if __name__ == "__main__":
    main()
