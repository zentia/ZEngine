#!/usr/bin/env python3
"""Headless Blender generator for the spherical wuxia world.

    blender -b --python art/gen/build_planet.py -- \
        --spec art/spec/planet.json --out /sdcard/Download/DSH-Go/planet.glb

Blender is Z-up; the glTF exporter maps (x,y,z) -> (x,z,-y), so Godot reads
(Godot X,Y,Z) = (Blender x, Blender z, -Blender y).
"""
from __future__ import annotations

import argparse
import json
import math
import pathlib
import sys

import bpy
import addon_utils
from mathutils import Vector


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


def planet_h(lon, lat, amp):
    """Radial relief; must mirror planet_height() in games/wuxia/scripts/main.gd."""
    c = (math.sin(lon * 3.0 + 1.2) * math.cos(lat * 4.0)
         + 0.6 * math.sin(lon * 7.0 - 0.4) * math.cos(lat * 9.0)
         + 0.3 * math.cos(lon * 13.0 + lat * 5.0))
    return amp * c + 3.0 * math.cos(lat * 14.0 + lon * 3.0)


def radial(lon, lat, radius=1.0):
    return Vector((math.cos(lat) * math.cos(lon),
                   math.cos(lat) * math.sin(lon),
                   math.sin(lat))) * radius


def build_sphere(spec, mats, root):
    p = spec["planet"]
    r, nl, na, amp = p["radius"], p["lon_segments"], p["lat_segments"], p["relief_amplitude"]
    verts, faces_by_band = [], {k: [] for k in ("sea", "grass", "rock", "snow")}
    for j in range(na + 1):
        lat = -math.pi / 2 + math.pi * j / na
        for i in range(nl + 1):
            lon = -math.pi + 2 * math.pi * i / nl
            h = planet_h(lon, lat, amp)
            verts.append(tuple(radial(lon, lat, r + h)))
    for j in range(na):
        for i in range(nl):
            a = j * (nl + 1) + i
            b, c, d = a + 1, a + nl + 2, a + nl + 1
            lat = -math.pi / 2 + math.pi * (j + 0.5) / na
            lon = -math.pi + 2 * math.pi * (i + 0.5) / nl
            h = planet_h(lon, lat, amp)
            if abs(lat) > 1.05 or h > 11.0:
                key = "snow"
            elif h < 0.0:
                key = "sea"
            elif h > 6.5:
                key = "rock"
            else:
                key = "grass"
            faces_by_band[key].append((a, b, c, d))
    for key, faces in faces_by_band.items():
        if not faces:
            continue
        mesh = bpy.data.meshes.new(f"Planet_{key}")
        mesh.from_pydata(verts, [], faces)
        mesh.update()
        o = bpy.data.objects.new(f"Planet_{key}", mesh)
        bpy.context.collection.objects.link(o)
        o.data.materials.append(mats[key])
        o.parent = root


def build_landmarks(spec, mats, root):
    p = spec["planet"]
    r, amp = p["radius"], p["relief_amplitude"]
    for name, (lon, lat) in spec["regions"].items():
        h = planet_h(lon, lat, amp)
        up = radial(lon, lat)
        base = up * (r + h)
        quat = up.to_track_quat("Z", "Y")
        # Radially aligned stele + roof-like cap at each region.
        bpy.ops.mesh.primitive_cylinder_add(vertices=8, radius=1.6, depth=14.0,
                                            location=base + up * 7.0)
        o = bpy.context.object
        o.name = f"Landmark_{name.replace(' ', '_')}"
        o.rotation_mode = "QUATERNION"
        o.rotation_quaternion = quat
        o.data.materials.append(mats["pillar"])
        o.parent = root
        bpy.ops.mesh.primitive_cone_add(vertices=8, radius1=3.4, radius2=0.0,
                                        depth=4.0, location=base + up * 16.0)
        cap = bpy.context.object
        cap.name = f"LandmarkCap_{name.replace(' ', '_')}"
        cap.rotation_mode = "QUATERNION"
        cap.rotation_quaternion = quat
        cap.data.materials.append(mats["roof"])
        cap.parent = root


def build(spec):
    bpy.ops.wm.read_factory_settings(use_empty=True)
    mats = {k: material(k, v) for k, v in spec["palette"].items()}
    root = bpy.data.objects.new(spec["name"], None)
    bpy.context.collection.objects.link(root)
    build_sphere(spec, mats, root)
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
