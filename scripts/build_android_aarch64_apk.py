#!/usr/bin/env python3
"""Package an installable ZEngine Android APK on an aarch64 Linux host.

The stock path (zbuild_android.py -> Gradle/AGP 8.5.2) needs aapt2 and the
NDK's prebuilt clang.  Both are linux-x86_64 binaries; on aarch64 they cannot
execute, and AGP publishes no linux-arm64 aapt2.  This script builds the APK
from native pieces instead:

  * libZGameAndroid.so built with engine/toolchain/android_host_clang.cmake
  * aapt (v1, distro arm64 package) + android.jar from platform-34
  * zipalign / keytool / apksigner (arm64 + pure Java)

The assets/zengine/ tree matches what zbuild_android.py's populate_assets()
produces, so AndroidMain.cpp's ExtractPackagedAssets() can consume it.

Usage:
  python3 scripts/build_android_aarch64_apk.py \
      --deps /path/to/.build-deps --out /path/to/output
"""
from __future__ import annotations

import argparse
import os
import shutil
import subprocess
import sys
import time
import zipfile
from pathlib import Path


def run(cmd: list[str]) -> None:
    print("+", " ".join(cmd), flush=True)
    subprocess.run(cmd, check=True)


def find_one(base: Path, pattern: str, what: str) -> Path:
    hits = sorted(base.glob(pattern))
    if not hits:
        sys.exit(f"{what} not found under {base} (pattern {pattern})")
    return hits[-1]


def prepare_manifest(repo: Path, work: Path) -> None:
    work.mkdir(parents=True, exist_ok=True)
    (work / "res/values").mkdir(parents=True, exist_ok=True)
    manifest_dir = repo / "engine/Source/Player/Android/src/main"
    text = (manifest_dir / "AndroidManifest.xml").read_text()

    # AGP takes the package name from build.gradle's `namespace` and injects
    # uses-sdk during manifest merging.  aapt v1 does neither.
    text = text.replace(
        '<manifest xmlns:android=',
        '<manifest package="com.zengine.player" xmlns:android=',
        1,
    )
    text = text.replace(
        '    <uses-feature',
        '    <uses-sdk android:minSdkVersion="26" android:targetSdkVersion="34" />\n\n'
        '    <uses-feature',
        1,
    )
    # Anchor on the element: the same literal also appears inside a comment,
    # and replacing the first occurrence would corrupt that comment instead.
    text = text.replace(
        '    <application\n',
        '    <application\n        android:debuggable="true"\n'
        '        android:extractNativeLibs="true"\n',
        1,
    )
    (work / "AndroidManifest.xml").write_text(text)
    shutil.copy2(manifest_dir / "res/values/strings.xml",
                 work / "res/values/strings.xml")


def add_payload(base: Path, raw: Path, so: Path, ndk_libcxx: Path,
                project: Path) -> None:
    needed = subprocess.run(
        ["readelf", "-d", str(so)], text=True,
        stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
    ).stdout
    libs = [n.split("[")[1].split("]")[0]
            for n in needed.splitlines() if "(NEEDED)" in n]
    print("NEEDED:", ", ".join(sorted(set(libs))))

    with zipfile.ZipFile(base, "r") as zin, zipfile.ZipFile(raw, "w") as zout:
        for item in zin.infolist():
            zout.writestr(item, zin.read(item.filename))
        # Native libs must be STORED (uncompressed) and page-aligned by zipalign.
        zout.write(so, "lib/arm64-v8a/libZGameAndroid.so",
                   compress_type=zipfile.ZIP_STORED)
        # -stdlib=libc++ resolves through NDK's libc++.so linker script to the
        # shared runtime.  Not a system lib: it has to ship in the APK or
        # dlopen fails at launch.  Detect rather than assume.
        if "libc++_shared.so" in libs:
            zout.write(ndk_libcxx, "lib/arm64-v8a/libc++_shared.so",
                       compress_type=zipfile.ZIP_STORED)
        # Platform-cooked texture variants live under
        # Intermediate/Cooked/Android/_Generated/Textures/<rel>. The player
        # resolves the same <rel> under asset/ (via GetGeneratedTexturePath),
        # so overlay those bytes onto the editor-preview BC7 products instead of
        # shipping a second, unreferenced copy.
        cooked = project / "Intermediate" / "Cooked" / "Android"
        overlay: dict[str, Path] = {}
        if cooked.is_dir():
            for f in cooked.rglob("*.zasset"):
                rel = str(f.relative_to(cooked)).replace(os.sep, "/")
                overlay["asset/" + rel] = f

        asset_rels: list[str] = []
        for src in sorted(project.rglob("*")):
            if src.is_dir() or ".git" in src.parts:
                continue
            rel = str(src.relative_to(project)).replace(os.sep, "/")
            # The Player's extraction fingerprint hashes name + size. Write the
            # REAL byte count of the file we ship (overlay may replace `src`),
            # otherwise content-only changes never trigger a re-extract.
            payload = overlay.get(rel, src)
            asset_rels.append(f"{rel} {payload.stat().st_size}")
            zout.write(payload, "assets/zengine/" + rel)
        if overlay:
            print(f"cooked texture overlay: {len(overlay)} files -> asset/")
        # Empty Bundles/ is tolerated: PlayerShell::PreparePackagedRuntime()
        # returns false from FindPackagedBuild -> source-tree launch fallback.
        zout.writestr("assets/zengine/Build/Android/Bundles/.keep", "")
        asset_rels.append("Build/Android/Bundles/.keep 0")
        # Bump on every rebuild so ExtractPackagedAssets' content stamp changes:
        # an overwrite install must re-extract, or a stale (wrongly extracted)
        # project tree survives under app-private storage.
        stamp_text = f"{int(time.time())}\n"
        zout.writestr("assets/zengine/.zengine_build_stamp", stamp_text)
        asset_rels.append(f".zengine_build_stamp {len(stamp_text)}")
        # Explicit manifest: AAssetManager_openDir() is unreliable for nested
        # trees on some devices.  AndroidMain.cpp reads this instead of walking
        # directories, so every project file lands on disk.
        zout.writestr("assets/zengine/.zengine_asset_list",
                      "\n".join(asset_rels) + "\n")


