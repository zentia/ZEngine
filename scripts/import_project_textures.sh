#!/usr/bin/env bash
# Generate Texture2D .zasset products for an Android Player project.
#
# Why this exists: Android builds skip the desktop Editor (GLFW host), so the
# Texture2D import products under <content>/_Generated/Textures/ are never
# generated on the device.  Materials then log "legacy texture path could not
# be resolved to a Texture2D asset" and render without textures.
#
# The headless ZEditor build runs in the Ubuntu proot on the phone with no X11
# display: EditorAssetManager::Initialize() calls
# TextureImporter::ImportProjectTextures(), which seeds
# <content>/_Generated/Textures/<rel>.zasset from every source image.  One
# unattended run is enough; the import is idempotent (skips existing products).
# This is far lighter than porting the Editor to Android as an editor.apk.
#
# Usage:
#   scripts/import_project_textures.sh [project_dir] [zeditor_binary]
set -euo pipefail

REPO="$(cd "$(dirname "$0")/.." && pwd)"
PROJECT="${1:-$REPO/../.build-deps/ZGameSmoke-project}"
ZEDITOR="${2:-$REPO/bin/Debug/ZEditor}"

if [[ ! -x "$ZEDITOR" ]]; then
    echo "headless ZEditor not found: $ZEDITOR" >&2
    echo "Build it first: cmake --build build/headless --target ZEditor" >&2
    exit 1
fi
ZPROJECT="$PROJECT/ZGameSmoke.zproject"
if [[ ! -f "$ZPROJECT" ]]; then
    echo "project not found: $ZPROJECT" >&2
    exit 1
fi

BEFORE=$(find "$PROJECT/asset/_Generated/Textures" -name '*.zasset' 2>/dev/null | wc -l || true)
echo "Texture2D products before: $BEFORE"

# --pie 2 runs an unattended PIE smoke for 2s so the editor reaches
# START_SYSTEM() and shuts down normally without a window.
timeout 60 "$ZEDITOR" -p "$ZPROJECT" --pie 2 2>&1 | tail -12 || {
    rc=$?
    echo "ZEditor exited with $rc; products may still have been written (see below)." >&2
}
AFTER=$(find "$PROJECT/asset/_Generated/Textures" -name '*.zasset' 2>/dev/null | wc -l || true)
echo "Texture2D products after:  $AFTER"
find "$PROJECT/asset/_Generated/Textures" -name '*.zasset' 2>/dev/null | sed "s|$PROJECT/||" | sort

# Cook the Android (ASTC) variants. Mobile GPUs cannot sample BC7, and the
# Vulkan backend now uploads block-compressed mip chains directly. The cook is
# incremental, but a single ASTC 1024x1024 encode can take minutes, so allow
# enough time and re-run if the timeout cut the pass short.
echo "Cooking Android ASTC variants..."
timeout 900 "$ZEDITOR" -p "$ZPROJECT" --cook android 2>&1 | tail -4 || true
COOKED=$(find "$PROJECT/Intermediate/Cooked/Android" -name '*.zasset' 2>/dev/null | wc -l || true)
echo "Android cooked variants: $COOKED (expected $AFTER)"
echo "Done. Re-run scripts/build_android_aarch64_apk.py to package the products."
