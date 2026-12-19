#!/usr/bin/env python3
"""Headless Blender generator for the Wandering Blade hero.

This is the "AI operates Blender" entry point: no GUI, no manual clicks. A
declarative spec (art/spec/hero.json) drives bpy, and the result is a GLB that
a downstream Translator turns into ZEngine .zasset / .mat / .scene files.

    blender -b --python art/gen/build_hero.py -- \
        --spec art/spec/hero.json --out /sdcard/Download/DSH-Go/hero.glb
"""
from __future__ import annotations

import argparse
import json
import pathlib
import sys

import bpy
import addon_utils


def argv_after_dashdash() -> list[str]:
    return sys.argv[sys.argv.index("--") + 1:] if "--" in sys.argv else []


def material(name: str, rgba: list[float], metallic: float = 0.0,
             roughness: float = 0.65) -> bpy.types.Material:
    mat = bpy.data.materials.new(name)
    mat.diffuse_color = tuple(rgba)
    mat.use_nodes = True
    bsdf = mat.node_tree.nodes.get("Principled BSDF")
    if bsdf:
        bsdf.inputs["Base Color"].default_value = tuple(rgba)
        bsdf.inputs["Metallic"].default_value = metallic
        bsdf.inputs["Roughness"].default_value = roughness
    return mat


def box(name, loc, size, mat, parent=None):
    bpy.ops.mesh.primitive_cube_add(size=1.0, location=loc)
    ob = bpy.context.object
    ob.name = name
    ob.scale = size
    ob.data.materials.append(mat)
    if parent:
        ob.parent = parent
    return ob


def ball(name, loc, radius, mat, parent=None):
    bpy.ops.mesh.primitive_uv_sphere_add(segments=16, ring_count=12,
                                         radius=radius, location=loc)
    ob = bpy.context.object
    ob.name = name
    ob.data.materials.append(mat)
    if parent:
        ob.parent = parent
    return ob


def build(spec: dict) -> None:
    bpy.ops.wm.read_factory_settings(use_empty=True)
    p = spec["palette"]
    q = spec["proportions"]
    m = {k: material(k, v, metallic=(0.8 if k in ("armour", "blade") else 0.0),
                     roughness=(0.25 if k == "blade" else 0.65))
         for k, v in p.items()}

    root = bpy.data.objects.new(spec["name"], None)
    bpy.context.collection.objects.link(root)

    h = q["height"]
    sw = q["shoulder_width"]
    # Robe / torso / legs / arms -- deliberately low-poly, art direction lives
    # in the spec, not in hard-to-review .blend binaries.
    box("Robe", (0, 0, h * 0.38), (sw * 0.9, sw * 0.52, h * 0.42), m["robe"], root)
    box("Armour_Plate", (0, -sw * 0.28, h * 0.60), (sw * 0.86, sw * 0.12, h * 0.24), m["armour"], root)
    box("Leg_L", (-sw * 0.20, 0, h * 0.16), (sw * 0.26, sw * 0.30, h * 0.32), m["robe"], root)
    box("Leg_R", (sw * 0.20, 0, h * 0.16), (sw * 0.26, sw * 0.30, h * 0.32), m["robe"], root)
    box("Arm_L", (-sw * 0.62, 0, h * 0.58), (sw * 0.20, sw * 0.20, h * 0.36), m["robe"], root)
    box("Arm_R", (sw * 0.62, 0, h * 0.58), (sw * 0.20, sw * 0.20, h * 0.36), m["robe"], root)
    ball("Head", (0, 0, h * 0.90), q["head_radius"], m["skin"], root)
    ball("Hair_Bun", (0, q["head_radius"] * 0.35, h * 0.90 + q["head_radius"]),
         q["head_radius"] * 0.62, m["hair"], root)
    # Cyan scarf -- the hero's signature silhouette.
    box("Scarf", (0, -sw * 0.34, h * 0.76), (sw * 1.05, sw * 0.10, h * 0.10), m["scarf"], root)
    box("Scarf_Tail", (sw * 0.42, -sw * 0.30, h * 0.62), (sw * 0.16, sw * 0.08, h * 0.34), m["scarf"], root)
    # Ice Soul blade carried in the right hand.
    bl = q["blade_length"]
    box("IceSoul_Blade", (sw * 0.72, -sw * 0.12, h * 0.60 + bl * 0.5),
        (sw * 0.09, sw * 0.03, bl), m["blade"], root)
    box("IceSoul_Guard", (sw * 0.72, -sw * 0.12, h * 0.60),
        (sw * 0.34, sw * 0.09, sw * 0.07), m["armour"], root)
    box("IceSoul_Hilt", (sw * 0.72, -sw * 0.12, h * 0.60 - sw * 0.16),
        (sw * 0.08, sw * 0.08, sw * 0.30), m["hair"], root)


def main() -> None:
    ap = argparse.ArgumentParser()
    ap.add_argument("--spec", required=True)
    ap.add_argument("--out", required=True)
    a = ap.parse_args(argv_after_dashdash())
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
