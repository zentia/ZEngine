#!/usr/bin/env python3
"""Headless Blender generator for the Wandering Blade stone warden.

    blender -b --python art/gen/build_warden.py -- \
        --spec art/spec/warden.json --out /sdcard/Download/DSH-Go/warden.glb
"""
from __future__ import annotations

import argparse
import json
import pathlib
import sys

import bpy
import addon_utils


def args_after_dashdash():
    return sys.argv[sys.argv.index("--") + 1:] if "--" in sys.argv else []


def material(name, rgba, metallic=0.0, roughness=0.75):
    m = bpy.data.materials.new(name)
    m.diffuse_color = tuple(rgba)
    m.use_nodes = True
    bsdf = m.node_tree.nodes.get("Principled BSDF")
    if bsdf:
        bsdf.inputs["Base Color"].default_value = tuple(rgba)
        bsdf.inputs["Metallic"].default_value = metallic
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


def ball(name, loc, radius, mat, parent=None):
    bpy.ops.mesh.primitive_uv_sphere_add(segments=12, ring_count=8, radius=radius, location=loc)
    o = bpy.context.object
    o.name = name
    o.data.materials.append(mat)
    if parent:
        o.parent = parent
    return o


def build(spec):
    bpy.ops.wm.read_factory_settings(use_empty=True)
    p, q = spec["palette"], spec["proportions"]
    m = {k: material(k, v, metallic=(0.7 if k in ("armour", "blade") else 0.0))
         for k, v in p.items()}
    root = bpy.data.objects.new(spec["name"], None)
    bpy.context.collection.objects.link(root)

    h, sw, bl = q["height"], q["shoulder_width"], q["blade_length"]
    box("Torso", (0, 0, h * 0.55), (sw, sw * 0.55, h * 0.42), m["stone"], root)
    box("Chest_Sigil", (0, -sw * 0.30, h * 0.62), (sw * 0.42, sw * 0.06, h * 0.12), m["sigil"], root)
    box("Leg_L", (-sw * 0.22, 0, h * 0.19), (sw * 0.28, sw * 0.32, h * 0.38), m["stone"], root)
    box("Leg_R", (sw * 0.22, 0, h * 0.19), (sw * 0.28, sw * 0.32, h * 0.38), m["stone"], root)
    box("Arm_L", (-sw * 0.66, 0, h * 0.58), (sw * 0.22, sw * 0.22, h * 0.36), m["stone"], root)
    box("Arm_R", (sw * 0.66, 0, h * 0.58), (sw * 0.22, sw * 0.22, h * 0.36), m["armour"], root)
    ball("Head", (0, 0, h * 0.92), q["head_radius"], m["armour"], root)
    box("Stone_Blade", (sw * 0.76, -sw * 0.10, h * 0.58 + bl * 0.5),
        (sw * 0.10, sw * 0.04, bl), m["blade"], root)
    box("Stone_Guard", (sw * 0.76, -sw * 0.10, h * 0.58),
        (sw * 0.32, sw * 0.10, sw * 0.08), m["armour"], root)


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
