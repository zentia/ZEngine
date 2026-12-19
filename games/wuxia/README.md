# Wandering Blade (Godot host)

Playable 3D wuxia spherical world on Godot 4.3: Godot owns the window, render loop and
scene graph; the art is authored by AI through headless Blender (bpy scripts in
`projects/WanderingBlade/art/gen/`, specs in `art/spec/`). This is the
"open-source host engine" side of the ZEngine capability-slicing plan.

## Assets (all regenerable)

| GLB | Spec | Generator |
|---|---|---|
| `assets/hero.glb` (detailed wuxia swordsman, 63 meshes / 10 materials) | `art/spec/hero.json` | `art/gen/build_hero.py` |
| `assets/planet.glb` (1:1 Earth-shaped globe: real elevation relief + 4K daymap, forests, 5 landmarks) | `art/spec/planet.json` | `art/gen/build_planet.py` |
| `assets/elevation_lut.json` (289x145 elevation lookup baked from `art/elevation.jpg`) | `art/spec/planet.json` | `art/gen/build_planet.py` |
| `assets/details.glb` (real river centerlines + biome forest trees) | `art/spec/details.json` | `art/gen/build_geo_details.py` |
| `assets/warden.glb` | `art/spec/warden.json` | `art/gen/build_warden.py` |
| `assets/courtyard.glb` (small courtyard sample, currently not instanced) | `art/spec/courtyard.json` | `art/gen/build_courtyard.py` |
| `assets/world.glb` (flat-world predecessor, currently not instanced) | `art/spec/world.json` | `art/gen/build_world.py` |

```sh
blender -b --python projects/WanderingBlade/art/gen/build_planet.py -- \
    --spec projects/WanderingBlade/art/spec/planet.json --out /sdcard/Download/DSH-Go/planet.glb
```

Copy the GLB into `games/wuxia/assets/` and let Godot import it (`.godot/` is
gitignored, `*.glb.import` files are checked in).

The sphere uses an equirectangular UV (`u=(lon+pi)/2pi`, `v=(lat+pi/2)/pi`) and
`art/earth_daymap.jpg` (4096x2048 NASA Blue Marble-derived daymap, from
`turban/webgl-earth`) as an Image Texture; the glTF exporter embeds it into the
GLB, so Godot imports a `planet_earth_daymap.jpg*.ctex` automatically.
`art/elevation.jpg` (4096x2048 real elevation/bump map, same webgl-earth set)
is sampled onto a 288x144 lon/lat mesh; `relief_scale=500` exaggerates the
1:1000 heights so real ranges (Himalaya, Andes, Rockies) and flat sea level are
visible. `build_planet.py` also writes `elevation_lut.json`, which `main.gd`
loads for exactly matching ground height.
`art/rivers.geojson` (Natural Earth 50m river/lake centerlines, 462 features)
is baked into blue ribbon bands, and forest trees are placed wherever the real
daymap is green and the elevation is above sea level (8264 trees, 2 merged
meshes). River width and tree height are exaggerated for visibility.

Scale boundary: geometry is rendered at 1:1000 (R=6371 m stands for 6371 km);
lon/lat, elevation, rivers, daymap and biome masks are real Earth data. A true
1:1 metre-scale radius with visible single trees/rivers needs floating-origin
plus local LOD/clipmap terrain - a separate, much larger effort.

## 1:1 surface mode (地 button)

[scripts/surface_world.gd](scripts/surface_world.gd) implements that next step:
the real Earth radius (6.371e6 m) is kept as double lon/lat, while ALL render
coordinates are local to the player (metre scale, float32-safe). Three clipmap
levels (512 m / 2 km / 8 km blocks) sample the real elevation LUT plus fBm
detail, colour vertices from the real daymap, and place 20 m MultiMesh trees on
green biome pixels. Moving 256 m recentres the origin and rebuilds blocks
(floating origin). 地 toggles this mode vs. the global orbit preview; joystick
or WASD walks, Shift sprints.
Recentring uses horizontal travel only (altitude alone must not trigger it).
In orbit view, pressing + at the closest zoom (1.25 radii) also lands directly
in this surface mode. Inside surface mode + switches to a first-person
eye-height (1.7 m) view of the 1.8 m hero, - returns to third person.
The surface has smooth normals and a constant sea level; sea/coast/river/lake
faces use a second `Earth_Ocean` material on the same daymap (roughness 0.22,
metallic 0.15) for a water-like sheen instead of faceted blue blocks.

