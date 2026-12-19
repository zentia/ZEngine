#!/usr/bin/env python3
"""Bake real river centerlines and biome-driven forest trees onto the globe.

    blender -b --python art/gen/build_geo_details.py -- \
        --art-dir art --spec art/spec/planet.json \
        --details art/spec/details.json --out /sdcard/Download/DSH-Go/details.glb

Uses the SAME lon/lat -> Blender (x,y,z) convention as build_planet.py, so the
rivers/trees sit exactly on the globe surface (plus a small offset).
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
from mathutils import Vector


def args_after_dashdash():
    return sys.argv[sys.argv.index("--") + 1:] if "--" in sys.argv else []


def material(name, rgba):
    m = bpy.data.materials.new(name)
    m.diffuse_color = tuple(rgba)
    m.use_nodes = True
    bsdf = m.node_tree.nodes.get("Principled BSDF")
    if bsdf:
        bsdf.inputs["Base Color"].default_value = tuple(rgba)
        bsdf.inputs["Roughness"].default_value = 0.8
    return m


def radial(lon, lat, radius=1.0):
    return Vector((math.cos(lat) * math.cos(lon),
                   math.cos(lat) * math.sin(lon), math.sin(lat))) * radius


def elevation_lut(art_dir, spec):
    lut_path = art_dir / "elevation_lut.json"
    d = json.loads(lut_path.read_text())
    p = spec["planet"]
    nl, na = p["lon_segments"], p["lat_segments"]
    arr = np.array(d["data"], dtype=np.float64).reshape(na + 1, nl + 1)
    return arr, float(d["relief_scale"])


def height_at(lon, lat, p, lut, relief):
    nl, na = p["lon_segments"], p["lat_segments"]
    i = int((lon + math.pi) / (2 * math.pi) * nl) % (nl + 1)
    j = max(0, min(na, int((lat + math.pi / 2) / math.pi * na)))
    return float(lut[j, i]) * relief


def load_daymap(art_dir, spec):
    img = bpy.data.images.load(str(art_dir / spec["texture"]), check_existing=False)
    w, h = img.size
    px = np.empty(w * h * 4, dtype=np.float32)
    img.pixels.foreach_get(px)
    return px.reshape(h, w, 4)


def build_rivers(art_dir, spec, det, mats, root, lut, relief):
    p = spec["planet"]
    r = p["radius"]
    half = det["river_width"] * 0.5
    step = det["river_step"]
    g = json.loads((art_dir / "rivers.geojson").read_text())
    verts, faces = [], []
    for feat in g["features"]:
        geom = feat["geometry"]
        lines = geom["coordinates"] if geom["type"] == "MultiLineString" else [geom["coordinates"]]
        for line in lines:
            if len(line) < 4:
                continue
            pts = line[::step]
            if len(pts) < 2:
                continue
            prev_l = prev_r = None
            for (lon_deg, lat_deg) in pts:
                lon, lat = math.radians(lon_deg), math.radians(lat_deg)
                up = radial(lon, lat)
                t1 = up.cross(Vector((0, 0, 1))).normalized()
                if t1.length < 0.001:
                    t1 = up.cross(Vector((1, 0, 0))).normalized()
                t2 = up.cross(t1).normalized()
                base = up * (r + height_at(lon, lat, p, lut, relief) + 3.0)
                li = len(verts)
                verts.append(tuple(base - t1 * half))
                verts.append(tuple(base + t1 * half))
                if prev_l is not None:
                    faces.append((prev_l, prev_r, li + 1, li))
                prev_l, prev_r = li, li + 1
    mesh = bpy.data.meshes.new("River_Bands")
    mesh.from_pydata(verts, [], faces)
    mesh.update()
    o = bpy.data.objects.new("River_Bands", mesh)
    bpy.context.collection.objects.link(o)
    o.data.materials.append(mats["river"])
    o.parent = root
    print(f"RIVERS faces={len(faces)} verts={len(verts)}")


def build_forests(art_dir, spec, det, mats, root, lut, relief):
    p = spec["planet"]
    r = p["radius"]
    day = load_daymap(art_dir, spec)
    dh, dw = day.shape[:2]
    nl, na = p["lon_segments"], p["lat_segments"]
    th = det["tree_height"]
    crown_v, crown_f, trunk_v, trunk_f = [], [], [], []
    placed = 0
    max_trees = det["tree_count"]
    for j in range(1, na, 1):
        if placed >= max_trees:
            break
        lat = -math.pi / 2 + math.pi * j / na
        if abs(lat) > 1.2:
            continue
        for i in range(nl):
            if placed >= max_trees:
                break
            lon = -math.pi + 2 * math.pi * i / nl
            h = float(lut[j, i])
            if h < 0.02:  # sea / flat ocean
                continue
            x = int((lon + math.pi) / (2 * math.pi) * (dw - 1))
            y = int((lat + math.pi / 2) / math.pi * (dh - 1))
            cr, cg, cb = float(day[y, x, 0]), float(day[y, x, 1]), float(day[y, x, 2])
            # Green vegetation mask from the real daymap.
            if not (cg > cr * 1.12 and cg > cb * 1.05 and cg > 0.12):
                continue
            # deterministic jitter inside the cell (2 trees per cell)
            for k in range(2):
                if placed >= max_trees:
                    break
                f1 = ((placed * 37 + k * 17) % 23) / 23.0 - 0.5
                f2 = ((placed * 53 + k * 11) % 19) / 19.0 - 0.5
                lo = lon + f1 * (2 * math.pi / nl)
                la = lat + f2 * (math.pi / na)
                up = radial(lo, la)
                t1 = up.cross(Vector((0, 0, 1))).normalized()
                if t1.length < 0.001:
                    t1 = up.cross(Vector((1, 0, 0))).normalized()
                t2 = up.cross(t1).normalized()
                base = up * (r + height_at(lo, la, p, lut, relief))
                w = th * 0.22
                def ring(vlist, center, radius):
                    ids = []
                    for q in range(4):
                        a = 2 * math.pi * q / 4
                        vlist.append(tuple(center + (t1 * math.cos(a) + t2 * math.sin(a)) * radius))
                        ids.append(len(vlist) - 1)
                    return ids
                lo_r = ring(trunk_v, base + up * 1.0, w * 0.35)
                hi_r = ring(trunk_v, base + up * th * 0.45, w * 0.35)
                for q in range(4):
                    trunk_f.append((lo_r[q], lo_r[(q + 1) % 4], hi_r[(q + 1) % 4], hi_r[q]))
                cl = ring(crown_v, base + up * th * 0.40, w)
                cid = len(crown_v)
                crown_v.append(tuple(base + up * th))
                for q in range(4):
                    crown_f.append((cl[q], cl[(q + 1) % 4], cid))
                placed += 1
    for name, vs, fs, mat in (("Forest_Crowns", crown_v, crown_f, mats["crown"]),
                              ("Forest_Trunks", trunk_v, trunk_f, mats["trunk"])):
        mesh = bpy.data.meshes.new(name)
        mesh.from_pydata(vs, [], fs)
        mesh.update()
        o = bpy.data.objects.new(name, mesh)
        bpy.context.collection.objects.link(o)
        o.data.materials.append(mat)
        o.parent = root
    print(f"FOREST trees={placed} crown_faces={len(crown_f)}")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--art-dir", required=True)
    ap.add_argument("--spec", required=True)
    ap.add_argument("--details", required=True)
    ap.add_argument("--out", required=True)
    a = ap.parse_args(args_after_dashdash())
    spec = json.loads(pathlib.Path(a.spec).read_text())
    det = json.loads(pathlib.Path(a.details).read_text())
    art_dir = pathlib.Path(a.art_dir).resolve()
    lut, relief = elevation_lut(art_dir, spec)
    bpy.ops.wm.read_factory_settings(use_empty=True)
    mats = {k: material(k, v) for k, v in det["palette"].items()}
    root = bpy.data.objects.new(det["name"], None)
    bpy.context.collection.objects.link(root)
    build_rivers(art_dir, spec, det, mats, root, lut, relief)
    build_forests(art_dir, spec, det, mats, root, lut, relief)
    addon_utils.enable("io_scene_gltf2", default_set=False, persistent=False)
    out = pathlib.Path(a.out)
    out.parent.mkdir(parents=True, exist_ok=True)
    bpy.ops.export_scene.gltf(filepath=str(out),
                              export_format=det["export"]["format"],
                              export_apply=det["export"]["apply_modifiers"],
                              use_selection=False)
    print(f"GENERATED {out} objects={len(bpy.data.objects)}")


if __name__ == "__main__":
    main()
