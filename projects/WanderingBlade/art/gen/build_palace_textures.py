#!/usr/bin/env python3
"""Procedurally bake PBR-style colour textures for the Forbidden City GLB.

    blender -b --python art/gen/build_palace_textures.py -- --out art/textures

Every texture is a 512x512 tiling PNG (REPEAT in glTF/Godot). Albedo only;
roughness/metallic stay on the material. Deterministic, no external assets.
"""
from __future__ import annotations

import argparse
import pathlib
import sys

import bpy
import numpy as np


def args_after_dashdash():
    return sys.argv[sys.argv.index("--") + 1:] if "--" in sys.argv else []


def write(name, arr, out_dir):
    h, w = arr.shape[:2]
    img = bpy.data.images.new(name, width=w, height=h, alpha=True)
    img.pixels.foreach_set(np.clip(arr, 0.0, 1.0).astype(np.float32).ravel())
    img.filepath_raw = str(out_dir / (name + ".png"))
    img.file_format = "PNG"
    img.save()
    print("TEX", name, w, "x", h)


def rgb(r, g, b):
    return np.array([r, g, b, 1.0], dtype=np.float32)


def noise(h, w, seed, scale=1.0):
    rng = np.random.default_rng(seed)
    n = rng.random((max(1, int(h / scale)), max(1, int(w / scale)))).astype(np.float32)
    return np.kron(n, np.ones((int(scale), int(scale)), dtype=np.float32))[:h, :w]


def gold_tiles(h, w):
    """Glazed roof tiles: vertical barrel ridges, highlight, round tile ends."""
    yy, xx = np.mgrid[0:h, 0:w].astype(np.float32)
    base = np.zeros((h, w, 4), dtype=np.float32)
    base[:] = rgb(0.72, 0.50, 0.10)
    period = 32.0
    phase = (xx % period) / period
    barrel = np.sin(phase * np.pi) ** 0.6
    base[:, :, :3] *= (0.62 + 0.55 * barrel)[:, :, None]
    # ridge highlight
    hi = np.exp(-((phase - 0.5) / 0.10) ** 2)
    base[:, :, :3] += np.array([0.20, 0.16, 0.04], dtype=np.float32) * hi[:, :, None]
    # horizontal tile course lines
    course = (yy % 48.0) < 3.0
    base[:, :, :3] *= np.where(course, 0.72, 1.0)[:, :, None]
    base[:, :, :3] += 0.05 * (noise(h, w, 3, 4) - 0.5)[:, :, None]
    return base


def painting(h, w):
    """青绿旋子彩画 on beams: teal ground, gold geometric scrolls."""
    yy, xx = np.mgrid[0:h, 0:w].astype(np.float32)
    base = np.zeros((h, w, 4), dtype=np.float32)
    base[:] = rgb(0.10, 0.30, 0.32)
    u = xx / 64.0
    v = yy / 64.0
    # diamond / 回纹 lattice
    d = np.abs((u % 1.0) - 0.5) + np.abs((v % 1.0) - 0.5)
    ring = np.abs(d - 0.42) < 0.06
    base[:, :, :3] = np.where(ring[:, :, None], rgb(0.78, 0.62, 0.20)[:3], base[:, :, :3])
    # central gold band
    band = np.abs(yy - h / 2) < 10
    base[:, :, :3] = np.where(band[:, :, None], rgb(0.80, 0.64, 0.22)[:3], base[:, :, :3])
    base[:, :, :3] += 0.04 * (noise(h, w, 7, 2) - 0.5)[:, :, None]
    return base


def pave(h, w):
    """金砖: large square bricks with fine joints and mottling."""
    yy, xx = np.mgrid[0:h, 0:w].astype(np.float32)
    base = np.zeros((h, w, 4), dtype=np.float32)
    base[:] = rgb(0.56, 0.51, 0.42)
    joint = ((xx % 64) < 3) | ((yy % 64) < 3)
    base[:, :, :3] *= np.where(joint, 0.66, 1.0)[:, :, None]
    base[:, :, :3] += 0.10 * (noise(h, w, 11, 8) - 0.5)[:, :, None]
    return base


def stone(h, w):
    """汉白玉: pale warm marble with soft veins."""
    yy, xx = np.mgrid[0:h, 0:w].astype(np.float32)
    base = np.zeros((h, w, 4), dtype=np.float32)
    base[:] = rgb(0.76, 0.75, 0.70)
    vein = np.sin(xx * 0.035 + np.sin(yy * 0.02) * 3.0)
    base[:, :, :3] *= (0.93 + 0.07 * vein)[:, :, None]
    base[:, :, :3] += 0.05 * (noise(h, w, 13, 4) - 0.5)[:, :, None]
    return base


def red_wall(h, w):
    """朱红墙: plaster with subtle brick courses."""
    yy, xx = np.mgrid[0:h, 0:w].astype(np.float32)
    base = np.zeros((h, w, 4), dtype=np.float32)
    base[:] = rgb(0.52, 0.11, 0.08)
    course = (yy % 40) < 2
    base[:, :, :3] *= np.where(course, 0.82, 1.0)[:, :, None]
    base[:, :, :3] += 0.07 * (noise(h, w, 17, 4) - 0.5)[:, :, None]
    return base


def wood(h, w):
    yy, xx = np.mgrid[0:h, 0:w].astype(np.float32)
    base = np.zeros((h, w, 4), dtype=np.float32)
    base[:] = rgb(0.22, 0.13, 0.09)
    grain = np.sin(xx * 0.12 + np.sin(yy * 0.03) * 2.0)
    base[:, :, :3] *= (0.85 + 0.25 * grain)[:, :, None]
    return base


def water(h, w):
    yy, xx = np.mgrid[0:h, 0:w].astype(np.float32)
    base = np.zeros((h, w, 4), dtype=np.float32)
    base[:] = rgb(0.12, 0.30, 0.42)
    rip = np.sin(xx * 0.06 + np.sin(yy * 0.04) * 2.0) * np.sin(yy * 0.05)
    base[:, :, :3] *= (0.90 + 0.18 * rip)[:, :, None]
    return base


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--out", required=True)
    a = ap.parse_args(args_after_dashdash())
    out = pathlib.Path(a.out).resolve()
    out.mkdir(parents=True, exist_ok=True)
    H = W = 512
    for name, fn in (("gold_tiles", gold_tiles), ("painting", painting),
                     ("pave", pave), ("stone", stone), ("red_wall", red_wall),
                     ("wood", wood), ("water", water)):
        write(name, fn(H, W), out)


if __name__ == "__main__":
    main()
