#!/usr/bin/env python3
"""Headless Blender generator for the Wandering Blade wuxia swordsman.

This is the "AI operates Blender" entry point: no GUI, no manual clicks. A
declarative spec (art/spec/hero.json) drives bpy, and the result is a GLB for
the Godot host project.

    blender -b --python art/gen/build_hero.py -- \
        --spec art/spec/hero.json --out /sdcard/Download/DSH-Go/hero.glb
"""
from __future__ import annotations

import argparse
import json
import math
import pathlib
import sys

import bpy
import addon_utils


def argv_after_dashdash() -> list[str]:
    return sys.argv[sys.argv.index("--") + 1:] if "--" in sys.argv else []


def material(name: str, rgba, metallic: float = 0.0, roughness: float = 0.65):
    m = bpy.data.materials.new(name)
    m.diffuse_color = tuple(rgba)
    m.use_nodes = True
    bsdf = m.node_tree.nodes.get("Principled BSDF")
    if bsdf:
        bsdf.inputs["Base Color"].default_value = tuple(rgba)
        bsdf.inputs["Metallic"].default_value = metallic
        bsdf.inputs["Roughness"].default_value = roughness
    return m


def put(kind, name, loc, mat, parent, *, size=(1, 1, 1), rot=(0, 0, 0),
        r1=None, r2=None, depth=None, segments=16, smooth=False):
    """Create one mesh primitive, name it, assign a material and parent it."""
    if kind == "box":
        bpy.ops.mesh.primitive_cube_add(size=1.0, location=loc, rotation=rot)
        o = bpy.context.object
        o.scale = size
    elif kind == "sphere":
        bpy.ops.mesh.primitive_uv_sphere_add(segments=segments,
                                             ring_count=max(8, segments // 2),
                                             radius=1.0, location=loc, rotation=rot)
        o = bpy.context.object
        o.scale = size
    elif kind == "cyl":
        bpy.ops.mesh.primitive_cylinder_add(vertices=segments, radius=1.0, depth=1.0,
                                            location=loc, rotation=rot)
        o = bpy.context.object
        o.scale = (size[0], size[1], size[2])
    elif kind == "cone":
        bpy.ops.mesh.primitive_cone_add(vertices=segments, radius1=r1, radius2=r2,
                                        depth=depth, location=loc, rotation=rot)
        o = bpy.context.object
    else:
        raise ValueError(kind)
    o.name = name
    o.data.materials.append(mat)
    if smooth:
        for poly in o.data.polygons:
            poly.use_smooth = True
    if parent:
        o.parent = parent
    return o


def build(spec: dict) -> None:
    bpy.ops.wm.read_factory_settings(use_empty=True)
    p = spec["palette"]
    q = spec["proportions"]
    d = spec["detail"]
    seg = d["segments"]
    smooth = d["smooth_organics"]
    metal = lambda k: (0.8 if k in ("armour", "blade", "trim") else 0.0)
    rough = lambda k: (0.25 if k == "blade" else 0.6)
    m = {k: material(k, v, metallic=metal(k), roughness=rough(k)) for k, v in p.items()}

    root = bpy.data.objects.new(spec["name"], None)
    bpy.context.collection.objects.link(root)

    # ---- head, hair, face -------------------------------------------------
    put("sphere", "Head", (0, 0, 1.66), m["skin"], root,
        size=(0.105, 0.095, 0.125), segments=seg, smooth=smooth)
    put("sphere", "Hair_Back", (0, 0.028, 1.685), m["hair"], root,
        size=(0.112, 0.100, 0.125), segments=seg, smooth=smooth)
    put("sphere", "Topknot", (0, 0.030, 1.805), m["hair"], root,
        size=(0.058, 0.058, 0.060), segments=seg, smooth=smooth)
    put("cyl", "Hairpin", (0, 0.030, 1.812), m["jade"], root,
        size=(0.010, 0.010, 0.19), rot=(0, math.pi / 2, 0), segments=8)
    put("box", "Hairband", (0, -0.005, 1.745), m["scarf"], root, size=(0.22, 0.16, 0.022))
    for s in (-1, 1):
        put("sphere", f"Ear_{s}", (s * 0.105, 0.0, 1.65), m["skin"], root,
            size=(0.022, 0.018, 0.038), segments=12, smooth=smooth)
        put("box", f"Brow_{s}", (s * 0.042, -0.092, 1.692), m["hair"], root,
            size=(0.055, 0.010, 0.012), rot=(0, 0, s * 0.12))
        put("box", f"Eye_{s}", (s * 0.042, -0.096, 1.672), m["hair"], root,
            size=(0.038, 0.008, 0.014))
        put("box", f"Sideburn_{s}", (s * 0.098, -0.018, 1.625), m["hair"], root,
            size=(0.018, 0.035, 0.075))
    put("cone", "Nose", (0, -0.100, 1.645), m["skin"], root,
        r1=0.018, r2=0.004, depth=0.05, rot=(math.pi / 2, 0, 0), segments=8)
    put("cyl", "Neck", (0, 0, 1.505), m["skin"], root, size=(0.052, 0.052, 0.10), segments=12)

    # ---- layered robe -----------------------------------------------------
    put("cone", "Robe_Outer", (0, 0, 0.72), m["robe"], root,
        r1=0.335, r2=0.205, depth=0.92, segments=seg, smooth=smooth)
    put("cone", "Robe_Inner", (0, 0, 0.69), m["robe_inner"], root,
        r1=0.312, r2=0.196, depth=0.86, segments=seg, smooth=smooth)
    put("cyl", "Torso", (0, 0, 1.30), m["robe"], root,
        size=(0.185, 0.155, 0.34), segments=seg, smooth=smooth)
    # Cross collar (Y-shaped lapels).
    for s in (-1, 1):
        put("box", f"Lapel_{s}", (s * 0.075, -0.165, 1.36), m["trim"], root,
            size=(0.035, 0.018, 0.30), rot=(0, 0, -s * 0.62))
    put("box", "Collar_Band", (0, -0.02, 1.485), m["trim"], root, size=(0.24, 0.20, 0.045))
    put("cyl", "Sash", (0, 0, 1.16), m["leather"], root, size=(0.205, 0.185, 0.085), segments=seg)
    put("box", "Sash_Buckle", (0, -0.188, 1.16), m["armour"], root, size=(0.075, 0.025, 0.065))
    put("sphere", "Jade_Pendant", (0.075, -0.19, 1.045), m["jade"], root,
        size=(0.032, 0.014, 0.045), segments=12, smooth=smooth)
    put("box", "Jade_Cord", (0.075, -0.185, 1.10), m["jade"], root, size=(0.008, 0.008, 0.06))

    # ---- shoulders, arms, hands -------------------------------------------
    for s in (-1, 1):
        put("sphere", f"Shoulder_{s}", (s * 0.235, 0, 1.405), m["armour"], root,
            size=(0.082, 0.082, 0.070), segments=seg, smooth=smooth)
        put("cyl", f"UpperArm_{s}", (s * 0.265, 0, 1.275), m["robe"], root,
            size=(0.060, 0.060, 0.27), segments=seg, smooth=smooth)
        put("sphere", f"Elbow_{s}", (s * 0.280, 0, 1.135), m["robe"], root,
            size=(0.058, 0.058, 0.058), segments=12, smooth=smooth)
        put("cyl", f"Forearm_{s}", (s * 0.290, 0, 1.020), m["robe"], root,
            size=(0.053, 0.053, 0.23), segments=seg, smooth=smooth)
        put("cyl", f"Bracer_{s}", (s * 0.292, 0, 0.945), m["armour"], root,
            size=(0.062, 0.062, 0.10), segments=seg)
        put("sphere", f"Hand_{s}", (s * 0.295, 0, 0.870), m["skin"], root,
            size=(0.045, 0.038, 0.065), segments=12, smooth=smooth)

    # ---- legs and boots (mostly under the robe) ----------------------------
    for s in (-1, 1):
        put("cyl", f"Thigh_{s}", (s * 0.105, 0, 0.62), m["robe_inner"], root,
            size=(0.075, 0.075, 0.36), segments=seg, smooth=smooth)
        put("cyl", f"Shin_{s}", (s * 0.105, 0, 0.30), m["leather"], root,
            size=(0.062, 0.062, 0.36), segments=seg, smooth=smooth)
        put("box", f"Boot_{s}", (s * 0.105, -0.025, 0.075), m["leather"], root,
            size=(0.115, 0.215, 0.15))
        put("cyl", f"Boot_Cuff_{s}", (s * 0.105, 0, 0.16), m["trim"], root,
            size=(0.070, 0.070, 0.045), segments=seg)

    # ---- cyan scarf and trailing ribbons ----------------------------------
    put("cyl", "Scarf_Collar", (0, 0, 1.475), m["scarf"], root,
        size=(0.115, 0.105, 0.075), segments=seg)
    for i in range(d["scarf_tails"]):
        s = -1 if i == 0 else 1
        put("box", f"Scarf_Tail_{i}_a", (s * 0.075, 0.10, 1.36), m["scarf"], root,
            size=(0.065, 0.020, 0.26), rot=(0.20, 0, s * 0.18))
        put("box", f"Scarf_Tail_{i}_b", (s * 0.120, 0.20, 1.13), m["scarf"], root,
            size=(0.055, 0.018, 0.24), rot=(-0.15, 0, s * 0.26))
        put("box", f"Scarf_Tail_{i}_c", (s * 0.150, 0.28, 0.93), m["scarf"], root,
            size=(0.045, 0.016, 0.16), rot=(0.10, 0, -s * 0.20))

    # ---- Ice Soul blade in the right hand ---------------------------------
    bl = q["blade_length"]
    bx, by = 0.335, -0.045
    put("box", "IceSoul_Edge", (bx, by, 0.92), m["blade"], root,
        size=(0.035, 0.085, bl * 0.86), rot=(0, 0.18, 0))
    put("cone", "IceSoul_Tip", (bx + 0.085, by, 0.92 + bl * 0.48), m["blade"], root,
        r1=0.042, r2=0.0, depth=0.18, rot=(0, 0.18, 0), segments=4)
    put("box", "IceSoul_Guard", (bx, by, 0.90 - bl * 0.42), m["armour"], root,
        size=(0.24, 0.055, 0.045), rot=(0, 0.18, 0))
    for s in (-1, 1):
        put("sphere", f"Guard_Knob_{s}", (bx + s * 0.12, by, 0.90 - bl * 0.42),
            m["jade"], root, size=(0.022, 0.022, 0.022), segments=10, smooth=smooth)
    put("cyl", "IceSoul_Grip", (bx - 0.03, by, 0.90 - bl * 0.42 - 0.12), m["leather"], root,
        size=(0.026, 0.026, 0.22), rot=(0, 0.18, 0), segments=12)
    for k in range(d["sword_grip_rings"]):
        put("cyl", f"Grip_Ring_{k}",
            (bx - 0.03 - (k + 1) * 0.012, by, 0.90 - bl * 0.42 - 0.06 - k * 0.055),
            m["trim"], root, size=(0.029, 0.029, 0.012), rot=(0, 0.18, 0), segments=12)
    put("sphere", "IceSoul_Pommel", (bx - 0.055, by, 0.90 - bl * 0.42 - 0.24),
        m["armour"], root, size=(0.035, 0.035, 0.035), segments=12, smooth=smooth)
    put("box", "Sword_Tassel", (bx - 0.075, by, 0.90 - bl * 0.42 - 0.34), m["scarf"], root,
        size=(0.014, 0.014, 0.18))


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
