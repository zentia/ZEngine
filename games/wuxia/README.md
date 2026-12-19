# Wandering Blade (Godot host)

Playable 3D wuxia skeleton on Godot 4.3: Godot owns the window, render loop and
scene graph; the art is authored by AI through headless Blender (bpy scripts in
`projects/WanderingBlade/art/gen/`, specs in `art/spec/`). This is the
"open-source host engine" side of the ZEngine capability-slicing plan.

## Assets (all regenerable)

| GLB | Spec | Generator |
|---|---|---|
| `assets/hero.glb` (detailed wuxia swordsman, 63 meshes / 10 materials) | `art/spec/hero.json` | `art/gen/build_hero.py` |
| `assets/courtyard.glb` | `art/spec/courtyard.json` | `art/gen/build_courtyard.py` |
| `assets/warden.glb` | `art/spec/warden.json` | `art/gen/build_warden.py` |

```sh
blender -b --python projects/WanderingBlade/art/gen/build_courtyard.py -- \
    --spec projects/WanderingBlade/art/spec/courtyard.json --out /sdcard/Download/DSH-Go/courtyard.glb
```

Copy the GLB into `games/wuxia/assets/` and let Godot import it (`.godot/` is
gitignored, `*.glb.import` files are checked in).

## Game logic

`scenes/main.tscn` holds one `Main` node with [scripts/main.gd](scripts/main.gd),
which builds the world at runtime: courtyard, sky, sun, `CharacterBody3D` player
with the hero GLB, six stone wardens (one GLB instantiated six times), a
follow camera and a CanvasLayer HUD. Rules are ported from
`projects/WanderingBlade/Scripts/BladeDirector.ts`:
WASD move, LeftShift sprint, 1/2/3 technique, Space/J strike, Q gather qi;
Hard > Soft > Odd > Hard (x1.5 / x0.65), three chapters of wardens.
Split scripts: `player.gd`, `warden.gd`, `camera_rig.gd`, `hud.gd`.

## Headless gates (aarch64 host)

```sh
G=/root/workspace/.build-deps/godot/Godot_v4.3-stable_linux.arm64
$G --headless --path games/wuxia --editor --quit      # import GLBs
$G --headless --path games/wuxia --quit-after 120      # run 120 frames
$G --headless --path games/wuxia --script res://tests/selftest.gd  # rule gate
```

Expected: `WUXIA_DIRECTOR_READY ... wardens=6`,
`WUXIA_ASSETS courtyard_meshes=59 hero_nodes=65 warden_nodes=12`,
`WUXIA_RULES_OK=true` with exit 0. The headless (dummy rendering driver) run may
log `ERROR: Parameter "m" is null` from `mesh_get_surface_count` while importing
GLB meshes; that is a dummy-driver limitation, not an asset/project error.

## Android export (真机试玩)

`export_presets.cfg` is an arm64-v8a-only Android preset
(`com.zentia.wanderingblade`, min SDK 21, target 34) with `use_gradle_build=false`,
so no Gradle/Android Studio is needed. On this host:

- `Godot_v4.3-stable_export_templates.tpz` → `~/.local/share/godot/export_templates/4.3.stable/`
  (only `android_debug.apk`, `android_release.apk`, `android_source.zip`, `version.txt`).
- Godot Editor Settings: `export/android/java_sdk_path=/usr/lib/jvm/java-17-openjdk-arm64`,
  `export/android/android_sdk_path=/root/workspace/.build-deps/android-sdk` — a
  minimal SDK layout assembled from symlinks to the system `aapt`/`apksigner`/
  `zipalign`/`adb` plus `platform-34/android.jar`.
- Godot's auto-generated debug keystore signs `--export-debug`; `--export-release`
  needs a configured release keystore.

```sh
G=/root/workspace/.build-deps/godot/Godot_v4.3-stable_linux.arm64
$G --headless --path games/wuxia --export-debug "Android" \
    /sdcard/Download/DSH-Go/WanderingBlade-godot-debug.apk
apksigner verify --min-sdk-version 21 \
    /sdcard/Download/DSH-Go/WanderingBlade-godot-debug.apk
```
