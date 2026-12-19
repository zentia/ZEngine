#!/usr/bin/env python3
"""Headless Blender generator for the Earth-like wuxia globe.

    blender -b --python art/gen/build_planet.py -- \
        --spec art/spec/planet.json --out /sdcard/Download/DSH-Go/planet.glb

Blender is Z-up; glTF maps (x,y,z) -> (x,z,-y), so Godot reads
(Godot X,Y,Z) = (Blender x, Blender z, -Blender y).
All terrain functions here are mirrored by games/wuxia/scripts/main.gd.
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
import numpy as np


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


def earth_material(tex_path, ocean=False):
    """Real Earth daymap as an image texture, embedded into the GLB by glTF export."""
    m = bpy.data.materials.new("Earth_Ocean" if ocean else "Earth_Daymap")
    m.use_nodes = True
    bsdf = m.node_tree.nodes.get("Principled BSDF")
    tex = m.node_tree.nodes.new("ShaderNodeTexImage")
    tex.image = bpy.data.images.load(str(tex_path), check_existing=True)
    m.node_tree.links.new(tex.outputs["Color"], bsdf.inputs["Base Color"])
    bsdf.inputs["Roughness"].default_value = 0.22 if ocean else 0.9
    bsdf.inputs["Metallic"].default_value = 0.15 if ocean else 0.0
    return m


def radial(lon, lat, radius=1.0):
    return Vector((math.cos(lat) * math.cos(lon),
                   math.cos(lat) * math.sin(lon), math.sin(lat))) * radius


def ellipse_score(lon, lat, e):
    dlon = (lon - e["lon"]) / e["rx"]
    dlat = (lat - e["lat"]) / e["ry"]
    return dlon * dlon + dlat * dlat


def continents_score(lon, lat, spec):
    return min(ellipse_score(lon, lat, e) for e in spec["continents"])


def coast_noise(lon, lat, rough):
    return rough * math.sin(lon * 9.0 + lat * 7.0) + rough * 0.6 * math.sin(lon * 17.0 - lat * 11.0)


def load_elevation_lut(spec, art_dir):
    """Sample the real 4096x2048 elevation map onto the mesh grid.

    Blender image pixels are bottom-up rows, which matches our UV v=j/na
    (south pole at v=0). The returned LUT is (lat+1, lon+1) of 0..1 heights.
    """
    p = spec["planet"]
    nl, na = p["lon_segments"], p["lat_segments"]
    img = bpy.data.images.load(str(art_dir / spec["elevation"]), check_existing=False)
    w, h = img.size
    px = np.empty(w * h * 4, dtype=np.float32)
    img.pixels.foreach_get(px)
    gray = px.reshape(h, w, 4)[:, :, 0]
    xs = (np.arange(nl + 1) / nl * (w - 1)).astype(int)
    ys = (np.arange(na + 1) / na * (h - 1)).astype(int)
    lut = gray[np.ix_(ys, xs)].astype(np.float64)
    print(f"ELEVATION {w}x{h} -> LUT {nl+1}x{na+1} "
          f"mean={lut.mean():.3f} max={lut.max():.3f}")
    return lut

def height_at(lon, lat, spec, lut):
    p = spec["planet"]
    nl, na = p["lon_segments"], p["lat_segments"]
    i = int((lon + math.pi) / (2 * math.pi) * nl) % (nl + 1)
    j = max(0, min(na, int((lat + math.pi / 2) / math.pi * na)))
    return float(lut[j, i]) * p["relief_scale"]

def write_lut(spec, lut, out_path):
    p = spec["planet"]
    payload = {
        "schema": "zengine.elevation-lut/v1",
        "width": p["lon_segments"] + 1,
        "height": p["lat_segments"] + 1,
        "relief_scale": p["relief_scale"],
        "data": [round(float(v), 5) for v in lut.ravel()]
    }
    out_path.write_text(json.dumps(payload))
    print(f"LUT {out_path} entries={len(payload['data'])}")


def forest_score(lon, lat, spec):
    return min(ellipse_score(lon, lat, f) for f in spec["forests"])


def lake_score(lon, lat, spec):
    return min(ellipse_score(lon, lat, l) for l in spec["lakes"])


def river_dist(lon, lat, spec):
    best = 99.0
    for line in spec["rivers"]:
        for a, b in zip(line, line[1:]):
            ax, ay = a
            bx, by = b
            dx, dy = bx - ax, by - ay
            t = max(0.0, min(1.0, ((lon - ax) * dx + (lat - ay) * dy) / (dx * dx + dy * dy + 1e-9)))
            px, py = ax + t * dx, ay + t * dy
            best = min(best, math.hypot(lon - px, lat - py))
    return best


def face_band(lon, lat, h, spec):
    p = spec["planet"]
    d = continents_score(lon, lat, spec)
    if d > 1.0 + coast_noise(lon, lat, p["coast_roughness"]):
        return "coast" if d < 1.18 else "sea"
    if lake_score(lon, lat, spec) < 1.0:
        return "lake"
    if river_dist(lon, lat, spec) < 0.012:
        return "river"
    if abs(lat) > 1.25 or h > 110.0:
        return "snow"
    if h > 55.0:
        return "rock"
    if forest_score(lon, lat, spec) < 1.0:
        return "forest"
    return "grass"


def build_sphere(spec, earth_mat, ocean_mat, root, lut):
    p = spec["planet"]
    r, nl, na, relief = p["radius"], p["lon_segments"], p["lat_segments"], p["relief_scale"]
    verts, faces = [], []
    for j in range(na + 1):
        lat = -math.pi / 2 + math.pi * j / na
        for i in range(nl + 1):
            lon = -math.pi + 2 * math.pi * i / nl
            verts.append(tuple(radial(lon, lat, r + float(lut[j, i]) * relief)))
    for j in range(na):
        for i in range(nl):
            a = j * (nl + 1) + i
            b, c, d = a + 1, a + nl + 2, a + nl + 1
            faces.append((a, b, c, d))
    mesh = bpy.data.meshes.new("Planet_Surface")
    mesh.from_pydata(verts, [], faces)
    mesh.update()
    # Equirectangular UV: u = (lon+pi)/2pi, v = (lat+pi/2)/pi (north at top).
    uv = mesh.uv_layers.new(name="UVMap")
    for poly in mesh.polygons:
        for li in poly.loop_indices:
            vi = mesh.loops[li].vertex_index
            i = vi % (nl + 1)
            j = vi // (nl + 1)
            uv.data[li].uv = (i / nl, j / na)
    o = bpy.data.objects.new("Planet_Surface", mesh)
    bpy.context.collection.objects.link(o)
    o.data.materials.append(earth_mat)
    o.data.materials.append(ocean_mat)
    # Smooth normals (no per-quad faceting) and a dedicated water material.
    for poly in mesh.polygons:
        poly.use_smooth = True
        vi = mesh.loops[poly.loop_indices[0]].vertex_index
        i = vi % (nl + 1)
        j = vi // (nl + 1)
        lon = -math.pi + 2 * math.pi * (i + 0.5) / nl
        lat = -math.pi / 2 + math.pi * (j + 0.5) / na
        if float(lut[j, i]) < 0.02:
            poly.material_index = 1  # real sea level -> water material
    o.parent = root


def build_forests(spec, mats, root, lut):
    """All trees merged into two meshes (crowns + trunks), radially aligned."""
    p = spec["planet"]
    r, th = p["radius"], p["tree_height"]
    crown_v, crown_f, trunk_v, trunk_f = [], [], [], []
    for fi, f in enumerate(spec["forests"]):
        for k in range(f["trees"]):
            a = 2 * math.pi * ((k * 7 + fi * 3) % 17) / 17
            rad = 0.25 + 0.6 * (((k * 5 + fi) % 11) / 11)
            lon = f["lon"] + f["rx"] * rad * math.cos(a)
            lat = f["lat"] + f["ry"] * rad * math.sin(a)
            base = radial(lon, lat, r + height_at(lon, lat, spec, lut))
            up = radial(lon, lat)
            # Local radial frame: two arbitrary tangents.
            t1 = up.cross(Vector((0, 0, 1))).normalized()
            if t1.length < 0.001:
                t1 = up.cross(Vector((1, 0, 0))).normalized()
            t2 = up.cross(t1).normalized()
            w = th * 0.22
            # Trunk: 4-sided column, crown: 4-sided pyramid.
            def add_ring(vlist, center, radius, n=4):
                ids = []
                for q in range(n):
                    ang = 2 * math.pi * q / n
                    vlist.append(tuple(center + (t1 * math.cos(ang) + t2 * math.sin(ang)) * radius))
                    ids.append(len(vlist) - 1)
                return ids
            lo = add_ring(trunk_v, base + up * 1.0, w * 0.35)
            hi = add_ring(trunk_v, base + up * th * 0.45, w * 0.35)
            for q in range(4):
                trunk_f.append((lo[q], lo[(q + 1) % 4], hi[(q + 1) % 4], hi[q]))
            cl = add_ring(crown_v, base + up * th * 0.40, w)
            cid = len(crown_v)
            crown_v.append(tuple(base + up * th))
            for q in range(4):
                crown_f.append((cl[q], cl[(q + 1) % 4], cid))
    for name, vs, fs, mat in (("Forest_Crowns", crown_v, crown_f, mats["forest"]),
                              ("Forest_Trunks", trunk_v, trunk_f, mats["wood"])):
        mesh = bpy.data.meshes.new(name)
        mesh.from_pydata(vs, [], fs)
        mesh.update()
        o = bpy.data.objects.new(name, mesh)
        bpy.context.collection.objects.link(o)
        o.data.materials.append(mat)
        o.parent = root


def build_landmarks(spec, mats, root, lut):
    r = spec["planet"]["radius"]
    for name, (lon, lat) in spec["regions"].items():
        up = radial(lon, lat)
        base = up * (r + height_at(lon, lat, spec, lut))
        quat = up.to_track_quat("Z", "Y")
        bpy.ops.mesh.primitive_cylinder_add(vertices=8, radius=18.0, depth=90.0,
                                            location=base + up * 45.0)
        o = bpy.context.object
        o.name = f"Landmark_{name.replace(' ', '_')}"
        o.rotation_mode = "QUATERNION"
        o.rotation_quaternion = quat
        o.data.materials.append(mats["pillar"])
        o.parent = root
        bpy.ops.mesh.primitive_cone_add(vertices=8, radius1=34.0, radius2=0.0,
                                        depth=26.0, location=base + up * 103.0)
        cap = bpy.context.object
        cap.name = f"LandmarkCap_{name.replace(' ', '_')}"
        cap.rotation_mode = "QUATERNION"
        cap.rotation_quaternion = quat
        cap.data.materials.append(mats["roof"])
        cap.parent = root


def build(spec, tex_path, art_dir, lut):
    bpy.ops.wm.read_factory_settings(use_empty=True)
    mats = {k: material(k, v) for k, v in spec["palette"].items()}
    earth_mat = earth_material(tex_path)
    ocean_mat = earth_material(tex_path, ocean=True)
    root = bpy.data.objects.new(spec["name"], None)
    bpy.context.collection.objects.link(root)
    build_sphere(spec, earth_mat, ocean_mat, root, lut)
    build_forests(spec, mats, root, lut)
    build_landmarks(spec, mats, root, lut)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--spec", required=True)
    ap.add_argument("--out", required=True)
    a = ap.parse_args(args_after_dashdash())
    spec = json.loads(pathlib.Path(a.spec).read_text())
    art_dir = pathlib.Path(a.spec).resolve().parent.parent
    tex_path = art_dir / spec["texture"]
    lut = load_elevation_lut(spec, art_dir)
    write_lut(spec, lut, art_dir / "elevation_lut.json")
    addon_utils.enable("io_scene_gltf2", default_set=False, persistent=False)
    build(spec, tex_path, art_dir, lut)
    out = pathlib.Path(a.out)
    out.parent.mkdir(parents=True, exist_ok=True)
    bpy.ops.export_scene.gltf(filepath=str(out),
                              export_format=spec["export"]["format"],
                              export_apply=spec["export"]["apply_modifiers"],
                              use_selection=False)
    print(f"GENERATED {out} objects={len(bpy.data.objects)} materials={len(bpy.data.materials)}")


if __name__ == "__main__":
    main()
