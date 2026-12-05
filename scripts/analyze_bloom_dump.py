#!/usr/bin/env python3
"""Analyze BloomPass::DumpChain() raw RGBA16F files without a PC/RenderDoc.

Each file is tightly packed half-float RGBA (8 bytes/pixel) with its size
encoded in the filename as ``kind_II_WxH.rgba16f``. Reports per-stage:
  - non-finite (NaN/Inf) pixel counts
  - negative / huge luminance counts
  - channel imbalance (saturated hue, a hallmark of the coloured blobs)
  - luminance histogram
so we can see exactly which mip first goes bad.
"""
import glob
import json
import math
import os
import struct
import sys

DIR = sys.argv[1] if len(sys.argv) > 1 else "/sdcard/Download/DSH-Go/zengine-dump"


def half_to_float(h):
    # IEEE 754 binary16 -> float
    s = (h & 0x8000) << 16
    e = (h >> 10) & 0x1F
    f = h & 0x3FF
    if e == 0:
        if f == 0:
            return struct.unpack("<f", struct.pack("<I", s))[0]
        # subnormal
        e2, f2 = -14, f / 1024.0
        return (-1 if s else 1) * (2.0 ** e2) * f2
    if e == 31:
        return float("nan") if f else (float("-inf") if s else float("inf"))
    return (-1 if s else 1) * (2.0 ** (e - 15)) * (1.0 + f / 1024.0)


def analyze(path):
    base = os.path.basename(path)
    stem = base[:-len(".rgba16f")]
    # filename: kind_II_WxH.rgba16f
    toks = stem.split("_")
    size = toks[-1]
    w, h = (int(x) for x in size.split("x"))
    raw = open(path, "rb").read()
    n = w * h
    assert len(raw) >= n * 8, f"{base}: {len(raw)} < {n*8}"
    vals = struct.unpack_from("<%dH" % (n * 4), raw, 0)
    nan = inf = neg = huge = saturated = bright = 0
    max_peak = 0.0
    luma_sum = 0.0
    bins = [0] * 8
    for i in range(n):
        r, g, b = half_to_float(vals[i*4]), half_to_float(vals[i*4+1]), half_to_float(vals[i*4+2])
        if math.isnan(r) or math.isnan(g) or math.isnan(b): nan += 1; continue
        if math.isinf(r) or math.isinf(g) or math.isinf(b): inf += 1; continue
        if r < 0 or g < 0 or b < 0: neg += 1
        peak = max(r, g, b)
        max_peak = max(max_peak, peak)
        luma = 0.2126*r + 0.7152*g + 0.0722*b
        luma_sum += luma
        if peak > 16.0: huge += 1
        if peak > 1e-4 and min(r, g, b) / peak < 0.1: saturated += 1
        if peak > 1.0: bright += 1
        b_i = min(7, int(max(0.0, math.log10(max(luma, 1e-6)) + 3)))
        bins[b_i] += 1
    return {
        "file": base, "stage": toks[0], "index": int(toks[1]), "w": w, "h": h,
        "pixels": n, "nan": nan, "inf": inf, "negative": neg,
        "peak_gt16": huge, "peak_gt1": bright, "saturated_hue": saturated,
        "max_peak": round(max_peak, 3), "mean_luma": round(luma_sum / n, 6),
        "bins": bins,
    }


def main():
    files = sorted(glob.glob(os.path.join(DIR, "*.rgba16f")))
    if not files:
        print("no dump files in", DIR)
        return
    rows = [analyze(f) for f in files]
    print(json.dumps(rows, indent=2))
    print("\n=== stage order ===")
    for r in rows:
        print(f"  {r['stage']}_{r['index']:02d} {r['w']}x{r['h']}: "
              f"nan={r['nan']} inf={r['inf']} neg={r['negative']} "
              f">16={r['peak_gt16']} sat={r['saturated_hue']} "
              f"max={r['max_peak']} mean={r['mean_luma']}")


if __name__ == "__main__":
    main()
