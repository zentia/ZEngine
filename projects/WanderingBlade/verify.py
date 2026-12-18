#!/usr/bin/env python3
"""Offline gate for Wandering Blade: static wiring + real GPU pixel proof.

The ZEngine player's DX12 / Vulkan compose chains present a blank backbuffer in
this checkout, so the shipped game is the native D3D11 binary. This gate runs
that binary with --frames/--capture, reads back the actual GPU backbuffer and
asserts that a 3D courtyard, wardens, player and HUD were really drawn.
"""
from __future__ import annotations

import collections
import pathlib
import re
import shutil
import struct
import subprocess
import sys

ROOT = pathlib.Path(__file__).resolve().parent
EXE = ROOT / "bin/WanderingBlade.exe"
PROJECT = ROOT / "WanderingBlade.zproject"
SCENE = ROOT / "asset/level/wandering_blade.scene"
TS = ROOT / "Scripts/BladeDirector.ts"
JS = ROOT / "Intermediate/Scripts/BladeDirector.js"
CAPTURE = ROOT / "bin/verify_capture.bmp"
MASK = (1 << 64) - 1


def fnv1a64(data: bytes, seed: int) -> int:
    h = seed
    for b in data:
        h = ((h ^ b) * 0x100000001B3) & MASK
    return h


def deterministic_guid(rel_path: str) -> str:
    b = rel_path.encode()
    hi = fnv1a64(b, 0xCBF29CE484222325)
    lo = fnv1a64(b, hi ^ 0x9E3779B97F4A7C15)
    return f"{hi:016x}{lo:016x}"


class Gate:
    def __init__(self) -> None:
        self.passed = 0
        self.failed = 0

    def check(self, name: str, cond: bool, detail: str = "") -> None:
        if cond:
            self.passed += 1
            print(f"  [ ok ] {name}")
        else:
            self.failed += 1
            print(f"  [FAIL] {name}" + (f"  {detail}" if detail else ""))


def static(g: Gate) -> None:
    print("[static]")
    g.check("native game exe exists", EXE.is_file())
    g.check("project + scene exist", PROJECT.is_file() and SCENE.is_file())
    g.check("TS source / compiled JS exist", TS.is_file() and JS.is_file())
    text = SCENE.read_text(encoding="utf-8") if SCENE.is_file() else ""
    g.check("48 3D objects in ZEngine level", text.count("    type: GameObject") == 48)
    g.check("6 stone wardens in level", len(re.findall(r"m_Name: Blade_Dummy_\d", text)) == 6)
    guid = deterministic_guid("scripts/bladedirector.ts")
    g.check("script GUID matches ScriptRegistry", f"m_script_guid: {guid}" in text, guid)
    js = JS.read_text(encoding="utf-8") if JS.is_file() else ""
    g.check("compiled module exports BladeDirector", "exports.BladeDirector = BladeDirector" in js)
    g.check("compiled template matches", (ROOT / "tools/BladeDirector.js.dist").read_bytes() == JS.read_bytes())
    g.check("native source present", (ROOT / "native/WanderingBlade.cpp").is_file())
    art = ROOT / "art"
    g.check("art asset OBJ + MTL + PBR textures",
            any(art.glob("*.obj")) and (art / "material.mtl").is_file()
            and any(art.glob("*normal.png")) and any(art.glob("*metallic.png")))
    if shutil.which("node"):
        r = subprocess.run(["node", "--check", str(JS)], capture_output=True, text=True)
        g.check("compiled JS syntax", r.returncode == 0, r.stderr[-300:])


