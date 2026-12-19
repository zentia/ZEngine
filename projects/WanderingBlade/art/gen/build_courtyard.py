#!/usr/bin/env python3
"""Headless Blender generator for the Wandering Blade courtyard.

    blender -b --python art/gen/build_courtyard.py -- \
        --spec art/spec/courtyard.json --out /sdcard/Download/DSH-Go/courtyard.glb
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


def material(name, rgba, roughness=0.8):
    m = bpy.data.materials.new(name)
    m.diffuse_color = tuple(rgba)
    m.use_nodes = True
    bsdf = m.node_tree.nodes.get("Principled BSDF")
    if bsdf:
        bsdf.inputs["Base Color"].default_value = tuple(rgba)
        bsdf.inputs["Roughness"].default_value = roughness
    return m


def box(name, loc, size, mat, parent=None):
    bpy.ops.mesh.primitive_cube_add(size=1.0, location=loc)
    o = bpy.context.object
    o.name = name
    o.scale = size
    o.data.materials.append(mat)
    if parent:
        o.parent = parent
    return o


def cylinder(name, loc, radius, depth, mat, parent=None):
    bpy.ops.mesh.primitive_cylinder_add(vertices=8, radius=radius, depth=depth, location=loc)
    o = bpy.context.object
    o.name = name
    o.data.materials.append(mat)
    if parent:
        o.parent = parent
    return o


def build(spec):
    bpy.ops.wm.read_factory_settings(use_empty=True)
    p = spec["palette"]
    q = spec["layout"]
    m = {k: material(k, v) for k, v in p.items()}
    root = bpy.data.objects.new(spec["name"], None)
    bpy.context.collection.objects.link(root)

    e = q["extent"]
    n = q["floor_tiles"]
    tile = e / n
    # Tiled courtyard floor with visible seams.
    for i in range(n):
        for j in range(n):
            x = (i + 0.5) * tile - e / 2
            y = (j + 0.5) * tile - e / 2
            box(f"Floor_{i}_{j}", (x, y, -0.12), (tile - 0.06, tile - 0.06, 0.24), m["stone"], root)
    # Central pale stone path (south -> north gate).
    for j in range(n):
        box(f"Path_{j}", (0, (j + 0.5) * tile - e / 2, 0.015),
            (tile * 0.55, tile - 0.06, 0.04), m["path"], root)

    wh, t = q["wall_height"], q["wall_thickness"]
    half = e / 2
    box("Wall_South", (0, -half, wh / 2), (e + t, t, wh), m["wall"], root)
    box("Wall_West", (-half, 0, wh / 2), (t, e, wh), m["wall"], root)
    box("Wall_East", (half, 0, wh / 2), (t, e, wh), m["wall"], root)
    # North wall split into two halves + lintel to leave a gate.
    box("Wall_North_L", (-e * 0.28, half, wh / 2), (e * 0.44, t, wh), m["wall"], root)
    box("Wall_North_R", (e * 0.28, half, wh / 2), (e * 0.44, t, wh), m["wall"], root)
    box("Gate_Lintel", (0, half, wh - 0.35), (e * 0.12, t, 0.7), m["roof"], root)

    # Vermilion pillars and eaves along the north side.
    pc = q["pillar_count"]
    for i in range(pc):
        x = (i / (pc - 1) - 0.5) * e * 0.8
        cylinder(f"Pillar_{i}", (x, half - 2.0, wh / 2 + 0.4), 0.16, wh + 0.8, m["pillar"], root)
    box("Eaves", (0, half - 2.0, wh + 0.85), (e * 0.86, 1.6, 0.22), m["roof"], root)

    # Bamboo clusters around the perimeter, lanterns at the corners.
    bc = q["bamboo_clusters"]
    for i in range(bc):
        a = 2 * math.pi * i / bc
        cx, cy = math.cos(a) * (half - 1.4), math.sin(a) * (half - 1.4)
        for k in range(3):
            cylinder(f"Bamboo_{i}_{k}", (cx + k * 0.22, cy + (k % 2) * 0.18, 1.3),
                     0.045, 2.6, m["bamboo"], root)
    lc = q["lanterns"]
    for i in range(lc):
        a = 2 * math.pi * i / lc + math.pi / 4
        cx, cy = math.cos(a) * (half - 2.6), math.sin(a) * (half - 2.6)
        box(f"Lantern_{i}", (cx, cy, 2.2), (0.28, 0.28, 0.42), m["lantern"], root)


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
