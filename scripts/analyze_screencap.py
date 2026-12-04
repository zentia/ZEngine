#!/usr/bin/env python3
"""Quantitative check of a ZEngine Android screencap (pure stdlib, no Pillow).

Why this exists: the RP2 swapchain attachment uses LOAD_OP_CLEAR with a
blue-grey clear colour (0.290, 0.345, 0.435) ~= RGB(74, 88, 111).
If the frame's render pass ever executed and was presented, that blue-grey
must appear somewhere on screen.  A pure-black screencap with zero blue-grey
pixels means the presented image was never written by the render pass (or
present never happened) -> "frame skipped / no present", NOT "rendered black".

Usage:
    python3 scripts/analyze_screencap.py <screencap.png>
Prints a small JSON summary; exit 1 if the PNG cannot be parsed.
"""
import json
import struct
import sys
import zlib
from collections import Counter

CLEAR_RGB = (74, 88, 111)  # k_scene_clear_{r,g,b} in MainCameraPass::DrawRp2


def decode_png(path):
    data = open(path, "rb").read()
    if data[:8] != b"\x89PNG\r\n\x1a\n":
        raise ValueError("not a PNG")
    pos, idat, w, h, depth, ctype, inter = 8, b"", 0, 0, 0, 0, 0
    while pos < len(data):
        ln = struct.unpack(">I", data[pos:pos + 4])[0]
        typ = data[pos + 4:pos + 8]
        chunk = data[pos + 8:pos + 8 + ln]
        if typ == b"IHDR":
            w, h, depth, ctype, _comp, _filt, inter = struct.unpack(">IIBBBBB", chunk)
        elif typ == b"IDAT":
            idat += chunk
        elif typ == b"IEND":
            break
        pos += 12 + ln
    channels = {0: 1, 2: 3, 4: 2, 6: 4}[ctype]
    if depth != 8 or inter != 0:
        raise ValueError("only 8-bit non-interlaced PNG supported")
    raw = zlib.decompress(idat)
    stride = w * channels
    prev = bytearray(stride)
    samples = []
    off = 0
    for y in range(h):
        ft = raw[off]
        off += 1
        line = bytearray(raw[off:off + stride])
        off += stride
        if ft == 1:
            for i in range(channels, stride):
                line[i] = (line[i] + line[i - channels]) & 255
        elif ft == 2:
            for i in range(stride):
                line[i] = (line[i] + prev[i]) & 255
        elif ft == 3:
            for i in range(stride):
                a = line[i - channels] if i >= channels else 0
                line[i] = (line[i] + ((a + prev[i]) >> 1)) & 255
        elif ft == 4:
            for i in range(stride):
                a = line[i - channels] if i >= channels else 0
                b = prev[i]
                c = prev[i - channels] if i >= channels else 0
                pp = a + b - c
                pa, pb, pc = abs(pp - a), abs(pp - b), abs(pp - c)
                pr = a if (pa <= pb and pa <= pc) else (b if pb <= pc else c)
                line[i] = (line[i] + pr) & 255
        elif ft != 0:
            raise ValueError("bad PNG filter %d" % ft)
        prev = line
        if y % 8 == 0:
            for x in range(0, w, 8):
                i = x * channels
                samples.append((line[i], line[i + 1], line[i + 2]))
    return w, h, samples


def main():
    if len(sys.argv) != 2:
        print("usage: analyze_screencap.py <png>", file=sys.stderr)
        return 1
    w, h, px = decode_png(sys.argv[1])
    c = Counter(px)
    near_black = sum(1 for r, g, b in px if r <= 8 and g <= 8 and b <= 8)
    cr, cg, cb = CLEAR_RGB
    clear_like = sum(1 for r, g, b in px
                     if abs(r - cr) < 22 and abs(g - cg) < 22 and abs(b - cb) < 22)
    print(json.dumps({
        "size": [w, h],
        "sampled_pixels": len(px),
        "distinct_colors": len(c),
        "near_black_ratio": round(near_black / len(px), 4),
        "clear_color_like_pixels": clear_like,
        "top_colors": [[list(k), v] for k, v in c.most_common(6)],
    }, indent=2))
    return 0


if __name__ == "__main__":
    sys.exit(main())
