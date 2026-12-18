#!/usr/bin/env python3
"""ZSlate Prefab Inspector "上机" verification (headless, GPU-free).

Drives engine/Source/Editor/Prefab/Test/ZSlateInspectorSectionTests.cpp, which
paints the PRODUCT's PrefabOverrideSection.h widget tree into a CPU recording
renderer and injects real mouse press/release through SlateInputRouter.

Three things are proved here, not just one:

  1. WIRING   - ZSlateInspectorWindow.cpp really builds its prefab section from
                the shared header, and has no second copy of the button tree.
  2. POSITIVE - every CHECK in the executable passes (paint + click + rebuild).
  3. NEGATIVE - two *source* mutations of the shared header turn specific
                checks red.  This is what rules out a false green: the same
                assertions are proven able to detect a broken can_apply gate
                and a broken OnClicked wiring.

Usage (from the repo root):
    python scripts/verify_zslate_inspector_e2e.py
    python scripts/verify_zslate_inspector_e2e.py --positive-only
    python scripts/verify_zslate_inspector_e2e.py --config Release

The header is restored in a finally block after each mutation and the test
target is rebuilt once more at the end, so the tree is left in a clean,
positively-verified state.
"""

from __future__ import annotations

import argparse
import os
import re
import subprocess
import sys
import tempfile
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
HEADER = ROOT / "engine/Source/Editor/EditorWindow/ZSlateInspectorWindow/PrefabOverrideSection.h"
PRODUCT = ROOT / "engine/Source/Editor/EditorWindow/ZSlateInspectorWindow/ZSlateInspectorWindow.cpp"
TEST_REL = Path("engine/Source/Editor/Prefab/Test")
TARGET = "ZSlateInspectorSectionTests"

# Exact, single-occurrence seams in PrefabOverrideSection.h.  If either string
# stops being unique the script fails loudly rather than mutating the wrong line.
MUTATIONS = (
    (
        "can_apply_gate",
        "if (r.can_apply)",
        "if (true)",
        ("structural/apply_all_hidden_in_stats", "structural/no_apply_button_painted"),
    ),
    (
        "on_clicked_wiring",
        "button->OnClicked = std::move(on_click);",
        "button->OnClicked = nullptr;",
        ("click/apply_all_fires_only_apply_all", "click/row_apply_forwards_first_row_target_and_path"),
    ),
)


def build_env() -> dict[str, str]:
    """Drop proxy keys that differ only by case.

    The VS MSBuild task builds a case-insensitive Hashtable out of the raw
    environment block and throws MSB6001 ("Item has already been added. Key in
    dictionary: 'HTTPS_PROXY' ... 'https_proxy'") when both spellings are
    present.  A plain dict handed to subprocess gives us a clean block.
    """
    return {k: v for k, v in os.environ.items()
            if k.lower() not in ("http_proxy", "https_proxy", "all_proxy")}


def run(cmd: list[str], label: str, expect_zero: bool | None = None) -> tuple[int, str]:
    """Run with output redirected to a real file.

    stdout=PIPE deadlocks here on Windows: the engine's log backend inherits
    handles from the child.  A file sidesteps it (same lesson as the packaged
    Player verification scripts).
    """
    with tempfile.TemporaryFile(mode="w+", encoding="utf-8", errors="replace") as log:
        proc = subprocess.run(cmd, cwd=str(ROOT), env=build_env(), stdout=log,
                              stderr=subprocess.STDOUT, check=False)
        log.seek(0)
        text = log.read()
    if expect_zero is True and proc.returncode != 0:
        print(f"[FAIL] {label} exited {proc.returncode}")
        print(text[-4000:])
        sys.exit(1)
    if expect_zero is False and proc.returncode == 0:
        print(f"[FAIL] {label} unexpectedly succeeded (negative control did not turn red)")
        sys.exit(1)
    return proc.returncode, text


def build(build_dir: Path, config: str) -> None:
    cmd = ["cmake", "--build", str(build_dir), "--target", TARGET, "--config", config]
    # Windows occasionally keeps the just-exited test exe locked for a moment
    # (AV / indexer), which shows up as LNK1168 "cannot open ... for writing".
    # One bounded retry on that exact diagnostic is enough; anything else fails.
    for attempt in (0, 1):
        rc, text = run(cmd, f"build {TARGET}")
        if rc == 0:
            return
        if "LNK1168" in text and attempt == 0:
            time.sleep(1.0)
            continue
        print(f"[FAIL] build {TARGET} exited {rc}")
        print(text[-4000:])
        sys.exit(1)


