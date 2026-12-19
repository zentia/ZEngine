#!/usr/bin/env python3
"""Bake all Natural Earth 110m country borders onto the globe as thin ribbons.

    blender -b --python art/gen/build_country_borders.py -- \
        --art-dir art --out /sdcard/Download/DSH-Go/country_borders.glb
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


def radial(lon, lat, r=1.0):
    return Vector((math.cos(lat) * math.cos(lon),
                   math.cos(lat) * math.sin(lon), math.sin(lat))) * r


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--art-dir", required=True)
    ap.add_argument("--out", required=True)
    a = ap.parse_args(args_after_dashdash())
    art = pathlib.Path(a.art_dir).resolve()
    countries = json.loads((art / "countries.geojson").read_text())["features"]
    lut_d = json.loads((art / "elevation_lut.json").read_text())
    nl, na = lut_d["width"] - 1, lut_d["height"] - 1
    relief = lut_d["relief_scale"]
    lut = np.array(lut_d["data"], dtype=np.float64).reshape(na + 1, nl + 1)
    R = 6371.0

    def radius(lon, lat):
        i = int((lon + math.pi) / (2 * math.pi) * nl) % (nl + 1)
        j = max(0, min(na, int((lat + math.pi / 2) / math.pi * na)))
        return R + float(lut[j, i]) * relief + 24.0

    bpy.ops.wm.read_factory_settings(use_empty=True)
    m = bpy.data.materials.new("CountryBorder")
    m.diffuse_color = (0.85, 0.95, 0.95, 1.0)
    m.use_nodes = True
    bsdf = m.node_tree.nodes.get("Principled BSDF")
    bsdf.inputs["Base Color"].default_value = (0.85, 0.95, 0.95, 1.0)
    bsdf.inputs["Roughness"].default_value = 0.9

    verts, faces = [], []
    half = 9.0
    nlines = 0
    for feat in countries:
        geom = feat["geometry"]
        polys = geom["coordinates"] if geom["type"] == "MultiPolygon" else [geom["coordinates"]]
        for poly in polys:
            for ring in poly:
                if len(ring) < 2:
                    continue
                nlines += 1
                prev = None
                prev_centre = None
                for lon_deg, lat_deg in ring:
                    lon, lat = math.radians(lon_deg), math.radians(lat_deg)
                    up = radial(lon, lat)
                    # local east/north tangents
                    east = Vector((0, 0, 1)).cross(up).normalized()
                    if east.length < 0.001:
                        east = Vector((1, 0, 0))
                    north = up.cross(east).normalized()
                    r = radius(lon, lat)
                    centre = up * r
                    if prev_centre is not None:
                        tangent = (centre - prev_centre).normalized()
                        side = up.cross(tangent).normalized()
                    else:
                        side = north
                    cur = (centre - side * half, centre + side * half)
                    if prev is not None:
                        base = len(verts)
                        verts.extend([tuple(prev[0]), tuple(prev[1]),
                                      tuple(cur[1]), tuple(cur[0])])
                        faces.append((base, base + 1, base + 2, base + 3))
                    prev = cur
                    prev_centre = centre
    mesh = bpy.data.meshes.new("CountryBorders")
    mesh.from_pydata(verts, [], faces)
    mesh.update()
    o = bpy.data.objects.new("CountryBorders", mesh)
    bpy.context.collection.objects.link(o)
    o.data.materials.append(m)
    root = bpy.data.objects.new("CountryBorderRoot", None)
    bpy.context.collection.objects.link(root)
    o.parent = root
    addon_utils.enable("io_scene_gltf2", default_set=False, persistent=False)
    out = pathlib.Path(a.out)
    out.parent.mkdir(parents=True, exist_ok=True)
    bpy.ops.export_scene.gltf(filepath=str(out), export_format="GLB",
                              export_apply=True, use_selection=False)
    print(f"BORDERS countries={len(countries)} rings={nlines} faces={len(faces)} "
          f"verts={len(verts)} -> {out}")


if __name__ == "__main__":
    main()
