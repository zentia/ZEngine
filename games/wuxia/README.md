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

The sphere uses an equirectangular UV (`u=(lon+pi)/2pi`, `v=1-(lat+pi/2)/pi`
in the imported glTF; the Blender generator writes `v=(lat+pi/2)/pi`) and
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
levels (512 m / 48 seg, 2 km / 20 seg, 8 km / 8 seg) share ONE height field:
real metre-scale elevation from the LUT, Earth curvature, and a 4-octave
value-noise relief (400 m down to 48 m wavelength) fixed to the lon/lat grid
so floating-origin recentring never shifts the pattern; short wavelengths fade
with distance to avoid aliasing on coarse rings. 20 m MultiMesh trees sit on
green biome pixels. Moving 256 m recentres the origin and rebuilds blocks
(floating origin). 地 toggles this mode vs. the global orbit preview; joystick
or WASD walks, Shift sprints.
Recentring uses horizontal travel only (altitude alone must not trigger it).
View is freely rotatable: single-finger drag or arrow keys apply unbounded
yaw/pitch (`rotate_view()`), with a 26 m orbit camera in third person and a
1.7 m eye in first person. Camera height is clamped above the local terrain
so looking straight up/down never digs underground. + / - switch view modes.
Zoom is continuous across the scale boundary: from the closest orbit zoom (1.25
radii) one more zoom-in step — wheel, pinch or + — lands **directly in a
first-person eye-height (1.7 m) view**, so no separate 地 button is needed to
reach a human-scale perspective. Zooming out reverses the chain: first person
→ third person → orbit view (`zoom_orbit()` / `touch_controls.gd`). HUD shows
`1:1 SURFACE · FIRST PERSON` and `EYE 1.7 m / ELEV ... m` instead of the orbit
ZOOM/ALT, with lon/lat taken from the floating-origin player.
Clipmap triangles wind with +Y normals (an inverted winding culled the ground
and left only blue sky and trees) and carry equirect UVs. The 4096x2048 daymap
is ~9.7 km per pixel at 1:1 scale, so a local clipmap samples essentially one
colour: the ground uses a layered spatial `ShaderMaterial` (Unity Terrain / UE
Landscape style) with the daymap as `source_color` texture, a periodic 256x256
detail texture tiling every 32 m (12.5 cm/texel, generated at runtime with
mipmaps), slope-based bare-soil/rock and altitude-based snow layers, plus
noise-driven normal perturbation. World-space slope comes from screen
derivatives (`dFdx/dFdy`) because `NORMAL` is view-space; mipmaps avoid the
horizontal colour band a manual distance fade used to produce.
The surface has smooth normals and a constant sea level; sea/coast/river/lake
faces use a second `Earth_Ocean` material on the same daymap (roughness 0.22,
metallic 0.15) for a water-like sheen instead of faceted blue blocks.

**Close-range terrain LOD.** The 288x144 grid (~139 units/cell) and 4K daymap
blur badly inside 1.75 radii, so `main.gd` adds a runtime LOD inside `0.75 * R`
altitude (the band reachable by the 1.25R minimum orbit zoom). It (1) overrides
the land surface with a spatial detail shader (one-texel unsharp mask +
3-octave ridged noise + tangent-space normal perturbation) and (2) builds a
64x64 `TerrainPatch` around `orbit_lon/lat`. Patch heights are bilinearly
interpolated from a cached 289x145 elevation LUT identical to the GLB's
generator, plus 3 octaves of micro-relief and a 25-unit clearance; UVs match
the flipped glTF convention above, so the patch sits on the original surface
with no seam. The span adapts to altitude (`alt/R * 3`, 0.05..0.25 rad) and
the patch rebuilds only when the focus moves or the span changes by >25%, so
dragging/zooming stays cheap. Outside the band both the override and patch are
off and the whole-globe view is byte-for-byte the original GLB; the 1:1
surface mode also hides the patch. `selftest.gd` asserts the patch toggle and
the cached height grid.

## Forbidden City (故宫, G key / 宫 button)

