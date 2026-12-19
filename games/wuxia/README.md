# Wandering Blade (Godot host)

Playable 3D wuxia open world on Godot 4.3: Godot owns the window, render loop and
scene graph; the art is authored by AI through headless Blender (bpy scripts in
`projects/WanderingBlade/art/gen/`, specs in `art/spec/`). This is the
"open-source host engine" side of the ZEngine capability-slicing plan.

## Assets (all regenerable)

| GLB | Spec | Generator |
|---|---|---|
| `assets/hero.glb` (detailed wuxia swordsman, 63 meshes / 10 materials) | `art/spec/hero.json` | `art/gen/build_hero.py` |
| `assets/world.glb` (320x320 height field, 5 regions, 166 meshes) | `art/spec/world.json` | `art/gen/build_world.py` |
| `assets/warden.glb` | `art/spec/warden.json` | `art/gen/build_warden.py` |
| `assets/courtyard.glb` (small courtyard sample, currently not instanced) | `art/spec/courtyard.json` | `art/gen/build_courtyard.py` |

```sh
blender -b --python projects/WanderingBlade/art/gen/build_world.py -- \
    --spec projects/WanderingBlade/art/spec/world.json --out /sdcard/Download/DSH-Go/world.glb
```

Copy the GLB into `games/wuxia/assets/` and let Godot import it (`.godot/` is
gitignored, `*.glb.import` files are checked in).

## Game logic

`scenes/main.tscn` holds one `Main` node with [scripts/main.gd](scripts/main.gd),
which builds the world at runtime: the world GLB, sky with distance fog (70..250),
sun, `CharacterBody3D` player with the hero GLB, six stone wardens (one GLB
instantiated six times across the regions), a wide third-person follow camera
(68° FOV, far 800) and a CanvasLayer HUD with region name, POS, nearest-foe
distance and a 148px minimap. `main.gd` mirrors `TerrainH` so the player and
wardens sit on the height field; AI stays local (strike 4.5, retaliation 3.0).
Rules are ported from
`projects/WanderingBlade/Scripts/BladeDirector.ts`:
WASD move, LeftShift sprint, 1/2/3 technique, Space/J strike, Q gather qi;
Hard > Soft > Odd > Hard (x1.5 / x0.65), three chapters of wardens.
On phones a full-screen [scripts/touch_controls.gd](scripts/touch_controls.gd) layer
adds a left virtual joystick and right buttons 击 / 硬 / 软 / 奇 / 气 / 疾 via
`InputEventScreenTouch` (mouse fallback for desktop). `selftest.gd` simulates
joystick drags and button presses as an offline gate.
Split scripts: `player.gd`, `warden.gd`, `camera_rig.gd`, `hud.gd`, `minimap.gd`,
`touch_controls.gd`.

## Headless gates (aarch64 host)

```sh
G=/root/workspace/.build-deps/godot/Godot_v4.3-stable_linux.arm64
$G --headless --path games/wuxia --editor --quit      # import GLBs
$G --headless --path games/wuxia --quit-after 120      # run 120 frames
$G --headless --path games/wuxia --script res://tests/selftest.gd  # rule gate
```

Expected: `WUXIA_DIRECTOR_READY ... wardens=6 world=true`,
`WUXIA_ASSETS world_meshes=166 hero_nodes=65 warden_nodes=12`,
`WUXIA_RULES_OK=true ... touch_joy=-1 touch_technique=Soft` with exit 0.
The headless (dummy rendering driver) run may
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