def main() -> None:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--repo", type=Path,
                    default=Path(__file__).resolve().parents[1],
                    help="ZEngine repository root")
    ap.add_argument("--deps", type=Path,
                    default=os.environ.get("ZENGINE_BUILD_DEPS"),
                    help="directory holding NDK + platform-34 downloads")
    ap.add_argument("--out", type=Path,
                    default=os.environ.get("ZENGINE_APK_OUT", "."),
                    help="directory for the final APK")
    ap.add_argument("--project", type=Path, default=None,
                    help="project tree to place in assets/zengine/ "
                         "(default: projects/DeviceSmoke)")
    ap.add_argument("--name", default="ZEngine-arm64-debug.apk")
    args = ap.parse_args()

    repo = args.repo.resolve()
    deps = (args.deps or repo / ".build-deps").resolve()
    work = deps / "apk-publish"
    project = (args.project or repo / "projects/DeviceSmoke").resolve()
    if not project.is_dir():
        sys.exit(f"project dir not found: {project}")

    so = find_one(repo / "build/android-arm64", "**/libZGameAndroid.so",
                  "libZGameAndroid.so (build ZGameAndroid first)")
    jar = find_one(deps / "platform-34", "**/android.jar", "android.jar")
    ndk_libcxx = find_one(deps / "android-ndk-r27",
                          "**/usr/lib/aarch64-linux-android/libc++_shared.so",
                          "libc++_shared.so")
    print(f"native lib: {so} ({so.stat().st_size / 1024 / 1024:.1f} MB)")

    prepare_manifest(repo, work)
    base = work / "base.apk"
    run(["aapt", "package", "-f",
         "-M", str(work / "AndroidManifest.xml"),
         "-S", str(work / "res"), "-I", str(jar), "-F", str(base)])

    raw = work / "raw.apk"
    add_payload(base, raw, so, ndk_libcxx, project)

    aligned = work / "aligned.apk"
    run(["zipalign", "-f", "-p", "4", str(raw), str(aligned)])

    ks = deps / "debug.keystore"
    if not ks.exists():
        run(["keytool", "-genkeypair", "-keystore", str(ks),
             "-alias", "androiddebugkey", "-keyalg", "RSA", "-keysize", "2048",
             "-validity", "10000", "-storepass", "android", "-keypass", "android",
             "-dname", "CN=Android Debug,O=Android,C=US"])
    signed = work / "signed.apk"
    run(["apksigner", "sign", "--ks", str(ks),
         "--ks-pass", "pass:android", "--key-pass", "pass:android",
         "--min-sdk-version", "26", "--out", str(signed), str(aligned)])
    run(["apksigner", "verify", "--min-sdk-version", "26", str(signed)])

    args.out.mkdir(parents=True, exist_ok=True)
    final = args.out / args.name
    shutil.copy2(signed, final)
    print(f"\nAPK ready: {final} ({final.stat().st_size / 1024 / 1024:.1f} MB)")


if __name__ == "__main__":
    main()