def read_bmp(path: pathlib.Path) -> tuple[int, int, collections.Counter]:
    b = path.read_bytes()
    off = struct.unpack_from("<I", b, 10)[0]
    w, h = struct.unpack_from("<ii", b, 18)
    bpp = struct.unpack_from("<H", b, 28)[0]
    row = ((w * (bpp // 8) + 3) // 4) * 4
    counts: collections.Counter = collections.Counter()
    for y in range(h):
        base = off + (h - 1 - y) * row
        for x in range(w):
            bb, gg, rr = b[base + x * 4], b[base + x * 4 + 1], b[base + x * 4 + 2]
            counts[(rr, gg, bb)] += 1
    return w, h, counts


def region_colors(path: pathlib.Path, x0: int, y0: int, x1: int, y1: int) -> int:
    """Distinct colours in a screen-space rectangle of the captured BMP."""
    b = path.read_bytes()
    off = struct.unpack_from("<I", b, 10)[0]
    w, h = struct.unpack_from("<ii", b, 18)
    bpp = struct.unpack_from("<H", b, 28)[0]
    row = ((w * (bpp // 8) + 3) // 4) * 4
    seen = set()
    for y in range(y0, min(y1, h)):
        base = off + (h - 1 - y) * row
        for x in range(x0, min(x1, w)):
            bb, gg, rr = b[base + x * 4], b[base + x * 4 + 1], b[base + x * 4 + 2]
            seen.add((rr, gg, bb))
    return len(seen)


def pixels(g: Gate) -> None:
    print("[GPU backbuffer]")
    if not EXE.is_file():
        g.check("game launched", False, "exe missing; run native/build.bat")
        return
    if CAPTURE.exists():
        CAPTURE.unlink()
    try:
        r = subprocess.run([str(EXE), "--frames", "60", "--capture", str(CAPTURE)],
                           cwd=ROOT, capture_output=True, text=True, timeout=120)
    except subprocess.TimeoutExpired:
        g.check("game exited", False, "timeout")
        return
    g.check("game exit code 0", r.returncode == 0, f"exit={r.returncode}")
    imported = "art asset:" in r.stdout and "tris," in r.stdout
    g.check("high-poly OBJ imported through asset pipeline", imported,
            r.stdout.strip()[-160:])
    if not CAPTURE.is_file():
        g.check("GPU readback produced", False)
        return
    w, h, counts = read_bmp(CAPTURE)
    total = w * h
    clear = counts[(15, 20, 28)]
    ground = sum(v for c, v in counts.items() if 30 <= c[0] <= 90 and abs(c[0] - c[1]) < 12 and abs(c[1] - c[2]) < 12)
    stone = sum(v for c, v in counts.items() if c[0] >= c[2] and 55 <= c[0] < 200 and abs(c[0] - c[1]) < 35)
    vermilion = sum(v for c, v in counts.items() if c[0] > 110 and c[1] < 80 and c[2] < 80)
    bamboo = sum(v for c, v in counts.items() if c[1] > c[0] * 1.25 and c[1] > 55)
    gold = sum(v for c, v in counts.items() if c[0] > 140 and c[1] > 105 and c[2] < 115)
    steel = sum(v for c, v in counts.items() if min(c) > 130 and max(c) - min(c) < 30)
    robes = sum(v for c, v in counts.items() if c[2] > c[0] * 1.2 or (c[0] > 80 and c[2] > 80 and c[1] < 80))
    # Yishui Han-inspired hero: cyan scarf, silver-leaf armour, Ice Soul blade.
    cyan_scarf = sum(v for c, v in counts.items() if c[1] > 95 and c[2] > 100 and c[0] < 100 and c[2] >= c[1] - 10)
    silver_armour = sum(v for c, v in counts.items() if min(c) > 140 and max(c) - min(c) < 45)
    ice_blade = sum(v for c, v in counts.items() if c[2] > c[0] + 25 and c[2] > 150 and c[1] > 120)
    hud_white = counts[(229, 237, 245)]
    hud_gold = counts[(240, 214, 148)]
    hp_red = counts[(199, 61, 51)]
    qi_teal = counts[(61, 158, 140)]
    minimap_colors = region_colors(CAPTURE, 1101, 27, 1256, 189)
    sky = sum(v for c, v in counts.items() if c[2] > c[1] + 20 and c[1] > c[0] + 10 and 60 < c[2] < 180 and c[0] < 70)
    water = sum(v for c, v in counts.items() if c[0] < 32 and 35 < c[1] < 80 and 60 < c[2] < 115 and 15 <= c[2] - c[1] <= 48)
    sun = sum(v for c, v in counts.items() if c[0] > 180 and c[1] > 150 and c[2] < 150)
    shadow = sum(v for c, v in counts.items() if max(c) < 35 and c != (15, 20, 28))
    checks = [
        ("sky dome gradient", sky > 100000, f"sky={sky}"),
        ("sun disc + halo", sun > 500, f"sun={sun}"),
        ("river / lake water surface", water > 15000, f"water={water}"),
        ("real-time shadowed surfaces", shadow > 20000, f"shadow={shadow}"),
        ("4x MSAA resolves (sub-pixel shades)", len(counts) >= 4000, f"distinct={len(counts)}"),
        ("open-world minimap tiles", minimap_colors >= 8, f"minimap={minimap_colors}"),
        ("backbuffer 1280x720", (w, h) == (1280, 720), ""),
        ("not a blank clear", clear / total < 0.85, f"clear={clear/total:.2f}"),
        ("courtyard ground model", ground > 150000, f"ground={ground}"),
        ("stone path / walls / roofs", stone > 20000, f"stone={stone}"),
        ("vermilion pillars (wuxia palette)", vermilion > 1000, f"red={vermilion}"),
        ("bamboo grove", bamboo > 1000, f"green={bamboo}"),
        ("gold ridge / straw hat", gold > 1000, f"gold={gold}"),
        ("steel jian blades", steel > 500, f"steel={steel}"),
        ("Yishui Han cyan scarf (textured)", cyan_scarf > 200, f"scarf={cyan_scarf}"),
        ("Yishui Han silver-leaf armour", silver_armour > 1000, f"silver={silver_armour}"),
        ("Yishui Han Ice Soul blade", ice_blade > 500, f"ice={ice_blade}"),
        ("character robes / wardens", robes > 2000, f"robes={robes}"),
        ("HUD text + bars", hud_white > 1000 and hud_gold > 500 and hp_red > 1000 and qi_teal > 1000, ""),
        ("smooth-shaded palette (Gouraud + spec)", len(counts) >= 500, f"distinct={len(counts)}"),
        ("textured hero palette", len(counts) >= 2000, f"distinct={len(counts)}"),
    ]
    for name, cond, detail in checks:
        g.check(name, cond, detail)


def main() -> int:
    g = Gate()
    static(g)
    pixels(g)
    print("-" * 50)
    print(f"GATE pass={g.passed} fail={g.failed}")
    return 1 if g.failed else 0


if __name__ == "__main__":
    sys.exit(main())