The landmark now prefers `assets/forbidden_city.glb`, baked by Blender from
`art/spec/forbidden_city.json` + `art/gen/build_forbidden_city.py`: real-scale
太和殿 (double-eave hip roof with glazed tile ridges, dougong brackets, lattice
windows, three-tier 须弥座 terrace and balustrades), 961 x 753 m palace walls and
corner towers, the full central axis (午门/太和门/中和殿/保和殿/乾清宫/御花园),
金水桥 + 内金水河 + 筒子河, and 金砖广场 paving covering the terrain colours,
merged into 7 material meshes (11544 faces). The parametric
Each material now uses a 512x512 tiling texture baked by
`art/gen/build_palace_textures.py` (glazed 瓦垄, 青绿旋子彩画, 金砖, 汉白玉,
朱红墙, 木纹, 水面); `build_forbidden_city.py` adds world-scale triplanar UVs
so the textures keep a constant physical size. The parametric
assembly below remains as a fallback when the GLB is absent.

## Other Chinese landmarks (景 button)

## All countries (界 button)

## Unified-scale world (宇 button, phase 1)

[scripts/unified_world.gd](scripts/unified_world.gd) is the first step towards
ONE geometry set with truly continuous zoom instead of two scenes: the render
origin follows the camera (each vertex is `global - camera_global` computed in
double before becoming float32), and a spherical clipmap pyramid rebuilds rings
whose block size grows geometrically with `cam_dist` (2 m .. 2e7 m). In this
mode + / - / joystick zoom continuously from space to eye height; no mode
jump. Phase 2 will migrate the landmarks, country borders/labels, clouds,
atmosphere and combat into this world and make 宇 the landing target of the
existing continuous zoom.

`art/countries.geojson` (Natural Earth 110m, 177 countries) is baked by
`art/gen/build_country_borders.py` into `assets/country_borders.glb`: 289 boundary
rings as thin ribbons on the globe surface (matching the elevation LUT). The 界
button toggles 177 `Label3D` country names (中文 via `SystemFont`, from
`assets/country_labels.json`); borders are always visible in orbit view, labels
only when enabled, and both are hidden in the 1:1 surface mode.

景 cycles 天安门广场 (116.391 E / 39.905 N), 长江 (114.30 E / 30.20 N) and
黄河 (114.90 E / 35.10 N), baked into local-metre GLBs by
`art/gen/build_landmarks.py` from `art/spec/landmarks.json` and the Natural Earth
river centerlines: the square has 天安门城楼, 金水桥, 纪念碑, 大会堂/国博 and
880 x 500 m paving; the rivers are real centerline ribbons with levees and a
bridge. `surface_world._sync_landmarks()` instantiates the matching GLB when
the floating origin is nearby, and the HUD shows its label.

[scripts/forbidden_city.gd](scripts/forbidden_city.gd) builds a metre-scale
landmark as modular "prefabs" (Unity prefab factory / UE modular kit style),
with no external asset: a parametric `_hall()` (three-tier stone terrace, red
wall body, colonnade, painted frieze, golden hip roof with optional 重檐) and
`_roof()` (four non-overlapping slopes, upturned eaves, ridge chiwen), assembled
into the real 961 x 753 m palace footprint — 红墙, 筒子河, 午门, 神武门,
金水桥, four corner towers, and the central axis 太和门 / 太和殿 / 中和殿 /
保和殿 / 乾清宫 / 御花园 with side palaces.