## Game logic

`scenes/main.tscn` holds one `Main` node with [scripts/main.gd](scripts/main.gd),
which builds the globe at runtime: the planet GLB (render radius 6371 m,
1:1000 of Earth's 6371 km radius; 288x144 lon/lat grid driven by the real
elevation map, with daymap rivers/lakes/oceans and merged forest meshes), a procedural sky with
distance fog (120..3000), sun,
`CharacterBody3D` player with the hero GLB, six stone wardens at region anchors,
a camera that follows the local tangent frame and uses the radial vector as up
(68° FOV, far 20000), and a CanvasLayer HUD with region name, LAT/LON,
nearest-foe distance and a 148px equirectangular minimap.
`main.gd` bilinearly samples the same elevation LUT so the player, wardens and
landmarks sit on the real relief; `sphere_move()` walks along east/north tangents and reprojects
onto the sphere, with `basis_at()`/`look_at(..., up)` keeping everything radially
upright. AI stays local (strike 4.5, retaliation 3.0). Rules are ported from
`projects/WanderingBlade/Scripts/BladeDirector.ts`:
WASD move, LeftShift sprint, 1/2/3 technique, Space/J strike, Q gather qi;
Hard > Soft > Odd > Hard (x1.5 / x0.65), three chapters of wardens.
On phones a full-screen [scripts/touch_controls.gd](scripts/touch_controls.gd) layer
adds a left virtual joystick and right buttons 击 / 硬 / 软 / 奇 / 气 / 疾 / 瞰 via
`InputEventScreenTouch` (mouse fallback for desktop). `selftest.gd` simulates
joystick drags and button presses as an offline gate.
`emulate_mouse_from_touch` is off (one touch = one ScreenTouch, no duplicate
mouse event toggling a button twice); buttons highlight gold while held.
瞰 (or keyboard O) toggles a space orbit view (camera at 2.6 radii looking at
the globe centre, fog off, far 60000) so the whole textured Earth is visible;
toggle again to return to the third-person surface view.
In orbit view the globe zoom is effectively unlimited: + / - buttons, pinch and
mouse wheel all apply a constant *ratio* (`zoom_orbit()` multiplies by
`exp(delta)`), from 1.25 radii (outside the largest atmosphere shell R+700 and
far enough for the 4K daymap to have usable resolution) to 100000 radii;
camera far grows with the zoom. HUD shows ZOOM.
Orbit view also swaps the sky to a `PanoramaSkyMaterial` using
`assets/starfield.png` (4096x2048 galaxy starfield) for a universe backdrop,
with flat ambient light; the surface view keeps the procedural blue sky.
A cloud shell uses `assets/clouds_rgba.png`, baked by
`art/gen/convert_clouds.py` from the indexed `art/clouds.png` (PLTE + tRNS):
the tRNS alpha is the cloud amount, not the near-white palette RGB. Godot reads
it as a transparent `StandardMaterial3D` albedo texture and rotates it slowly;
a slightly larger `cull_front` additive Fresnel shell draws the blue rim.
The atmosphere is three concentric additive shells (R+120 / +320 / +700) with
decreasing alpha and a cyan-to-deep-blue gradient plus `sun_dir` modulation, so
the limb fades smoothly into space instead of a single hard-edged film. The
cloud shell sits at R+180 so its grazing edge no longer forms a visible ring.
It is rotatable too: single-finger drag (or arrow keys) changes orbit lon/lat,
and 转 / keyboard R toggles slow auto-spin; `rotate_orbit()` clamps latitude.
Split scripts: `player.gd`, `warden.gd`, `camera_rig.gd`, `hud.gd`, `minimap.gd`,
`touch_controls.gd`.

## Headless gates (aarch64 host)

```sh
G=/root/workspace/.build-deps/godot/Godot_v4.3-stable_linux.arm64
$G --headless --path games/wuxia --editor --quit      # import GLBs
$G --headless --path games/wuxia --quit-after 120      # run 120 frames
$G --headless --path games/wuxia --script res://tests/selftest.gd  # rule gate
```

Expected: `WUXIA_DIRECTOR_READY ... wardens=6 planet=true radius=6371`,
`WUXIA_ASSETS planet_meshes=13 hero_nodes=65 warden_nodes=12`,
`WUXIA_RULES_OK=true ... globe_radius=6432 touch_joy=-1 touch_technique=Soft`
with exit 0.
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
