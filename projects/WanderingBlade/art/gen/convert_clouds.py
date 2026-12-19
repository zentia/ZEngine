#!/usr/bin/env python3
"""Bake the palette+tRNS cloud map into a plain RGBA PNG for Godot.

`art/clouds.png` (turban/webgl-earth fair_clouds_4k.png) is an indexed PNG
(PLTE 256 greys + tRNS alpha). Godot's importer reads it as all-white, so the
cloud shell covered the globe in white fog. This converts it to:
    RGB = 1.0 (white cloud), A = cloud amount (from the palette grey, or tRNS
    alpha when the palette is flat).

    blender -b --python art/gen/convert_clouds.py -- \
        --input art/clouds.png --out art/clouds_rgba.png
"""
from __future__ import annotations

import argparse
import pathlib
import sys

import bpy
import numpy as np


def args_after_dashdash():
    return sys.argv[sys.argv.index("--") + 1:] if "--" in sys.argv else []


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--input", required=True)
    ap.add_argument("--out", required=True)
    a = ap.parse_args(args_after_dashdash())
    src = pathlib.Path(a.input).resolve()
    out = pathlib.Path(a.out).resolve()
    img = bpy.data.images.load(str(src), check_existing=False)
    w, h = img.size
    px = np.empty(w * h * 4, dtype=np.float32)
    img.pixels.foreach_get(px)
    rgba = px.reshape(h, w, 4)
    grey = rgba[:, :, 0]
    alpha = rgba[:, :, 3]
    # The palette's greyscale is NOT the cloud amount (Blender decodes indexed
    # PNGs to near-white RGB); tRNS alpha is. Prefer the sparser channel.
    amount = alpha if float(alpha.mean()) < float(grey.mean()) else grey
    baked = np.ones((h, w, 4), dtype=np.float32)
    baked[:, :, 3] = np.clip(amount, 0.0, 1.0)
    target = bpy.data.images.new("clouds_rgba", width=w, height=h, alpha=True)
    target.pixels.foreach_set(baked.ravel())
    target.filepath_raw = str(out)
    target.file_format = "PNG"
    target.save()
    print(f"BAKED {out} {w}x{h} grey_mean={float(grey.mean()):.3f} "
          f"alpha_mean={float(alpha.mean()):.3f} "
          f"cloud_min={float(amount.min()):.3f} "
          f"cloud_max={float(amount.max()):.3f} cloud_mean={float(amount.mean()):.3f}")


if __name__ == "__main__":
    main()
