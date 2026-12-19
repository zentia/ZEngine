#!/usr/bin/env python3
"""Build an Android APK that boots the Wandering Blade level on ZGameAndroid.

The Android player unpacks a project tree from ``assets/zengine/`` and opens the
``startup_level`` in its ``.zproject``. WanderingBlade's own tree is a Windows
desktop project: the shipped game is a standalone Win32 + D3D11 binary, and its
``asset/objects`` prefab tree is shared with the engine through a Windows
junction, so copying that tree into an APK would leave the level's ten prefab
references dangling.

This script assembles an Android project tree by layering the WanderingBlade
level, script and ScriptRegistry entry onto a known-good Android project base
(the ZGameSmoke project, which already carries the prefab/mesh/texture tree and
the cooked assets the player needs), then delegates to
``build_android_aarch64_apk.py`` for manifest/so packaging and signing.

Usage::

    python3 scripts/build_wandering_blade_android_apk.py \
        --deps /root/workspace/.build-deps \
        --out /sdcard/Download/DSH-Go
"""

from __future__ import annotations

import argparse
import json
import pathlib
import shutil
import subprocess
import sys

SCRIPT_GUID = "e293ddedcbc55575afe9aecd08192e44"
SCRIPT_CLASS = "BladeDirector"
SCRIPT_PATH = "Scripts/BladeDirector.ts"
COMPILED_PATH = "Intermediate/Scripts/BladeDirector.js"


def main() -> None:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--repo", type=pathlib.Path,
                    default=pathlib.Path(__file__).resolve().parents[1])
    ap.add_argument("--deps", type=pathlib.Path,
                    default=pathlib.Path("/root/workspace/.build-deps"))
    ap.add_argument("--base", type=pathlib.Path, default=None,
                    help="known-good Android project tree (default: <deps>/ZGameSmoke-project)")
    ap.add_argument("--work", type=pathlib.Path,
                    default=pathlib.Path("/tmp/wanderingblade-android-project"))
    ap.add_argument("--out", type=pathlib.Path,
                    default=pathlib.Path("/sdcard/Download/DSH-Go"))
    ap.add_argument("--name", default="WanderingBlade-arm64-debug.apk")
    args = ap.parse_args()

    repo = args.repo.resolve()
    base = (args.base or args.deps / "ZGameSmoke-project").resolve()
    wb = repo / "projects" / "WanderingBlade"
    work = args.work.resolve()
    for path, what in [(base, "base project"), (wb, "WanderingBlade project")]:
        if not path.is_dir():
            sys.exit(f"{what} not found: {path}")

    # Rebuild the layered tree from scratch so a stale scene/script never leaks
    # into a new APK.
    if work.exists():
        shutil.rmtree(work)
    shutil.copytree(base, work)

    zproject = work / next(p.name for p in work.glob("*.zproject"))
    text = zproject.read_text()
    text = text.replace("name: ZGameSmoke", "name: WanderingBlade")
    text = text.replace("startup_level: asset/level/1-1.scene",
                        "startup_level: asset/level/wandering_blade.scene")
    zproject.write_text(text)
    zproject.rename(work / "WanderingBlade.zproject")

    registry_path = work / "AssetRegistry" / "script_registry.json"
    registry = json.loads(registry_path.read_text())
    registry["entries"] = [e for e in registry["entries"] if e.get("guid") != SCRIPT_GUID]
    registry["entries"].append({"guid": SCRIPT_GUID,
                                "path": SCRIPT_PATH,
                                "class": SCRIPT_CLASS,
                                "compiled": COMPILED_PATH})
    registry_path.write_text(json.dumps(registry, indent=4) + "\n")

    copies = [
        (wb / "asset/level/wandering_blade.scene", work / "asset/level/wandering_blade.scene"),
        (wb / "Scripts/BladeDirector.ts", work / SCRIPT_PATH),
        # tsc output is shipped as a .dist file so no Node toolchain is needed
        # on the build host.
        (wb / "tools/BladeDirector.js.dist", work / COMPILED_PATH),
    ]
    for src, dst in copies:
        dst.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(src, dst)

    packer = repo / "scripts" / "build_android_aarch64_apk.py"
    subprocess.run([sys.executable, str(packer),
                    "--deps", str(args.deps),
                    "--project", str(work),
                    "--out", str(args.out),
                    "--name", args.name], check=True)
    print(f"WanderingBlade Android APK: {args.out / args.name}")


if __name__ == "__main__":
    main()
