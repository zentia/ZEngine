#!/usr/bin/env python3
"""Runtime-registrable script EditorWindow verification (#1 Editor extension surface).

This is the "上机" gate for the first slice of #1.  It proves five things, not
just one:

  1. WIRING     - the registry is really mounted into EditorUI as dockable
                  windows, really cleaned up when the editor VM shuts down,
                  really exposed through the EditorScriptPanel ZCLASS facade,
                  and the product window really paints/injects input into the
                  SHARED ScriptWindowContent.h tree (no private lookalike).
  2. REFLECTION - all twelve ZFUNCTION() tsSignatures emitted by ZHeaderTool
                  match the declarations TypeScript compiles against, and every
                  EditorScriptPanel.* call in Bootstrap.ts exists in the C++
                  binding table.  This closes the "tsc passed but the runtime
                  has no such method" false green: the editor regenerates
                  zengine-editor.d.ts from this same binding table on startup.
  3. POSITIVE   - EditorScriptWindowTests passes every CHECK against the REAL
                  EditorScriptWindowRegistry.cpp + the REAL shared widget tree,
                  with real SWidget::Paint() and SlateInputRouter mouse injection.
  4. NEGATIVE   - five source mutations turn specific checks red: three runtime
                  mutations (reserved-title gate, registration idempotency,
                  OnClicked wiring) and two product-wiring mutations.  A check
                  that cannot detect a broken implementation proves nothing.
  5. RESTORED   - every mutation is undone in a finally block, the target is
                  rebuilt once more, and the positive run is repeated, so the
                  tree is left clean and positively verified.

No GPU, no window, no editor VM and no TypeScript compiler are needed: the
headless executable links only ZSlate.

Usage (from the repo root):
    python scripts/verify_editor_script_window_e2e.py
    python scripts/verify_editor_script_window_e2e.py --positive-only
    python scripts/verify_editor_script_window_e2e.py --config Release
    python scripts/verify_editor_script_window_e2e.py --wiring-only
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
TEST_REL = Path("engine/Source/Editor/Scripting/Test")
TARGET = "EditorScriptWindowTests"

REGISTRY_CPP = ROOT / "engine/Source/Editor/Scripting/EditorScriptWindowRegistry.cpp"
WINDOW_CONTENT_H = ROOT / "engine/Source/Editor/EditorWindow/ZSlateScriptPanelWindow/ScriptWindowContent.h"
GEN_CPP_FALLBACK = ROOT / "build/Generated/ZHT/ZEditor/Src/EditorScriptPanel.gen.cpp"
TYPINGS = ROOT / "engine/EditorScripts/typings/zengine-editor.d.ts"
BOOTSTRAP_TS = ROOT / "engine/EditorScripts/src/Bootstrap.ts"

# The twelve P6 facade methods.  Both the reflection table and the .d.ts are
# checked against this list, so adding a thirteenth method cannot silently
# bypass the gate.
WINDOW_METHODS = (
    "RegisterWindow", "UnregisterWindow", "HasWindow", "GetWindowCount",
    "GetWindowTitleAt", "SetWindowLines", "AddWindowButton",
    "ClearWindowButtons", "ClearWindow", "GetWindowLines",
    "GetWindowButtonCount", "InvokeWindowButton",
)

# (relative path, required fragments, forbidden fragments).
# Required fragments are exact, single-purpose strings; if a refactor renames
# one, this gate should fail loudly rather than quietly stop checking it.
WIRING = (
    (
        "engine/Source/Editor/EditorUI/EditorUI.cpp",
        (
            '#include "Editor/Scripting/EditorScriptWindowRegistry.h"',
            '#include "Editor/EditorWindow/ZSlateScriptPanelWindow/ZSlateScriptPanelWindow.h"',
            "InstallScriptWindowHost(*this);",
            "EditorScriptWindowRegistry::ClearHost();",
            "descriptor.dock_title = entry->title.c_str();",
            "ui.RegisterEditorWindow(descriptor);",
            "ui.UnregisterEditorWindow(title.c_str());",
            "MountPending();",
        ),
        (),
    ),
    (
        "engine/Source/Editor/EditorUI/EditorUI.h",
        ("void UnregisterEditorWindow(const char* title);",),
        (),
    ),
    (
        "engine/Source/Editor/Scripting/EditorScriptingManager.cpp",
        (
            '#include "Editor/Scripting/EditorScriptWindowRegistry.h"',
            "EditorScriptWindowRegistry::Clear();",
        ),
        (),
    ),
    (
        "engine/Source/Editor/Scripting/EditorScriptPanel.h",
        (
            "ZFUNCTION()\n    static bool RegisterWindow(",
            "ZFUNCTION()\n    static bool UnregisterWindow(",
            "ZFUNCTION()\n    static bool HasWindow(",
            "ZFUNCTION()\n    static int GetWindowCount();",
            "ZFUNCTION()\n    static eastl::string GetWindowTitleAt(int index);",
            "ZFUNCTION()\n    static bool SetWindowLines(",
            "ZFUNCTION()\n    static bool AddWindowButton(",
            "ZFUNCTION()\n    static int ClearWindowButtons(",
            "ZFUNCTION()\n    static bool ClearWindow(",
            "ZFUNCTION()\n    static std::vector<eastl::string> GetWindowLines(",
            "ZFUNCTION()\n    static int GetWindowButtonCount(",
            "ZFUNCTION()\n    static bool InvokeWindowButton(",
        ),
        (),
    ),
    (
        "engine/Source/Editor/Scripting/EditorScriptPanel.cpp",
        (
            '#include "Editor/Scripting/EditorScriptWindowRegistry.h"',
            "EditorScriptWindowRegistry::Register(ToStd(title), default_open)",
            "EditorScriptWindowRegistry::SetLines(ToStd(title), std::move(converted))",
            "EditorScriptWindowRegistry::AddButton(ToStd(title), ToStd(label), callback)",
            "EditorScriptHooks::Invoke(button->callback)",
        ),
        (),
    ),
    (
        "engine/Source/Editor/EditorWindow/ZSlateScriptPanelWindow/ZSlateScriptPanelWindow.cpp",
        (
            '#include "ScriptWindowContent.h"',
            '#include "Editor/Scripting/EditorScriptWindowRegistry.h"',
            "EditorScriptWindowRegistry::GetLines(m_ContentKey)",
            "EditorScriptWindowRegistry::GetRevision(m_ContentKey)",
            "EditorScriptWindowRegistry::FindButton(window_key, label)",
            "ZSlateScriptWindowContent::Build(snapshot, scale, action)",
            "m_Root->Paint(ctx, geometry);",
            "m_Input.ProcessMouse(m_Root, mouse, over_canvas, left_down, wheel);",
        ),
        # A private copy of the tree would make the headless test verify a
        # lookalike instead of the editor UI.
        ("std::make_shared<SButton>", "std::make_shared<ZSlate::SButton>"),
    ),
    (
        "engine/Source/Editor/EditorWindow/ZSlateScriptPanelWindow/ZSlateScriptPanelWindow.h",
        ("ZSlateScriptPanelWindow(EditorUI* editor_ui, const char* content_key);",
         "std::string m_ContentKey;"),
        (),
    ),
    (
        "engine/Source/Editor/CMakeLists.txt",
        ('list(FILTER EDITOR_SOURCES EXCLUDE REGEX ".*/Scripting/[Tt]est/.*")',
         "add_subdirectory(Scripting/Test)"),
        (),
    ),
    (
        "engine/Source/Editor/Scripting/Test/CMakeLists.txt",
        ("add_executable(EditorScriptWindowTests",
         "../EditorScriptWindowRegistry.cpp",
         "add_test(NAME EditorScriptWindowTests"),
        (),
    ),
    (
        "engine/EditorScripts/src/Bootstrap.ts",
        ("function registerP6Windows(): void {",
         "registerP6Windows();",
         "export function OnScriptWindowPing(): void {",
         "EditorScriptPanel.RegisterWindow(title, false);",
         'EditorScriptPanel.AddWindowButton(title, "Ping", "Bootstrap", "OnScriptWindowPing");',
         "EditorScriptPanel.InvokeWindowButton(title, \"Ping\")"),
        (),
    ),
)

# Runtime mutations: (name, file, exact needle, replacement, checks that MUST turn red).
SOURCE_MUTATIONS = (
    (
        "reserved_title_gate",
        REGISTRY_CPP,
        "if (std::find(state.reserved.begin(), state.reserved.end(), title) != state.reserved.end())",
        "if (false)",
        ("register/reserved_builtin_rejected", "register/reregister_no_duplicate"),
    ),
    (
        "registration_idempotency",
        REGISTRY_CPP,
        "if (it != state.entries.end())",
        "if (false)",
        ("register/reregister_no_duplicate", "register/second_window"),
    ),
    (
        "on_clicked_wiring",
        WINDOW_CONTENT_H,
        "if (on_click)",
        "if (false)",
        ("click/ping_fires_correct_action", "click/pong_fires_correct_action",
         "click/line_click_fires_nothing"),
    ),
)

# Product-wiring mutations: the static gate must reject each one.
WIRING_MUTATIONS = (
    (
        "editorui_host_install",
        ROOT / "engine/Source/Editor/EditorUI/EditorUI.cpp",
        "    InstallScriptWindowHost(*this);",
        "    // InstallScriptWindowHost(*this);",
    ),
    (
        "vm_shutdown_clear",
        ROOT / "engine/Source/Editor/Scripting/EditorScriptingManager.cpp",
        "    EditorScriptWindowRegistry::Clear();",
        "    // EditorScriptWindowRegistry::Clear();",
    ),
)


def build_env() -> dict[str, str]:
    """Drop proxy keys that differ only by case.

    The VS MSBuild task builds a case-insensitive Hashtable out of the raw
    environment block and throws MSB6001 when both spellings are present.
    """
    return {k: v for k, v in os.environ.items()
            if k.lower() not in ("http_proxy", "https_proxy", "all_proxy")}


def run(cmd: list[str], label: str) -> tuple[int, str]:
    """Run with output redirected to a real file.

    stdout=PIPE deadlocks here on Windows: the engine's log backend inherits
    handles from the child.  A file sidesteps it.
    """
    with tempfile.TemporaryFile(mode="w+", encoding="utf-8", errors="replace") as log:
        proc = subprocess.run(cmd, cwd=str(ROOT), env=build_env(), stdout=log,
                              stderr=subprocess.STDOUT, check=False)
        log.seek(0)
        text = log.read()
    return proc.returncode, text


def build(build_dir: Path, config: str) -> None:
    cmd = ["cmake", "--build", str(build_dir), "--target", TARGET, "--config", config]
    # Windows occasionally keeps the just-exited test exe locked for a moment
    # (AV / indexer), which shows up as LNK1168 "cannot open ... for writing".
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


# ---------------------------------------------------------------------------
# Static gates
# ---------------------------------------------------------------------------
def has_live_fragment(text: str, needle: str) -> bool:
    """A required call must live on a real code line, not inside a comment.

    An earlier version used a plain `needle in text` substring test, and the
    product-wiring negative control caught the hole: commenting out
    `InstallScriptWindowHost(*this);` leaves the identical substring in the
    file, so the gate stayed green while the host was never installed.  C++ and
    TS line comments (//) plus block-comment continuation lines (*) are ignored.
    Multi-line fragments are checked as raw text (they cannot be a single
    commented-out line).
    """
    if "\n" in needle:
        return needle in text
    for line in text.splitlines():
        if needle not in line:
            continue
        stripped = line.lstrip()
        if stripped.startswith("//") or stripped.startswith("/*") or stripped.startswith("*"):
            continue
        return True
    return False


def wiring_problems() -> list[str]:
    problems: list[str] = []
    for rel, required, forbidden in WIRING:
        path = ROOT / rel
        if not path.is_file():
            problems.append(f"missing file {rel}")
            continue
        text = path.read_text(encoding="utf-8", errors="replace")
        for needle in required:
            if not has_live_fragment(text, needle):
                problems.append(f"{rel}: missing {needle!r}")
        for needle in forbidden:
            if needle in text:
                problems.append(f"{rel}: forbidden duplicate tree fragment {needle!r}")
    return problems


def locate_gen_cpp(build_dir: Path) -> Path:
    candidate = build_dir / "Generated/ZHT/ZEditor/Src/EditorScriptPanel.gen.cpp"
    if candidate.is_file():
        return candidate
    return GEN_CPP_FALLBACK


def normalize_signature(signature: str) -> str:
    return re.sub(r"\s+", "", signature.strip().rstrip(";"))


def reflection_problems(build_dir: Path) -> list[str]:
    """The d.ts TypeScript compiles against must equal the real ZFUNCTION table.

    EditorScriptingManager rewrites typings/zengine-editor.d.ts from
    ScriptBindingRegistry::BuildEditorTypeScriptDeclarationFile() on every
    editor start, i.e. from the same tsSignature strings emitted by ZHeaderTool.
    Checking them against each other is what makes `tsc` meaningful.
    """
    problems: list[str] = []
    gen = locate_gen_cpp(build_dir)
    if not gen.is_file():
        return [f"missing ZHeaderTool output: {gen} (build ZEditor first)"]
    gen_text = gen.read_text(encoding="utf-8", errors="replace")
    bindings = dict(re.findall(r'\.name = "([^"]+)", \.tsSignature = "([^"]+)"', gen_text))
    for name in WINDOW_METHODS:
        if name not in bindings:
            problems.append(f"ZFUNCTION binding missing from generated table: {name}")
    if not TYPINGS.is_file():
        return problems + [f"missing TypeScript declarations: {TYPINGS}"]
    dts = TYPINGS.read_text(encoding="utf-8", errors="replace")
    # (name, args, return type) -> the full "Name(args): ret" signature.
    declared = {}
    for m in re.finditer(r"^\s*static\s+([A-Za-z_]\w*)\s*\((.*?)\)\s*:\s*([^;]+);",
                         dts, re.MULTILINE):
        declared[m.group(1)] = f"{m.group(1)}({m.group(2)}): {m.group(3)}"
    for name in WINDOW_METHODS:
        sig = bindings.get(name)
        if sig is None:
            continue
        if name not in declared:
            problems.append(f"zengine-editor.d.ts missing declaration: {name}")
        elif normalize_signature(sig) != normalize_signature(declared[name]):
            problems.append(f"signature mismatch for {name}: binding={sig!r} d.ts={declared[name]!r}")

    if BOOTSTRAP_TS.is_file():
        ts_text = BOOTSTRAP_TS.read_text(encoding="utf-8", errors="replace")
        for call in sorted(set(re.findall(r"EditorScriptPanel\.([A-Za-z_]\w*)\s*\(", ts_text))):
            if call not in bindings:
                problems.append(f"Bootstrap.ts calls unbound EditorScriptPanel.{call}()")
    else:
        problems.append(f"missing {BOOTSTRAP_TS}")
    return problems


def static_gate(build_dir: Path) -> None:
    wiring = wiring_problems()
    reflection = reflection_problems(build_dir)
    if wiring or reflection:
        for problem in wiring + reflection:
            print(f"  - {problem}")
        print(f"[FAIL] static gate: wiring={len(wiring)} reflection={len(reflection)} problem(s)")
        sys.exit(1)
    print("[OK] wiring: EditorUI host / VM shutdown / ZCLASS facade / shared widget tree / CMake")
    print(f"[OK] reflection: {len(WINDOW_METHODS)} ZFUNCTION signatures match zengine-editor.d.ts, "
          "and every Bootstrap.ts facade call is bound")


# ---------------------------------------------------------------------------
# Main
# ---------------------------------------------------------------------------
def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--build-dir", default=str(ROOT / "build"))
    parser.add_argument("--config", default="Debug")
    parser.add_argument("--positive-only", action="store_true",
                        help="skip all source-mutation negative controls")
    parser.add_argument("--wiring-only", action="store_true",
                        help="run only the static wiring + reflection gates")
    args = parser.parse_args()
    build_dir = Path(args.build_dir)

    static_gate(build_dir)
    if args.wiring_only:
        return 0

    build(build_dir, args.config)
    exe = exe_path(build_dir, args.config)
    if not exe.is_file():
        print(f"[FAIL] missing test executable: {exe}")
        return 1
    rc, text = run([str(exe)], "positive run")
    total, failures, checks = parse_result(text)
    if rc != 0 or failures != 0 or total < 60 or len(checks) != total:
        print(f"[FAIL] positive run: exit={rc} checks={total} failures={failures}")
        print(text[-4000:])
        return 1
    print(f"[OK] positive: {total}/{total} checks PASS "
          "(registry / host / real paint / real mouse injection / rebuild)")

    if args.positive_only:
        return 0

    # --- product-wiring negative controls (static gate must reject them) -----
    for name, path, needle, replacement in WIRING_MUTATIONS:
        original = path.read_text(encoding="utf-8")
        if original.count(needle) != 1:
            print(f"[FAIL] wiring mutation seam {needle!r} occurs "
                  f"{original.count(needle)} times (expected 1)")
            return 1
        try:
            path.write_text(original.replace(needle, replacement), encoding="utf-8")
            problems = wiring_problems()
            # The gate must report THIS exact fragment as missing, not merely
            # fail for some unrelated reason.
            ok = any(f"missing {needle.strip()!r}" in p for p in problems)
            print(f"[{'OK' if ok else 'FAIL'}] wiring mutation {name}: "
                  f"static gate named the missing fragment={ok} problems={len(problems)}")
            if not ok:
                for p in problems:
                    print(f"  - {p}")
                return 1
        finally:
            path.write_text(original, encoding="utf-8")

    # --- runtime source mutations (specific CHECKs must turn red) -----------
    for name, path, needle, replacement, must_fail in SOURCE_MUTATIONS:
        original = path.read_text(encoding="utf-8")
        if original.count(needle) != 1:
            print(f"[FAIL] mutation seam {needle!r} in {path.name} occurs "
                  f"{original.count(needle)} times (expected 1)")
            return 1
        try:
            path.write_text(original.replace(needle, replacement), encoding="utf-8")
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
            path.write_text(original, encoding="utf-8")

    # Leave a clean, positively-verified tree behind.
    build(build_dir, args.config)
    rc, text = run([str(exe)], "restored run")
    total, failures, _ = parse_result(text)
    if rc != 0 or failures != 0 or wiring_problems() or reflection_problems(build_dir):
        print(f"[FAIL] restored tree: exit={rc} checks={total} failures={failures}")
        return 1
    print(f"[OK] restored: all sources back to original, {total}/{total} checks PASS, static gates clean")
    return 0


if __name__ == "__main__":
    sys.exit(main())
