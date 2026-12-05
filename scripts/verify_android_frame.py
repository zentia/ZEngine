#!/usr/bin/env python3
"""One-shot verdict for the Android black-screen investigation (stdlib only).

After the diagnostic APK is installed and ZEngine has been started once, run:

    python3 scripts/verify_android_frame.py

It reads three sources:
  * engine_*.log  - bqlog (async, flushed on shutdown)
  * zengine-host.log - synchronous AndroidLog loop/frame counters
  * zengine-frame-trace.log - synchronous worker-thread markers

Then it walks the frame pipeline in order and reports the FIRST broken link:
  loop -> ZPlayer_Tick -> RenderSystem::Tick -> SubmitRenderFrame ->
  render thread -> RHI thread -> PrepareBeforePass -> vkQueuePresentKHR.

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
FRAME_TRACE = "/sdcard/Download/DSH-Go/zengine-logs/zengine-frame-trace.log"

# Diagnostics in engine_*.log (bqlog).
ENGINE_PATTERNS = {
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
    "first_render_tick": r"RenderSystem: first Tick \(parallel=(\d+)\)",
    "first_batch": r"SubmitRenderFrame: first batch has (\d+) commands",
    "empty_batch": r"SubmitRenderFrame: render command queue EMPTY",
    "render_thread_reached": r"RenderDispatchRHICommandsCmd: first Execute",
    "rhi_thread_reached": r"RHISubmitDrawListsCmd: first Execute",
    "rhi_null": r"RHISubmitDrawListsCmd: null rhi=(\d+) pipeline=(\d+)",
    "single_frame_begin": r"TickSingleThreaded: first frame begin",
    "single_frame_done": r"TickSingleThreaded: first frame completed",
}

# Diagnostics in zengine-host.log (synchronous, no flush dependency).
HOST_PATTERNS = {
    "loop": r"loop #(\d+): window_ready=(\d+) paused=(\d+)",
    "frame": r"frame #(\d+): ZPlayer_Tick rc=(-?\d+) window_ready=(\d+) paused=(\d+)",
    "frame_quit": r"frame #(\d+): ZPlayer_Tick returned 0, quitting loop",
}

TRACE_MARKERS = {
    "render_thread": "RenderDispatchRHICommandsCmd reached render thread",
    "rhi_thread": "RHISubmitDrawListsCmd reached RHI thread",
    "single_begin": "TickSingleThreaded first frame begin",
    "single_done": "TickSingleThreaded first frame completed",
    "render_thread_begin": "TickRenderThread begin",
    "render_thread_done": "TickRenderThread completed",
    "rhi_thread_done": "TickRHIThread completed",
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


def find_host_logs():
    found = []
    for root in LOG_ROOTS:
        p = os.path.join(root, "zengine-host.log")
        if os.path.isfile(p):
            found.append(p)
    return found


def read_text(path):
    try:
        return open(path, "r", encoding="utf-8", errors="replace").read()
    except OSError:
        return ""


def scan(text, patterns):
    return {k: [m.group(0) for m in re.finditer(p, text)] for k, p in patterns.items()}


def last_launch(text, marker):
    """Keep only the text after the LAST launch marker.

    Both engine_*.log ("Engine log files:") and zengine-host.log ("log root: ")
    are append-only across many installs/launches.  Mixing segments from an
    older APK produced wrong verdicts (e.g. an old parallel=1 tail made a
    single-thread run look like RENDER_THREAD_STUCK).
    """
    parts = text.split(marker)
    if len(parts) <= 1:
        return text
    return marker + parts[-1]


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


def max_count(hits, key, group=1):
    pattern = HOST_PATTERNS[key]
    vals = []
    for sample in hits.get(key, []):
        m = re.search(pattern, sample)
        if m:
            vals.append(int(m.group(group)))
    return max(vals) if vals else 0


def verdict(eng, host, trace, cap):
    presented = bool(eng.get("first_frame_presented"))
    if presented:
        return "PRESENT_OK: vkQueuePresentKHR accepted a frame; check the screencap for scene content."

    # Walk the chain, first missing link wins.
    loop_n = max_count(host, "loop")
    if loop_n == 0:
        return "NO_LOOP: no host loop counter - wrong APK installed, or app never entered android_main."
    frame_n = max_count(host, "frame")
    if host.get("frame_quit"):
        return "TICK_RETURNED_0: ZPlayer_Tick returned 0 (TickOneFrame false / IsQuit) -> main loop exited."
    # In single-thread mode the host "frame #N" line is written AFTER
    # ZPlayer_Tick returns; if the first frame stalls inside RenderSystem::Tick
    # there is no frame line even though the tick definitely ran.  The engine
    # log's "RenderSystem: first Tick" is the reliable proof in that case.
    if frame_n == 0 and not eng.get("first_render_tick"):
        return "NO_TICK: loop spun but g_window_ready stayed false -> ZPlayer_Tick never called (window lifecycle)."
    if not eng.get("first_render_tick"):
        return "NO_RENDER_TICK: ZPlayer_Tick ran but RenderSystem::Tick never reached (LogicalTick/renderer gating)."
    if eng.get("empty_batch") and not eng.get("first_batch"):
        return "EMPTY_RENDER_QUEUE: BuildRenderSystemFrameCommands produced no commands -> nothing dispatched."
    # In single-thread mode (Android fallback) there is no render/RHI worker:
    # TickSingleThreaded drives SubmitDrawLists on the game thread, so the
    # worker markers must not be required.
    parallel = True
    for sample in eng.get("first_render_tick", []):
        m = re.search(r"parallel=(\d+)", sample)
        if m:
            parallel = (m.group(1) != "0")
    if not parallel:
        if eng.get("rhi_null"):
            return "RHI_NULL: SubmitDrawLists saw null rhi/pipeline."
        if not (eng.get("single_frame_begin") or trace.get("single_begin")):
            return "NO_SINGLE_FRAME: single-thread Tick never began."
        if not (eng.get("single_frame_done") or trace.get("single_done")):
            if not trace.get("render_thread_done"):
                return "CRASH_IN_TICK_RENDER_THREAD: TickRenderThread did not complete (nanite/PreparePassData/BuildDrawLists crash)."
            if not trace.get("rhi_thread_done"):
                return "CRASH_IN_TICK_RHI_THREAD: TickRHIThread did not complete (SubmitDrawLists/present crash)."
            return "FIRST_FRAME_STALLED: both halves returned but single-thread frame marker missing."
        if not eng.get("prepare_state"):
            return "NO_PREPARE_SINGLE: frame completed but PrepareBeforePass never called."
        return "SINGLE_THREAD_NO_PRESENT: frame completed and prepare reached, but no First frame presented."
    if not eng.get("first_batch"):
        return "NO_SUBMIT: RenderSystem::Tick reached but SubmitRenderFrame had no batch."
    if not (eng.get("render_thread_reached") or trace.get("render_thread")):
        return "RENDER_THREAD_STUCK: commands enqueued but render worker never executed them."
    if not (eng.get("rhi_thread_reached") or trace.get("rhi_thread")):
        return "RHI_THREAD_STUCK: render thread ran but RHI worker never consumed the batch."
    if eng.get("rhi_null"):
        return "RHI_NULL: RHISubmitDrawListsCmd saw null rhi/pipeline."
    if not eng.get("prepare_state"):
        return "NO_PREPARE: RHI thread ran but PrepareBeforePass never called."
    if eng.get("headless_skip"):
        return "HEADLESS_SKIP: RHI came up headless, every frame skipped."
    if eng.get("out_of_date_skip"):
        return "OUT_OF_DATE: acquire keeps returning OUT_OF_DATE."
    if eng.get("suboptimal_continuing"):
        return "SUBOPTIMAL_FIX_ACTIVE: SUBOPTIMAL frames continue now; present itself failed."
    if cap and cap["clear_color_like_pixels"] == 0 and cap["near_black_ratio"] > 0.95:
        return "NO_PRESENT_EVIDENCE: prepare reached but no First frame presented; screencap still black."
    return "INCONCLUSIVE: chain reached present but no verdict; inspect the raw logs."


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--log-dir", help="override log root (else probe the two public roots)")
    ap.add_argument("--screencap", default=SCREENCAP)
    args = ap.parse_args()

    roots = [args.log_dir] if args.log_dir else LOG_ROOTS
    if args.log_dir:
        logs = [os.path.join(dp, f) for dp, _d, fs in os.walk(args.log_dir)
                for f in fs if f.startswith("engine_") and f.endswith(".log")]
        hosts = [os.path.join(dp, f) for dp, _d, fs in os.walk(args.log_dir)
                 for f in fs if f == "zengine-host.log"]
    else:
        logs = find_logs()
        hosts = find_host_logs()

    eng = {}
    for p in logs:
        seg = last_launch(read_text(p), "Engine log files:")
        for k, v in scan(seg, ENGINE_PATTERNS).items():
            eng.setdefault(k, []).extend(v)
    host = {}
    for p in hosts:
        seg = last_launch(read_text(p), "log root: ")
        for k, v in scan(seg, HOST_PATTERNS).items():
            host.setdefault(k, []).extend(v)

    # frame-trace is append-only too; only the last "begin" matters.
    trace_text = last_launch(read_text(FRAME_TRACE), "TickSingleThreaded first frame begin")
    trace = {k: (marker in trace_text) for k, marker in TRACE_MARKERS.items()}
    cap = analyse_cap(args.screencap)

    def compact(hits):
        return {k: {"count": len(v), "samples": v[:2]} for k, v in hits.items() if v}

    summary = {
        "log_roots_probed": roots,
        "log_files": logs,
        "host_logs": hosts,
        "frame_trace_file": FRAME_TRACE if trace_text else None,
        "chain": {
            "loop_max": max_count(host, "loop"),
            "frame_max": max_count(host, "frame"),
            "render_tick": bool(eng.get("first_render_tick")),
            "first_batch": bool(eng.get("first_batch")),
            "render_thread": bool(eng.get("render_thread_reached") or trace.get("render_thread")),
            "rhi_thread": bool(eng.get("rhi_thread_reached") or trace.get("rhi_thread")),
            "prepare": bool(eng.get("prepare_state")),
            "present": bool(eng.get("first_frame_presented")),
        },
        "engine_diagnostics": compact(eng),
        "host_diagnostics": compact(host),
        "frame_trace": trace,
        "screencap": cap,
        "verdict": verdict(eng, host, trace, cap),
    }
    print(json.dumps(summary, indent=2))
    return 0 if (logs or cap or hosts) else 2


if __name__ == "__main__":
    sys.exit(main())