`G` or the 宫 button calls `main.goto_forbidden_city()`: it enters the 1:1
surface world, `surface_world.set_origin()` relocates the floating origin to
Beijing (116.4 E / 39.9 N), flattens the procedural relief inside 350 m (blend
back by 650 m), suppresses trees inside the palace precinct, and puts the
player on the ceremony square south of 太和殿 facing north. HUD shows `· 故宫`.
`_sync_city()` creates/shows the landmark when the origin is near Beijing;
`selftest.gd` asserts the origin, landmark nodes, viewpoint and flat ground.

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
adds a left virtual joystick and right buttons 击 / 硬 / 软 / 奇 / 气 / 疾 / 瞰 / 宫 via
`InputEventScreenTouch` (mouse fallback for desktop). `selftest.gd` simulates
joystick drags and button presses as an offline gate.
`emulate_mouse_from_touch` is off (one touch = one ScreenTouch, no duplicate
mouse event toggling a button twice); buttons highlight gold while held.
瞰 (or keyboard O) toggles a space orbit view (camera at 2.6 radii looking at
the globe centre, fog off, far 60000) so the whole textured Earth is visible;
toggle again to return to the third-person surface view. **The app starts in
orbit**: the spawn `(1.90, 0.60)` is the MOUNTAIN_GATE landmark anchor, so a
close third-person camera would sit inside the 90-unit-tall landmark's coloured
geometry and open on giant flat pink/purple/green polygons. The initial frame
syncs `camera_rig.orbit_view`, the atmosphere pass, starfield sky/fog/ambient
and camera uniforms in `_build_world()`; the third-person camera itself pulls
back to `up*140 - north*160` so O shows the landmark and terrain in full.
In orbit view the globe zoom is effectively unlimited: + / - buttons, pinch and
mouse wheel all apply a constant *ratio* (`zoom_orbit()` multiplies by
`exp(delta)`), from 1.02 radii to 100000 radii. `camera_rig.gd` slerps the
radial direction (never a 3D chord through the globe), clamps the radius to
1.07R (above the tallest exaggerated terrain), and grows `cam.far` with the
zoom while `cam.near` follows the altitude; `rotate_orbit()` scales its
angular step with altitude. At the closest zoom, `start_landing()` begins a
2.5 s CONTINUOUS zoom (1.02R -> 1.0005R) with the camera approaching the
surface, then drops into the 1:1 surface view at eye height - no instant mode
jump. Zooming out reverses the chain back to orbit.
`orbit_alt()` gives the altitude in world units (1 unit = 1 km of real Earth)
and the HUD shows both `ZOOM` and `ALT ... km` (`hud.gd`). Below 2% of the
radius the blue procedural sky and distance fog are restored
(`_sync_orbit_environment()`); above it the orbit view swaps to a
`PanoramaSkyMaterial` using `assets/starfield.png` (4096x2048 galaxy starfield)
for a universe backdrop, with dim blue ambient light. The surface view keeps
the procedural blue sky. `selftest.gd` asserts the zoom bounds, the slerp
radius clamp, the surface landing and the close-range LOD.
A cloud shell uses `assets/clouds_rgba.png`, baked by
`art/gen/convert_clouds.py` from the indexed `art/clouds.png` (PLTE + tRNS):
the tRNS alpha is the cloud amount, not the near-white palette RGB. Godot reads
it as a transparent `StandardMaterial3D` albedo texture and rotates it slowly;
the cloud shell sits at R+180 so its grazing edge forms no visible ring. It uses
`SHADING_MODE_PER_PIXEL` (not unshaded), so clouds go dark on the night side.

Atmospheric lighting is a **deferred-style full-screen pass**, not stacked
geometry: `Atmosphere` is a `CanvasLayer` (layer -1, behind the HUD) holding a
`BackBufferCopy` and a full-rect `ColorRect` with a `canvas_item` shader reading
`hint_screen_texture`. Godot 4.3 has no global deferred rendering method
(Forward+ is clustered forward), so this is the screen-space lighting pass for
the atmosphere: a **thin-shell single-scattering integral** (32 steps). The shell
is `0.032 * R` thick with `H = shell/3` density scale height; the sphere only
bounds the integration interval, and the chord length vanishes continuously at
its silhouette, so no projected ring can appear. Occlusion is **terrain-aware**:
`main.gd` bakes the same 289x145 elevation LUT used by the GLB into an
`ImageTexture` uniform, and the shader samples the real relief along each ray's
closest-approach direction (`surface_r = R + terrain_h * relief_scale`) instead
of assuming a perfect sphere. Per step it accumulates
`exp(-(r-surface_r)/H) * soft_terrain_occlusion * wide_day_ramp`, then applies a
Rayleigh-like phase and a bounded `1 - exp(-acc/150)` response. The aerial mask
is a wide, weak disc haze (`0.45`) plus the smooth sky-side arc (`0.55`): a
disc-wide mask peaking at the limb used to light up the stepped 288x144 GLB
silhouette and drew a jagged cyan/white crack along the edge. Twilight warmth
near the terminator and a camera-height fade complete the pass. `SUN_DIR` is shared by the `DirectionalLight3D` (aligned via
`Quaternion(Vector3(0,0,-1), -SUN_DIR)`, energy 1.6), the scattering pass and a
dim blue orbit ambient, so the day/night terminator is consistent everywhere;
the terminator crosses the initial orbit view (~69 deg from the sun). An earlier
R+1100 shell projected its silhouette into a giant detached blue ring at some
zooms, and a stale camera uniform while zooming displaced it further. Camera
basis, FOV, aspect and `orbit_view` strength are synced by
`main.gd::sync_atmosphere_uniforms()` right after `camera_rig.gd` moves the
camera, so the pass never renders with last frame's `cam_pos`. Three additive
`cull_front` shells were used before (R+120 / +320 / +700); each drew its own
`rim^5` silhouette and stacked into hard concentric rings. The pass is hidden
on the surface view; `selftest.gd` asserts its structure and orbit-only
visibility.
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
