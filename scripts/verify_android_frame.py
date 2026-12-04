#!/usr/bin/env python3
"""One-shot verdict for the Android black-screen investigation (stdlib only).

After the diagnostic APK is installed and ZEngine has been started once, run:

    python3 scripts/verify_android_frame.py

It locates the engine log (written to a public dir by AndroidMain.cpp), pulls
the one-shot Vulkan diagnostics out of it, quantitatively analyses the latest
screencap via analyze_screencap.py, and prints a JSON verdict. This removes
the manual grep/pixel round-trips that dominated the earlier rounds.

Exit code: 0 = verdict produced, 2 = no log and no screencap found.
"""
import argparse
import json
import os
import re
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from analyze_screencap import decode_png, CLEAR_RGB  # noqa: E402

LOG_ROOTS = [
    "/sdcard/Download/DSH-Go/zengine-logs",
    "/sdcard/Download/zengine-logs",
]
SCREENCAP = "/sdcard/Download/DSH-Go/zengine-screen.png"

PATTERNS = {
    "headless_probe": r"Headless probe: hostWindowHandle=(\d+) headless=(\d+)",
    "prepare_state": r"PrepareBeforePass state: headless=(\d+) surface=(\d+) swapchain=(\d+)",
    "suboptimal_continuing": r"acquire SUBOPTIMAL -- continuing",
    "out_of_date_skip": r"acquire OUT_OF_DATE -- frame skipped",
    "headless_skip": r"HEADLESS -- every frame is skipped",
    "surface_ok": r"CreateVulkanSurface OK",
    "surface_failed": r"CreateVulkanSurface failed",
    "composite_alpha": r"Swapchain compositeAlpha: supported=(\d+) chosen=(\d+)",
    "first_frame_presented": r"First frame presented \(swapchain (\d+)x(\d+)\)",
    "log_root": r"log root: (.+)",
}


def find_logs():
    found = []
    for root in LOG_ROOTS:
        if not os.path.isdir(root):
            continue
        for base, _dirs, files in os.walk(root):
            for name in files:
                if name.startswith("engine_") and name.endswith(".log"):
                    found.append(os.path.join(base, name))
            if len(found) > 20:
                break
    return sorted(found)


def scan_logs(paths):
    hits = {k: [] for k in PATTERNS}
    for path in paths:
        try:
            text = open(path, "r", encoding="utf-8", errors="replace").read()
        except OSError:
            continue
        for key, pat in PATTERNS.items():
            for m in re.finditer(pat, text):
                hits[key].append(m.group(0))
    return hits


def analyse_cap(path):
    if not os.path.isfile(path):
        return None
    w, h, px = decode_png(path)
    cr, cg, cb = CLEAR_RGB
    near_black = sum(1 for r, g, b in px if r <= 8 and g <= 8 and b <= 8)
    clear_like = sum(1 for r, g, b in px
                     if abs(r - cr) < 22 and abs(g - cg) < 22 and abs(b - cb) < 22)
    return {
        "size": [w, h],
        "sampled_pixels": len(px),
        "near_black_ratio": round(near_black / len(px), 4),
        "clear_color_like_pixels": clear_like,
    }


def verdict(hits, cap):
    presented = bool(hits["first_frame_presented"])
    if presented:
        return "PRESENT_OK: vkQueuePresentKHR accepted a frame; check the screencap for scene content."
    if hits["headless_skip"]:
        return "HEADLESS_SKIP: RHI came up headless, every frame skipped (no present)."
    if hits["out_of_date_skip"]:
        return "OUT_OF_DATE: acquire keeps returning OUT_OF_DATE; surface/swapchain mismatch after recreate."
    if hits["suboptimal_continuing"]:
        return "SUBOPTIMAL_FIX_ACTIVE: SUBOPTIMAL frames now continue; if still black, look at present itself."
    if cap and cap["clear_color_like_pixels"] == 0 and cap["near_black_ratio"] > 0.95:
        return "NO_PRESENT_EVIDENCE: screencap all black, no clear color; no diagnostic log yet."
    return "INCONCLUSIVE: need the engine log from the diagnostic APK."


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--log-dir", help="override log root (else probe the two public roots)")
    ap.add_argument("--screencap", default=SCREENCAP)
    args = ap.parse_args()

    roots = [args.log_dir] if args.log_dir else LOG_ROOTS
    logs = find_logs() if not args.log_dir else [
        os.path.join(dp, f) for dp, _d, fs in os.walk(args.log_dir)
        for f in fs if f.startswith("engine_") and f.endswith(".log")
    ]
    hits = scan_logs(logs)
    cap = analyse_cap(args.screencap)

    summary = {
        "log_roots_probed": roots,
        "log_files": logs,
        "diagnostics": {k: {"count": len(v), "samples": v[:3]} for k, v in hits.items()},
        "screencap": cap,
        "verdict": verdict(hits, cap),
    }
    print(json.dumps(summary, indent=2))
    return 0 if (logs or cap) else 2


if __name__ == "__main__":
    sys.exit(main())