def exe_path(build_dir: Path, config: str) -> Path:
    return build_dir / TEST_REL / config / (TARGET + ".exe")


def parse_result(text: str) -> tuple[int, int, dict[str, bool]]:
    checks = {m.group(1): m.group(2) == "PASS"
              for m in re.finditer(r"^CHECK (\S+) (PASS|FAIL)\s*$", text, re.MULTILINE)}
    m = re.search(r"^RESULT checks=(\d+) failures=(\d+)\s*$", text, re.MULTILINE)
    if m is None:
        print("[FAIL] test produced no RESULT line")
        print(text[-4000:])
        sys.exit(1)
    return int(m.group(1)), int(m.group(2)), checks


def check_wiring() -> None:
    product = PRODUCT.read_text(encoding="utf-8")
    required = (
        '#include "PrefabOverrideSection.h"',
        "ZSlateInspectorPrefab::AppendPrefabOverrideSection(column, params)",
        "ZSlateInspectorPrefab::PrefabOverrideSectionActions& act = params.actions",
    )
    for needle in required:
        if needle not in product:
            print(f"[FAIL] product no longer wired to the shared builder: {needle!r}")
            sys.exit(1)
    # A second, private copy of the tree would make the headless test verify a
    # lookalike instead of the editor UI.  These two fragments only ever lived
    # in the old inline prefab section.
    forbidden = (
        'auto make_button = [scale](const char* text, std::function<void()> on_click)',
        'header->AddSlot(make_button("Apply All"',
        "const bool any_applicable = std::any_of(rows.begin(), rows.end()",
    )
    for needle in forbidden:
        if needle in product:
            print(f"[FAIL] product still contains a private copy of the button tree: {needle!r}")
            sys.exit(1)
    print("[OK] wiring: editor builds its prefab section from PrefabOverrideSection.h (no duplicate tree)")


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--build-dir", default=str(ROOT / "build"))
    parser.add_argument("--config", default="Debug")
    parser.add_argument("--positive-only", action="store_true",
                        help="skip the two source-mutation negative controls")
    args = parser.parse_args()
    build_dir = Path(args.build_dir)

    check_wiring()
    build(build_dir, args.config)
    exe = exe_path(build_dir, args.config)
    if not exe.is_file():
        print(f"[FAIL] missing test executable: {exe}")
        return 1

    rc, text = run([str(exe)], "positive run")
    total, failures, checks = parse_result(text)
    if rc != 0 or failures != 0 or total < 50 or len(checks) != total:
        print(f"[FAIL] positive run: exit={rc} checks={total} failures={failures}")
        print(text[-4000:])
        return 1
    print(f"[OK] positive: {total}/{total} checks PASS (paint / mouse injection / rebuild)")

    if args.positive_only:
        return 0

    original = HEADER.read_text(encoding="utf-8")
    try:
        for name, needle, replacement, must_fail in MUTATIONS:
            count = original.count(needle)
            if count != 1:
                print(f"[FAIL] mutation seam {needle!r} occurs {count} times (expected 1)")
                return 1
            mutated = original.replace(needle, replacement)
            HEADER.write_text(mutated, encoding="utf-8")
            try:
                build(build_dir, args.config)
                mrc, mtext = run([str(exe)], f"mutated run ({name})")
                _, mfailures, mchecks = parse_result(mtext)
                red = [c for c in must_fail if mchecks.get(c) is False]
                ok = mrc != 0 and mfailures > 0 and len(red) == len(must_fail)
                print(f"[{'OK' if ok else 'FAIL'}] mutation {name}: exit={mrc} "
                      f"failures={mfailures} expected-red={list(must_fail)} actual-red={red}")
                if not ok:
                    print(mtext[-4000:])
                    return 1
            finally:
                HEADER.write_text(original, encoding="utf-8")
    finally:
        # Belt and braces: never leave a mutated header behind, even if the
        # process is interrupted between the per-mutation finally blocks.
        HEADER.write_text(original, encoding="utf-8")

    # Leave a positively-verified binary behind.
    build(build_dir, args.config)
    rc, text = run([str(exe)], "restored run")
    total, failures, _ = parse_result(text)
    if rc != 0 or failures != 0:
        print(f"[FAIL] restored tree: exit={rc} checks={total} failures={failures}")
        return 1
    print(f"[OK] restored: header back to original, {total}/{total} checks PASS")
    return 0


if __name__ == "__main__":
    sys.exit(main())
