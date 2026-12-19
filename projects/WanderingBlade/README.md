# Wandering Blade

A **native 3D single-player wuxia action game** in the ZEngine tree. Not a web
build: `bin/WanderingBlade.exe` is a Win32 + Direct3D 11 executable built from
`native/WanderingBlade.cpp`. It renders the courtyard, wardens, player and HUD
with its own minimal perspective pipeline, verified by GPU backbuffer readback.

## Run

```bat
run.bat                 :: builds if needed, then launches the 3D game window
native\build.bat        :: rebuild with VS2022 MSVC (no CMake / engine build)
python verify.py        :: static checks + GPU pixel proof (34 checks)
```

`run.bat` forwards arguments, e.g. `run.bat --frames 60 --capture bin\capture.bmp`
renders 60 frames and writes the GPU backbuffer to a BMP. `bin/preview.png` is a
snapshot of that readback.

## Why a standalone renderer (and the ZEngine D3D12 status)

**ZEngine's primary render path is DirectX 12**: `DX12RHI`,
`DX12MainCameraPass`, `MainCameraRp1Pass` / `MainCameraRp2Pass`, with RP1 and RP2
both driven by the render graph by default (`ZENGINE_RG_RP1` / `ZENGINE_RG_RP2`).
The first iterations did use it through `ZGame.exe -p WanderingBlade.zproject`:
48-object 3D level, `BladeDirector` TypeScript component, UMG HUD, camera config
and window-visibility fixes all landed in the engine, and the DX12 log says
`Registered system: class DX12RHI`, `DX12 minimal main camera + UI RenderSystem
path enabled`.

That path presented a **blank backbuffer** (user screenshot; Vulkan backend also
logs `Tonemap should write RED to backup_even, but combine_ui shows BLACK`). To
get a visible picture I bypassed the engine and wrote a self-contained D3D11
renderer. That is a **deliberate detour, not the ZEngine pipeline** — the open
world, imported hero, sky/water/shadows/MSAA below run in that separate exe.

Engine-side diagnostics (GPU backbuffer readback via
`ZENGINE_CAPTURE_BACKBUFFER=<frame>`, bypass switch
`ZENGINE_BYPASS_COLORGRADING`, plus one-shot probes in
`MainCameraRp2Pass::DrawRP2`, `DX12MainCameraPass::Draw`,
`DX12RHI::CmdBindDescriptorSetsPFN` / `CmdDrawPFN` / `CmdDrawIndexedPFN` and
`MainCameraRp1Pass::DrawMeshGbuffer`) established the exact root cause:
the backbuffer is a **constant (161,161,161)** — ACES+gamma applied to a zero
input; bypassing Color Grading yields **(0,0,0)**; RP1 GBuffer has 28 visible
nodes and `DrawIndexed` runs; Color Grading / Combine UI execute every frame and
Combine UI binds the swapchain RTV. Therefore **RP2/compose chain is healthy —
it faithfully composites an empty RP1 HDR output (`backup_odd`)**; the fix belongs
in the RP1 `backup_odd` write / SRV path, not in RP2.

`ZENGINE_CAPTURE_BACKODD=1 ZENGINE_CAPTURE_BACKBUFFER=10` reads back RP1's
`backup_odd` HDR texture itself (`dx12_backup_odd.bmp`, format
`R16G16B16A16_FLOAT`, 1280x720). Result: **not all black** —
`max=1.0000`, `nonBlack=65641/921600` (7.1%). The readback contains only three
colours: 855,959 black pixels, 63,994 pixels of the RP1 clear colour
(0.29, 0.345, 0.435 -> 73,87,110) forming triangular silhouettes, and 1,647
pure-red pixels (debug marker). So geometry **is** rasterized into
`backup_odd`, but the shaded result is black where geometry covers the frame;
the clear colour survives only outside those triangles. The fix now points at
the mesh shader's **bindful** descriptor chain (a probe already found
`set=0 binding=8 rootParam=13 hasHandle=FALSE`, i.e.
`mesh_global_layout_bindings[8]`, a fragment-stage dynamic storage buffer),
not at RP2 or the backbuffer compose chain.

A full missing-binding audit of `MainCameraRp1Pass` (unique-missing probe in
`CmdBindDescriptorSetsPFN` over a 120-frame run) reports exactly **6** unbound
root parameters, all `firstSet=0`: `binding=8/9/10/11/12` at `rootParam=13/14/15/16/17/18`
(binding 11 has both a CBV/SRV/UAV and a sampler entry). They map one-to-one to
`mesh_global_layout_bindings[8..12]` — the MegaLights buffers/history images —
which `SetupDescriptorSets` deliberately skips via
`mesh_descriptor_write_count = 8` when `r.MegaLights.Enable = 0`. set=0 binding
0..7, set=1 (per-mesh), set=2 (per-material), deferred-lighting and axis sets
all have valid handles. So **no unintended binding is missing**; black shading
must come from bound-resource data (dynamic CBV offsets, storage-buffer
contents, fallback IBL textures, material slots) or the GBuffer shader itself.

`CmdSetBindlessIndexPFN` was checked specifically: it is **never called** in
this runtime (0 probe hits; the only 4 call sites in the tree are
`BindlessTextureBlitPipeline` / `BindlessTonemapPipeline` and their Vulkan
counterparts). That is **not a defect**: every `CmdBindDescriptorSetsPFN` call
during GBuffer reports `usesBindless=FALSE rootConstParam=9999`, the RP1
layouts (`_mesh_global` / `_per_mesh` / `_mesh_per_material`) carry no
`RHI_DESCRIPTOR_BINDING_VARIABLE_DESCRIPTOR_COUNT_BIT`, and the function's
first line is `if (!pipeline_layout->usesBindless()) return`. So the missing
call cannot explain the black shading.

Earlier diagnostics also prove the DX12 chain is actually invoked:
`Rp2Ready=TRUE TonemapReady=TRUE FramebufferReady=TRUE`,
`useGraph=TRUE executor=TRUE graph=TRUE`,
`RP2 diagnostic: GRAPH path drew the frame`. So the root cause is downstream —
RP1's HDR output (`backup_odd`) is empty or CombineUI samples an invalid SRV —
not "the engine is not D3D12". `ZENGINE_RG_RP1=0 ZENGINE_RG_RP2=0` forces both
hand-written chains for A/B; `tools/launch.py` sets them.

**Migrating the game back onto ZEngine D3D12** means fixing that compose chain,
then re-expressing the current features as engine passes/resources: load the OBJ
through `AssetManager`/`RenderResource`, build terrain/water/sky as render-graph
passes, and map analytic shadows to the engine's shadow passes. Until then the
D3D11 exe is the working presentation layer and the ZEngine project stays as the
in-engine reference.

The ZEngine-side work is kept (level, scripts, UMG HUD, camera config,
`GameEngine::Run` window fix, `umg.game` command) as the in-engine project
layer; `setup.bat` / `tools/build_scene.py` still regenerate and sync it. It is
not the launch entry until the engine compose chain is fixed.

## Open world (320 x 320)

The arena is now a continuous height-field world with five named regions and
outpost-based encounters:

- `TerrainH()` / `BuildTerrain()` generate a 64x64 height field over 320 units,
  with a flat starting courtyard, northern snow ridge, western hills, a river
  valley, grass/rock/snow colour bands and distance fog. `FarMountains()` rings
  the horizon; `StoneRoad()` lays four flagstone roads between regions.
- Landmarks: **Mountain Gate** (start), **Ancient Pagoda** (west, five tiled
  storeys), **Bamboo Sea** (east, 16-stalk grove + house), **Snow Ridge**
  (north, village + pines) and **River Ford** (south, bridge, dock, boat).
- The six warden outposts are spread across those regions; AI only engages
  within its local radius, so exploration is required. HUD shows the current
  region, coordinates, distance to the nearest foe, and a 148 px **minimap**
  with terrain tiles, outposts, active foes and the player.
- Third-person camera widened (`player + (0,-15,11.5)`, 68° FOV, zfar 800) so
  roads, distant buildings and mountains read together. The hero asset is
  re-shaded every 3rd frame to keep the 120k-face import cheap.

## Scene, character and UI (native build)

- **Procedural low-poly wuxia models** (no external assets): cylinders, tapered
  solids, cones, spheres and Chinese tiled `Roof()` with upturned eaves, all
  assembled through a Lambert-lit triangle path. Third-person Z-up camera at a
  low follow angle (62° FOV) so the characters read at ~100 px.
- Hero follows **Yishui Han** (the human swordsman from *New Journey to the
  West 3*) as a style reference — procedural approximation only, no commercial
  assets: wind-blown cyan scarf with three trailing ribbons, silver-leaf light
  armour (breastplate + leaf pauldrons), cyan short tunic, black topknot with a
  silver crown, Qianli boots and the pale-blue Ice Soul sword. Six wardens stay
  black-clad assassins with stance-coloured sashes/robes (red HARD, teal SOFT,
  purple ODD), head wraps and their own blades; defeated ones disappear.
- Scene: flagstone courtyard, perimeter walls with dark tiled coping, a vermilion
  paifang mountain gate, a north pavilion with a wide hip roof and gold ridge,
  four glowing stone lanterns, and a 14-stalk bamboo grove with leaf crowns.
  A ring of small gold cones marks the 4.5-unit strike range.
- HUD panel with a 5x7 bitmap font: title, chapter, `HP / QI / STANCE / BREACH /
  WARDENS`, HP+QI bars and the control legend; live state also in the title bar.
- `--capture` copies the swapchain backbuffer to a staging texture and writes a
  32-bit BMP, so `verify.py` asserts on real pixels instead of log lines.

## Play

| Input | Action |
| --- | --- |
| `W A S D` | Move the character through the 3D courtyard |
| `LeftShift` | Lightfoot sprint (drains qi) |
| `1 / 2 / 3` | Select technique: Hard / Soft / Odd |
| `Space` | Strike wardens within 4.5 units (costs 6 qi, 0.4 s cooldown) |
| `Q` | Gather qi (+18) |

Hard beats Soft, Soft beats Odd, Odd beats Hard: a favourable counter deals
x1.5, an unfavourable one x0.65. Four landed hits build a **breach** that makes
the next strike double damage. Wardens rotate stance every 4 seconds, chase the
player and strike at close range; their stance also scales the damage they deal.

Three chapters: clear the first three stone wardens (**The Mountain Gate**),
then the remaining three (**The Bamboo Formation**), and the courtyard is won
(**The Blade Rests**). Losing all HP ends the run.

## Layout

| Path | Role |
| --- | --- |
| `WanderingBlade.zproject` | Project descriptor; `startup_level: asset/level/wandering_blade.scene` |
| `Scripts/BladeDirector.ts` | Game rules (typed source scanned by ScriptRegistry) |
| `Intermediate/Scripts/BladeDirector.js` | CommonJS compiled form loaded by ScriptEnv (module `BladeDirector`) |
| `tools/build_scene.py` | Deterministic generator for the 3D level; syncs three copies |
| `tools/BladeDirector.js.dist` | Tracked compiled template; `setup.bat` restores it into the gitignored `Intermediate/` |
| `tools/launch.py` | Optional ZGame launcher (reveals window, enables the UMG HUD) |
| `Config/rendering.global.json` | ZEngine camera pose / aspect / lighting; synced by `setup.bat` |
| `asset/level/wandering_blade.scene` | Project copy of the level (for future packaging) |
| `native/WanderingBlade.cpp` | **Shipped game**: Win32 + D3D11 renderer, rules, HUD, GPU readback |
| `native/build.bat` | MSVC build for `bin/WanderingBlade.exe` |
| `bin/preview.png` | GPU-backbuffer snapshot of the actual game frame |
| `verify.py` | Static wiring + GPU pixel gate |
| `setup.bat` / `run.bat` | ZEngine level sync / game launch |

The authored level also lives in `engine/asset/level/wandering_blade.scene`, and
`bin/Debug/asset/level/wandering_blade.scene` is the runtime copy. **ZGame
resolves content URLs against the executable's root folder (`bin/Debug`), not
the project directory** — that is why `setup.bat` exists. Prefabs, meshes and
textures are the engine's own `asset/objects` tree; nothing is duplicated.

The `TypeScriptComponent` on `GameDirector` carries
`m_script_guid = DeterministicGuidFromPath("scripts/bladedirector.ts")`
(FNV-1a twice) and `m_class_name = BladeDirector`; `verify.py` recomputes the
GUID so a path rename cannot silently break the binding.

The generated level has **48 game objects**: a 4x4 stone courtyard, outer walls
with gates and windows, bamboo fences, stone stairs, a particle torch, a nav
volume, the player prefab, and six `Blade_Dummy_*` wardens.

## Sky, water, shadows and anti-aliasing

- **Sky dome**: a camera-centred 520-unit sphere (10x30 segments) with a
  horizon→zenith gradient, drifting procedural cloud banks and a sun disc with
  halos along a view-aligned direction. Rendered first each frame with the
  world view-projection, so it is a real 3D skybox, not a screen-space quad.
- **Water**: `BuildRiver()` lays a meandering 320-unit river as a 4-lane wavy
  grid with animated ripples, specular glints and foam along both banks;
  `BuildLake()` adds three elliptical lakes with polar grids, wave vertices and
  shallow shoreline rings. Terrain height is depressed for the river bed and
  lake basins; the water batch is drawn after terrain, with the bridge appended
  inside that batch so it composites above the surface.
- **Real-time shadows**: `ShadowFactor()` casts a light ray from every shaded
  vertex against a per-frame list of occluder spheres (buildings, pagoda,
  mountains, characters) and attenuates the diffuse term inside `LightAt()`.
  This is analytic CPU shadowing applied to terrain, models, water-side geometry
  and the imported hero alike, plus elongated contact discs under characters.
- **4x MSAA**: the swapchain uses `SampleDesc.Count=4` with a
  `TEXTURE2DMS` RTV; `--capture` resolves the multi-sampled backbuffer before
  readback. This is the in-repo anti-aliasing / super-sampling substitute.

**On DLSS 5** (facts verified 2026-12-17): DLSS 5 is NVIDIA's **3D-Guided
Neural Rendering** — a final neural-rendering stage, *not* super resolution or
frame generation. It consumes the engine's colour frame plus **per-pixel motion
vectors** (strict one-frame-in / one-frame-out for temporal stability), runs a
compact model locally on RTX 50 series GPUs, and adds lifelike lighting/material
detail while preserving character identity and art direction. Integration is via
the DLSS 5 SDK with model selection, Structure/Tone Intensity and semantic or
engine-level masks. It debuted in NBA 2K27.

Feasibility audit for this tree:

| Requirement | Status |
| --- | --- |
| RTX 50 series GPU | ✅ NVIDIA GeForce RTX 5080 |
| D3D12 / Vulkan device | ✅ ZEngine DX12 backend |
| TAA jitter | ✅ `RenderCamera::ApplyTaaJitter` / `AdvanceTaaJitter` |
| GBuffer / depth | ✅ `MainCameraFramebufferResources` |
| DLSS 5 SDK (`sl.dlss_nr`) + model weights | ❌ not publicly downloadable (see below); no `nvngx`/DLSS files in this tree |
| Per-pixel motion vectors | ❌ `TAAPass.h`: "The engine has no motion-vector / velocity attachment" |
| Valid input colour frame | ❌ engine DX12 compose chain currently outputs a blank backbuffer |
| Playable layer on the engine | ❌ shipped exe is standalone D3D11 |

**Is the SDK publicly downloadable?** Partially — but not DLSS 5 itself:

- **Open to all developers**: NVIDIA Streamline SDK 2.14.16 (2026-10-16,
  `streamline-sdk-v2.14.16.zip`, 263 MB on the GitHub releases page), the
  DLSS 4.5 UE 5.5–5.9 plugins (SL 2.14.16 / NGX 310.9.16), and the Unity
  plugin. Standard NGX or Streamline gives DLSS Super Resolution, Frame /
  Multi-Frame Generation, Ray Reconstruction, DLAA, Reflex and NIS on D3D11/D3D12.
- **DLSS 5 neural rendering is not in those packages**: the public
  `Streamline 2.14.16` declares `kFeatureDLSS_NR` and mentions it in the
  changelog, but ships no `sl.dlss_nr` plugin, header, runtime or integration
  guide. A 2026-12-10 NVIDIA developer-forum post explicitly requests
  "DLSS 5 (`sl.dlss_nr`) SDK access" and an NVIDIA Streamline `applicationId`.
  NVIDIA's own page offers only "Notify Me" (developer-update signup) for DLSS 5,
  and the SDK/models reach studios through the developer program / partnership.
- Community ReShade/RenoDX mods circulate `Streamline_DLSS5_StandardPackage.7z`
  and DLL injection, but those require a game that already ships DLSS and are
  not a legitimate basis for integrating an in-house engine.

So the practical split is: **DLSS 4.5-class features can be integrated today
from public SDKs** (after adding motion vectors and fixing the DX12 compose
chain), while **DLSS 5 needs an NVIDIA SDK access grant**. 4x MSAA is
anti-aliasing, **not** a DLSS 5 equivalent; no substitute is claimed.

## 2026-12-18 (in progress): feeding DLSS output into tonemap/gamma

`ZENGINE_DLSS_TONEMAP=1` is the A/B switch for the UE-style placement (DLSS
before the tonemapper). Tried, with pixel readback after each:

- DLSS output -> `backup_odd` (same texture as `colorIn`): NGX reads and writes
  the same image, output is zeroed (`0.6314` = ACES(0)+gamma everywhere).
- Dedicated `R16G16B16A16_SFLOAT` UAV output + redirect color grading's
  `in_color` descriptor: redirection verified in the log and the output image
  verified non-black (`max=1.0010`, 54% nonBlack), but color grading still read
  zeros -- the engine rewrites its descriptor from a fresh per-frame SRV
  partition every `DrawRP2`, and SL's in-frame tagging perturbs that path.
- Dedicated output + copy back into `backup_odd` on the copy list: gets
  overwritten by the next frame's RP1 deferred-lighting pass.
- Dedicated output + `CmdCopyImageToImage` into `backup_odd` after RP1, before
  RP2: still ACES(0); SL's UAV/PSR state transitions desync `DX12Image`'s
  state tracker used by the copy.

**Decision**: stop patching the engine's per-frame descriptor/state machinery.
Add a small self-contained fullscreen tonemap+gamma graphics pass on the
dedicated DLSS copy list (its own root signature / PSO / descriptor heap),
reading the UAV output and writing the swapchain RTV. That keeps the verified
DLSS SR chain untouched. `ZENGINE_DLSS_TONEMAP` remains an A/B switch until
this works; real per-object motion vectors are still outstanding.

## 2026-12-18 (final): DLSS SR really produces pixels on D3D12

**Resolved.** Moving `slEvaluateFeature` onto the host's own render command
list (the same list `slSetTagForFrame` uses), i.e. the SDK-recommended in-frame
placement, removes the NGX kernel hang entirely. `ZENGINE_DLSS_INLINE=1` proved
it; it is now the default for `ZENGINE_DLSS=1` and can be disabled with
`ZENGINE_DLSS_NO_EVALUATE=1`. Implementation: `DX12MainCameraPass::Draw()`
evaluates after RP2/CombineUI, finishes the swapchain transition before SL
takes the list, `DX12RHI::SubmitRendering()` skips all further recording on that
list and submits only the backbuffer-copy list.

Verified on a fresh run (`ZENGINE_DLSS=1`, 2026-12-18 16:19):
`slEvaluateFeature(kFeatureDLSS) result=0` every frame, `tags=0` every frame,
`DX12 DLSS output copied to backbuffer (1280x720)`, **zero** `map memory
failed` / device-removal entries, frame loop continues, `sl.log` has no NGX
errors. `ZENGINE_CAPTURE_BACKBUFFER=10` reads the DLSS output back through the
copy list: `DX12 readback [backbuffer] ... max=1.0000 nonBlack=497997/921600`
(~54%) and `dx12_backbuffer.bmp` shows the upscaled scene silhouettes and red
debug marker instead of the old constant 161/161/161 grey.

**Quality settings now default**: `DLSSMode::eMaxQuality` (853x480 internal ->
1280x720 output, replacing Balanced's 742x418; RP1/motion vectors/jitter all
follow `slDLSSGetOptimalSettings`), and `sl::Constants` are fed the real
`RenderCamera` projection (no jitter), position/up/right/forward, derived
near/far, FOV, aspect and Halton jitter via `ZEngine::DLSS::CameraFrameInfo`.
`ZENGINE_DLSS_STATIC_CAMERA=1` keeps the earlier static-camera A/B. Final run
(16:27): `configure ... recommendedRender=853x480`, `motion-vector pass 853x480`,
`tag frame ... render=853x480 output=1280x720`, evaluate every frame, zero
device errors, zero SL warnings, `DX12 readback ... nonBlack=531738/921600`.

**Remaining quality gap**: the DLSS output is written straight to the LDR
backbuffer, so color grading / ACES + gamma is bypassed and the image is dark
(the upscaled linear HDR content is shown as UNORM). The next step is to feed
the DLSS output into the existing tonemap/gamma stage before Present. Motion
vectors are still a diagnostic clear value and `clipToPrevClip` is identity;
wiring real per-object velocity / previous-frame matrices is the other quality
item.

## 2026-12-18 (later): UAV output chain, and the remaining NGX kernel blocker

Goal restated by the user: **stay on D3D12, integrate DLSS, aim at the highest
render quality**, implementation strategy free (an open-source D3D12 pipeline
may be imported if needed). This round finished the missing DLSS output chain:

- `MainCameraFramebufferResources::SetupDlssOutputTarget()` allocates a
  1280x720 `R8G8B8A8_UNORM` image with `RHI_IMAGE_USAGE_STORAGE_BIT` (i.e.
  `D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS`), rebuilt on framebuffer
  recreate. `DX12MainCameraPass::Draw()` tags it as
  `kBufferTypeScalingOutputColor`, transitions it to UAV on the engine list,
  and `StreamlineIntegration` declares `resColorOut.state = UNORDERED_ACCESS`.
- `DX12RHI::SubmitRendering()` executes three lists in order: engine frame ->
  SL evaluate -> `CopyDlssOutputToBackBuffer()`, which copies the upscaled
  image into the swapchain with all barriers on the copy list. The copy has
  its own allocator/list because SL takes over the evaluate list.
- `sl::Constants` now use a legal perspective projection + its inverse
  (identity matrices could make NGX reprojection divide by zero); only
  `kFeatureDLSS` is requested (DLSS-G hooks Present and needs tags we do not
  provide). `ZENGINE_DX12_DEBUG_LAYER_OFF=1` allows a no-debug-layer A/B.

Verified: `slEvaluateFeature(kFeatureDLSS) result=0`, `DX12 DLSS output copied
to backbuffer (1280x720)`, `colorOut flags=0x4 uav=TRUE`, no
`FAIL_RWFlagMissing` anymore. **Historical blocker (since resolved in the section above)**: the first NGX
kernel stalled for 10–12 s and then the device was suspended (`sl.log`:
`The GPU device instance has been suspended`; engine log:
`DX12 map memory failed HRESULT=0x887A0005`). Ruled out by A/B: UAV state
mismatch, identity camera matrices, DLSS-G plugin, DX12 debug layer/DRED.
The actual cause was the dedicated empty command list given to
`slEvaluateFeature`; moving it onto the host render list fixed it. The
`ZENGINE_DLSS_EVALUATE=1` dedicated-list path remains as a diagnostic A/B
switch.

## Follow-up 2026-12-18: why `slEvaluateFeature` suspends the D3D12 device

The "SL interposer / `presentCommon()` missing" hypothesis in the sections
below is **ruled out**. SL now writes `projects/WanderingBlade/sl.log`
(`pref.pathToLogsAndData = L"."`), and the new
`ZEngine::DLSS::UpgradeInterface()` probe (`slGetNativeInterface` +
`slUpgradeInterface`) reports `alreadyProxy=TRUE upgraded=FALSE`: the swapchain
`DX12RHI` holds is already a Streamline proxy, so `Present` already reaches
`slHookPresent -> presentCommon()` every frame. `slUpgradeInterface` is a no-op
here; `ZENGINE_DLSS_PRESENT_HOOK=1` keeps the explicit upgrade path as an
env-gated diagnostic.

**Actual root cause** (`external/streamline/SDK/external/ngx-sdk/include/nvsdk_ngx_defs.h:143`):
`0xBAD00009` is `NVSDK_NGX_Result_FAIL_RWFlagMissing`. `sl.log` shows
`dlssBeginEvent` creating the `(742,418)->(1280,720)` DLSSContext, then
`[sl.dlss] NGX evaluate feature failed 0xbad00009`; every later frame fails
`cloneResource` / `DX12 map memory` with `The GPU device instance has been
suspended`. DLSS SR writes its output through a UAV, but
`kBufferTypeScalingOutputColor` is tagged with the swapchain backbuffer, whose
`GetDesc().Flags == 0x1` (`ALLOW_RENDER_TARGET` only; `uav=FALSE`,
`format=28` R8G8B8A8_UNORM). A DXGI swapchain backbuffer cannot be created with
`ALLOW_UNORDERED_ACCESS`, so evaluate fails on the first frame and the "one
frame then device removed" symptom follows.

Landed in this follow-up:
- `pref.pathToLogsAndData` -> `sl.log`; `sl::Constants::cameraPinholeOffset`
  set to `{0,0}` (removes the SDK `validateCommonConstants` warning).
- `UpgradeInterface()` + `ZENGINE_DLSS_PRESENT_HOOK` (proxy probe / upgrade).
- `colorOut flags=...` diagnostic; `EvaluateDLSS()` now refuses to call NGX
  when the tagged output has no UAV capability and warns, so the diagnostic
  switch no longer destroys the device.

Verified with fresh ZGame runs (2026-12-18): `ZENGINE_DLSS=1` stays stable
(`slInit=0`, `configure 0/0/0`, `tag ... tags=0` every frame, frame loop
continues, zero `map memory failed`); `ZENGINE_DLSS_EVALUATE=1` now emits
`skipping slEvaluateFeature -- scaling output lacks
D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS`, with zero NGX errors and zero
device-removal errors. The first incremental build hit the known LNK1236 issue
on this machine; rerunning the build fixes it (see `.fixbuild.sh`).

**Done in the next round**: the UAV-capable 1280x720 output texture, its
`kBufferTypeScalingOutputColor` tag and the copy back to the swapchain are
implemented (see the section above); this fixed `FAIL_RWFlagMissing`. The camera
matrices / motion vectors in `sl::Constants` are still diagnostic values, and
the first NGX kernel still suspends the device.

## Consolidation: one switch for the whole D3D12 + DLSS path

`ZENGINE_DLSS=1` now enables all four stages at once (742x418 render + jitter,
motion-vector pass, constants/tags, evaluate), replacing the four separate env
switches; the old switches remain as per-stage diagnostics. Two frame-loop fixes
were applied while consolidating:
- `slEvaluateFeature` closes/takes over the command list; the engine's second
  `Close()` returned `E_INVALIDARG` (`DX12 command list close failed
  HRESULT=0x80070057`). `setCommandListClosedByDLSS()` now makes
  `SubmitRendering` skip that Close.
- Present failure branches no longer `return` before fence/frame-state rotation.

`DX12 command list close failed` is gone. **Still open**: with evaluate active
only one render frame is produced (frame loop continues but rendering is
skipped afterwards), so the N-th-frame GPU readback cannot run and there is no
DLSS-produced image yet. Remaining work is the SL interposer / Present
interaction (`presentCommon()` or `slUpgradeInterface`), plus real camera
matrices and velocity instead of placeholders.

## DLSS evaluate moved to the RP2 upscale point

Per the integration request, stage 4 was relocated:
- `DX12MainCameraPass::Draw()`: `EvaluateDLSS()` now runs **after**
  `m_Rp2Pass.DrawRP2(...)` (i.e. after Combine UI), before `post_ui_callbacks`.
- `kBufferTypeScalingOutputColor` now points at the **swapchain backbuffer**
  via a new `DX12RHI::getCurrentBackBufferResource()` getter; its
  `sl::Resource.state` is `D3D12_RESOURCE_STATE_RENDER_TARGET`.
  `tag guards: ... out=0x22C81B5E540 cmd=0x22C8184EBF0` confirms a native D3D12
  resource (same address family as the command list) instead of a DX12Image.
- A diagnostic variant `ZENGINE_DLSS_EVALUATE_AT_SUBMIT=1` calls evaluate inside
  `DX12RHI::SubmitRendering()` just before `EndCommandBufferPFN`, to test whether
  command-list state restoration was the issue.

Verified: `slInit EARLY=0`, `slSetD3DDevice=0`, `configure 0/0/0`,
`tag frame 0/0/0 render=742x418 output=1280x720`,
`slEvaluateFeature(kFeatureDLSS) result=0`, no crash.

**Observed blocker**: with evaluate active the engine submits only **one**
frame (`GRAPH path`/`tag frame`/`evaluate` each appear once), so the N-th-frame
GPU readback cannot trigger and there is no pixel-level confirmation yet that
DLSS wrote the backbuffer. The submit-time variant behaves identically, so the
cause is not the call position but SL's interaction with the engine's
frame loop / Present (the SDK guide requires `presentCommon()` bookkeeping per
frame via the interposer or `slUpgradeInterface`). Next: inspect
`presentCommon()` wiring and the swapchain interface upgrade path.

## DLSS stage 4: slEvaluateFeature (done)

`ZENGINE_DLSS_EVALUATE=1` calls `ZEngine::DLSS::EvaluateDLSS()` from
`DX12MainCameraPass::Draw()` before RP2, using the cached stage-3 frame token
and viewport handle 0:
```
const sl::BaseStructure* inputs[] = {&viewport};
slEvaluateFeature(sl::kFeatureDLSS, *g_frameToken, inputs, 1, cmdList);
```

**Root cause found during verification**: the first attempt crashed with a
segmentation fault (exit 139) even though `slEvaluateFeature` returned 0. The
SDK programming guide requires `slInit` to run **before any DXGI/D3D API call**
(interposer hooks are installed there); our original `slInit` sat at the *end*
of `DX12RHI::Initialize()`, after the device and command lists existed, so no
hooks were active. Fix: split into `InitializeStreamlineEarly()` (called as the
first statement of `DX12RHI::Initialize()`) and the existing
`InitializeStreamline(device, w, h)` which now only does `slSetD3DDevice`,
feature queries and `ConfigureDLSS`.

Verified full chain, no crash:
```
slInit EARLY result=0 SDK=2.14.16
slSetD3DDevice result=0
configure optimal=0 setOptions=0 getState=0 output=1280x720 recommendedRender=742x418
tag frame token=0 constants=0 tags=0 render=742x418 output=1280x720
slEvaluateFeature(kFeatureDLSS) result=0
```

**Remaining integration gap**: evaluate currently runs before RP2, so its
`kBufferTypeScalingOutputColor` target (`backup_even`) is overwritten by Color
Grading, and the final image does not yet show the DLSS upscale. Also the
camera matrices and motion vectors are still diagnostic placeholders. The next
work is to move evaluate to the RP2 upscale point with the swapchain backbuffer
as output, and wire real `RenderCamera` matrices / velocity.

## DLSS stage 3: common constants + resource tags (done)

`ZENGINE_DLSS_TAG=1` (used with `ZENGINE_DLSS_MVEC=1`) calls
`ZEngine::DLSS::TagDLSSFrame()` from `DX12MainCameraPass::Draw()` before RP2:

- `slGetNewFrameToken`, then `slSetConstants` with `sl::Constants`
  (identity camera matrices as a diagnostic placeholder, `jitterOffset={0,0}`,
  `mvecScale={1/renderWidth,1/renderHeight}`, near/far/FOV/aspect, depth flags);
  the frame token is cached for stage 4.
- `slSetTagForFrame` with four `sl::ResourceTag`s: `kBufferTypeScalingInputColor`
  (backup_odd), `kBufferTypeScalingOutputColor` (backup_even),
  `kBufferTypeDepth`, `kBufferTypeMotionVectors`; render extent for the first
  three tags and output extent for the scaling output.

Two SDK-side issues were found and fixed during verification:
1. `GetDepthImageInfo().depth_image` is null on DX12 — the depth resource comes
   from `depth_image_view->getImage()`;
2. `slSetTagForFrame` returns `eErrorMissingResourceState` (18) unless each
   `sl::Resource` carries a valid `D3D12_RESOURCE_STATES` value.

Verified SDK result codes:
| config | token | constants | tags | extents |
| --- | --- | --- | --- | --- |
| default | 0 | 0 | 0 | render=1280x720 output=1280x720 |
| + stage 1 | 0 | 0 | 0 | render=742x418 output=1280x720 |

`0` is `sl::Result::eOk`. The final backbuffer is unchanged, i.e. tagging does
not disturb the existing chain. **Caveat**: camera matrices are identity
placeholders and motion vectors are still the diagnostic clear value; real
values require wiring `RenderCamera` matrices (stage 4).

## DLSS stage 2: motion-vector target (done)

`ZENGINE_DLSS_MVEC=1` records a dedicated motion-vector pass before RP2:

- `MainCameraFramebufferResources`: `SetupMotionVectorPass()` creates a
  1280x720 `R16G16B16A16_SFLOAT` image/view plus a 1-attachment render pass and
  framebuffer, **outside** `m_Framebuffer.attachments` so no existing RP1/RP2
  layout changes. Getters expose the image for `slSetTagForFrame`.
- `DX12MainCameraPass::Draw()`: `CmdBeginRenderPassPFN` with a clear value of
  `(0.01, 0.02, 0, 0)` (non-zero diagnostic velocity), then end pass. Uses the
  DLSS render extent when `ZENGINE_DLSS_RENDER_RES` is also set.
- `ZENGINE_CAPTURE_ATTACHMENT=motion_vectors` reads the target back.

Verification (GPU readback, RGBA16F):
| config | result |
| --- | --- |
| pass enabled | `centre=(0.010,0.020,0)` `max=0.020` `nonBlack=921600/921600` |
| pass disabled | `max=0.0` `nonBlack=0/921600` |
| + low-res mode | motion-vector pass recorded at 742x418 |

The clear value is a **diagnostic placeholder**: real per-object velocity
requires the previous frame's view-projection, which arrives with the
`sl::Constants` matrices in stage 3.

## DLSS stage 1: low-resolution rendering + jitter (done)

`ZENGINE_DLSS_RENDER_RES=1` switches RP1 to the SDK's recommended render extent
(742x418 for Balanced at 1280x720 output), while RP2 stays at output resolution:

- `StreamlineIntegration.cpp`: `ConfigureDLSS()` stores
  `DLSSOptimalSettings::optimalRenderWidth/Height`; `GetDLSSRenderExtent()` exposes
  them behind the env switch.
- `MainCameraRp1Pass.cpp`: `DlssRenderExtent()` supplies `renderArea.extent` for
  the GBuffer / deferred / forward passes; `ScaleToDlssRenderResolution()` scales
  viewport and scissor by `renderWidth/outputWidth`, `renderHeight/outputHeight`.
- `RenderResourcePerFrame.cpp`: `camera->AdvanceTaaJitter()` now advances with the
  **render** resolution (DLSS requires jitter relative to the low-res render),
  instead of the swapchain extent.

Verification:
| | default | `ZENGINE_DLSS_RENDER_RES=1` |
| --- | --- | --- |
| `gbuffer_c` nonBlack | 427520/921600 (46.4%) | 143948/921600 (15.6%) |
| `gbuffer_c` 742x418 region | — | contains (128,128,128) albedo; outside region entirely black |
| final backbuffer | 3 colours, 161/161/161 dominant | 3 colours, 159/158/157 dominant (~69%), stable |

Default behaviour is unchanged (env-gated), and the final frame still composites
without errors — this is the expected intermediate state before
`slEvaluateFeature` performs the upscale (stage 4).

## D3D12 chain fixed + DLSS configuration layer

Two shader-level A/B tests (temporary edits to
`engine/shader/hlsl/rp2/color_grading.frag.hlsl`, restored afterwards) proved
the ColorGrading pass, PSO, root signature, backup_even and CombineUI were all
healthy: a solid-red main() produced a full-screen red backbuffer, and
`float4(input.uv,0,1)` produced the expected UV gradient. `in_color.Load(int3(0,0,0))`
returned `0.0078` (backup_odd's corner pixel), while
`in_color.Sample(in_color_sampler, input.uv)` returned 0 — the s0 sampler
descriptor in this layout is the fault. **Fix**: use `Load(int3(input.position.xy,0))`,
matching the RP1 shaders. The final backbuffer now has 3 distinct colours
(161/161/161 background, 159/158/157 lit region ~7%, 146/161/161 marker) instead
of one constant; the whole DX12 chain GBuffer -> deferred lighting -> Color
Grading -> Combine UI is verified end to end.

DLSS stage 2 landed in `StreamlineIntegration.cpp`: `ConfigureDLSS()` calls
`slDLSSGetOptimalSettings`, `slDLSSSetOptions`, `slDLSSGetState`, and
`slInit` now requests `eUseFrameBasedResourceTagging`. Verified:
```
Streamline(DLSS 4.5): configure optimal=0 setOptions=0 getState=0
  output=1280x720 recommendedRender=742x418
```
742x418 is the Balanced-mode render resolution for a 1280x720 output.

**Next for full DLSS SR**: render at that lower resolution with TAA jitter, add
a motion-vector (`kBufferTypeMotionVectors`) attachment written by the GBuffer
shader, populate `sl::Constants` (camera matrices, jitter, mvecScale), tag depth
/ scaling input / scaling output / mvec with `slSetTagForFrame`, then call
`slSetConstants` + `slEvaluateFeature(sl::kFeatureDLSS, ...)` on the engine's
D3D12 command list. The remaining visual dimness is scene lighting
(`ambient_light=0.03`), not a pipeline fault.

## Barrier A/B result

`ZENGINE_FORCE_PSR_BARRIER=1` forces a real
`RENDER_TARGET -> PIXEL_SHADER_RESOURCE|NON_PIXEL_SHADER_RESOURCE` transition on
`backup_odd` immediately before `DrawColorGrading`:
```
DX12 PSR A/B: backup_odd trackedStateBefore=192 forced RT->PSR barrier
DX12 readback [backbuffer] ... centre=(0.6314,...) max=0.6314
```
`192` is exactly `PIXEL_SHADER_RESOURCE | NON_PIXEL_SHADER_RESOURCE`, i.e. the
tracked state was already correct, and forcing the barrier changes nothing.
Together with the SRV audit this **excludes both previous candidates**: the
ColorGrading descriptor is valid and the resource state/barrier is correct.

The remaining surface is confined to the ColorGrading draw itself: the
pipeline's root signature vs the compiled DXIL register space, the PSO bound by
`CmdBindPipelinePFN`, or the fullscreen triangle's UV in
`color_grading.frag.hlsl`. Two confirmed engine bugs were fixed along the way:
`CopyBuffer` -> `CopyBufferImmediate` for the material UBO, and the
`float[4]` -> `uint8_t[4]` 1x1 fallback texture source.

## ColorGrading `in_color` SRV audit

`ZENGINE_CAPTURE_CG_SRV=1` probes both sides: the `RHI_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER`
write in `DX12RHI::UpdateDescriptorSets` and the
`SetGraphicsRootDescriptorTable` bind in `CmdBindDescriptorSetsPFN`.

```
DX12 CG-SRV write: dstSet=0x4DE8A073FB0 binding=0 imageView=0x4DE8A072340
  resource=0x23B01022460 format=10 (R16G16B16A16_FLOAT) dim=4 (TEXTURE2D) mips=1
  srvCpu=0x23bc7cd04e0 srvGpu=0x95678a010404e0
...
DX12 CG-SRV bind: set=0 rootParam=0 heapKind=0
  descriptorSet=0x4DE8A073FB0 gpuHandle=0x95678a010404e0
DX12 CG-SRV bind: set=0 rootParam=1 heapKind=1
  descriptorSet=0x4DE8A073FB0 gpuHandle=0xa5678a00017f20   (sampler)
```
The descriptor set pointer and GPU handle match exactly, the imageView and
`ID3D12Resource*` are non-null, the SRV is a valid 2D HDR view, and the sampler
root parameter is bound too. **`in_color` does not point at an empty descriptor**;
the fresh per-frame SRV and the root descriptor table are consistent. This
excludes candidate 1 from the previous analysis. Static check of candidate 2:
the deferred-lighting render pass declares `BackupOdd.finalLayout =
SHADER_READ_ONLY_OPTIMAL` and the RP2 graph imports `backup_odd` as
`RGResourceState::ShaderResource`, so the remaining work is to verify that
`ToDX12ResourceState` / `CmdEndRenderPassPFN` actually records that transition
for the DX12 backend (or force a `TransitionImage` before `DrawColorGrading` as
an A/B).

## Full deferred-lighting chain readback (remaining faults)

Extended the readback tool with alpha statistics, then read every stage with
`ZENGINE_CAPTURE_ATTACHMENT` and a `ZENGINE_CAPTURE_BACKBUFFER=10` frame:

| Stage | centre | corner | max | nonBlack |
| --- | --- | --- | --- | --- |
| `gbuffer_a` (normal) | (0.498,0.498,0) | (0.212,0.788,0.212) | 0.788 | 89.3% |
| `gbuffer_b` (MR + shading id) | (0,0.498,0), A=0.0039 | (0.502,0.498,0.502), A=0.0039 | 0.502 | 92.7% |
| `gbuffer_c` (albedo) | (0,0,0), A=1 | (0.502,0.502,0.502), A=1 | 0.502 | 46.4% |
| `backup_odd` (deferred output) | (0,0,0) | (0.0073,0.0069,0.0067) | 1.000 | 53.8% |
| `backup_even` (ColorGrading output) | (0.6318,…) | (0.6318,…) | 0.6318 | 100% constant |
| backbuffer (CombineUI) | (0.6314,…) | (0.6314,…) | 0.6314 | 100% constant |

`gbuffer_b.a = 0.0039 = 1/255` decodes to `DEFAULT_LIT`, so the UNLIT discard
branch is not swallowing the frame. **Deferred lighting now produces content**
(53.8% non-black, max 1.0), and `ZENGINE_BYPASS_COLORGRADING=1` makes the
backbuffer match `backup_odd` exactly (`nonBlack=496083/921600`, `max=1.0`,
four colours) — so **CombineUI and the whole RP2 compose chain are healthy**.

**Exactly one remaining fault**: Color Grading turns a non-empty `backup_odd`
into the constant 0.6318 (ACES+gamma of a zero sample). Its `in_color` SRV is
bound to `backup_odd` in `UpdateDescriptorBindings()`; the remaining candidates
are the fresh per-frame SRV vs root-descriptor-table matching for the
ColorGrading pipeline, or a missing `RENDER_TARGET -> PIXEL_SHADER_RESOURCE`
barrier on `backup_odd` at the RP1/RP2 boundary.

## Second suspect found and fixed

`ZENGINE_CAPTURE_PERFRAME=1` reads back the **dynamic PerFrame CBV** at its
actual ring offset (`offset=0 size=1792`, 32 floats printed):
```
floats=32 nonZero=14 first4=(-1.018,0,0,3.053)
values=[... 3,3,0.6 (camera_position), 0.03,0.03,0.03 (ambient_light), ...]
```
Camera matrix and `ambient_light=(0.03,0.03,0.03)` are valid, so **PerFrame is
not the second fault**. The real one is the 1x1 fallback texture source in
`RenderResource.cpp`: `float empty_image[] = {0.5f,0.5f,0.5f,0.5f}` is uploaded
as raw `R8G8B8A8` bytes, so the float bit pattern `00 00 00 3F` becomes a pixel
with RGB=0 -> `albedo = 0 * baseColorFactor` -> `gbuffer_c` all zero. Changed to
`uint8_t empty_image[4] = {128,128,128,255}`.

Verified after rebuild: `gbuffer_c` readback goes from `max=0.0 nonBlack=0` to
**`max=0.502 nonBlack=427520/921600 (46.4%)`**, two colours `(0,0,0)` and
`(128,128,128)` (see `bin/gbuffer_c_preview.png`).

**Remaining third issue**: final backbuffer is still the constant
`(0.6314,0.6314,0.6314)` (=161/255, ACES+gamma of 0), so `backup_odd` is still
black. With albedo and PerFrame now valid, the remaining suspects are the
deferred-lighting output itself (`scene_directional_light` field offset, UNLIT
discard), or the deferred pass failing to write `backup_odd` (RTV/clear state).

## First fix landed: DX12 material UBO upload

Next-step execution traced the all-zero CBV to **`DX12RHI::CopyBuffer`**: when a
current-frame command list exists it merely *records* the copy and returns;
material uploads happen outside the frame loop, so that list is reset before
submission and the GPU buffer stays zero. CPU-side probe proved the data was
correct (`Generic MatUBO staging probe: shaderlabLayout=FALSE
entityBase=(1,1,1,1) staging=(1,1,1,1,...)`), while the GPU CBV was all zero.

Fix in `RenderResource.cpp` (material UBO upload, ~line 719): on
`GraphicsAPI::DirectX12` call `CopyBufferImmediate(...)` (dedicated upload +
fence) instead of `CopyBuffer(...)`; other backends unchanged.

Verified after rebuild:
```
DX12 PerMaterial CBV readback: size=128 floats=32 nonZero=8
  baseColorFactor=(1.000,1.000,1.000,1.000) values=[1,1,1,1,1,1,1,1,0,...]
```

**Remaining issue**: `gbuffer_c` is still entirely zero and the backbuffer is
still the constant `(0.6314,0.6314,0.6314)` (=161/255), so a second upload/sampling
problem remains — most likely the material textures (generic path uses a 1x1
`empty_image = {0.5,0.5,0.5,0.5}` float array whose byte interpretation through
`CreateGlobalImage` is suspect) or the `PerFrame` lighting constants. A
`ZENGINE_CAPTURE_BASECOLOR` readback hook was added; the 1x1 readback did not
produce a log line, so that diagnostic still needs adjustment.

## Root cause of the blank DX12 frame (confirmed by GPU readback)

Extended the readback tool to buffers (`ZENGINE_CAPTURE_PERMATERIAL=1`):
```
DX12 PerMaterial CBV registered: range=128 resource=0x19BC66EE640 gpuVA=0x8db2000
DX12 CBV capture armed: size=128 -> buffer readback
DX12 PerMaterial CBV readback: size=128 floats=32 nonZero=0
  baseColorFactor=(0.000,0.000,0.000,0.000) values=[all 0.000 ...]
```
The **entire 128-byte `MeshMaterialUniform` CBV is zero**. `mesh_gbuffer.frag.hlsl`
computes `albedo = base_color * baseColorFactor.rgb` (the DX12 backend binds a
1x1 white placeholder for every material texture, see
`RenderResourceDx12.cpp:395-407`), so albedo = 1 * 0 = 0, `gbuffer_c` is entirely
zero, and `deferred_lighting.frag.hlsl` outputs `ambient + diffuse = 0` into
`backup_odd`. That propagates through ColorGrading (ACES+gamma of 0) to the
constant `(161,161,161)` backbuffer. `gbuffer_b` values `(0,0.498,0)` also
match `metallicFactor/roughnessFactor/normalScale = 0` with the shader's
hard-coded `0.5f`.

Upload chain: `RenderResourceDx12.cpp:386-393` builds `MeshMaterialUniform ubo{}`
and calls `FillMaterialUniformBytes(material, entity, &ubo)` before
`Dx12CreateGpuBufferFromStaging`. `FillMaterialUniformBytes`
(`RenderResource.h:350`) either copies `material.property_defaults` +
`entity.m_PropertyBlob` (when `shaderlab_property_layout` is true) or fills
from `entity.m_BaseColorFactor` etc. (defaults are 1,1,1,1). Since the CBV is
all zero, the remaining bisection is: shaderlab property blob path with empty
defaults/overrides, vs. staging upload not reaching the GPU buffer.

## DLSS 4.5 integration (ZEngine DX12)

Public SDK **NVIDIA Streamline 2.14.16** was downloaded into
`external/streamline/SDK` (release `streamline-sdk-v2.14.16.zip`, 263 MB) and
wired into the engine:

- `engine/Source/Runtime/CMakeLists.txt` conditionally adds
  `SDK/include` + `lib/x64/sl.interposer.lib` and defines
  `ZENGINE_HAS_STREAMLINE` when the SDK tree exists on Windows.
- `engine/Source/Runtime/Function/Render/DLSS/StreamlineIntegration.cpp` calls
  `slInit` (features `kFeatureDLSS`, `kFeatureDLSS_G`) and `slSetD3DDevice`;
  `DX12RHI::Initialize()` invokes it after device creation. Initialization is
  best effort and never blocks startup.
- Runtime DLLs (`sl.common.dll`, `sl.dlss.dll`, `sl.dlss_g.dll`,
  `sl.dlss_d.dll`, `sl.interposer.dll`, `nvngx_dlss.dll`, `nvngx_dlssg.dll`,
  ...) are deployed into `bin/Debug`.

Verified on this machine (RTX 5080, ZGame DX12):

```
Streamline(DLSS 4.5): slInit result=0 SDK=2.14.16
Streamline(DLSS 4.5): slSetD3DDevice result=0
Streamline(DLSS 4.5): feature=0 (kFeatureDLSS) requirements ... requiredTags=[
  kBufferTypeDepth, kBufferTypeMotionVectors,
  kBufferTypeScalingInputColor, kBufferTypeScalingOutputColor]
Streamline(DLSS 4.5): DLSS SR supported result=0 | Frame Generation supported result=0
```

`result=0` is `sl::Result::eOk`, so DLSS Super Resolution and Frame Generation
are both available on this adapter/driver. Frame Generation additionally needs
`kBufferTypeHUDLessColor` + `kBufferTypeUIColorAndAlpha`.

**Status**: SDK integration, device registration and feature-support detection
are done; **DLSS is not yet producing pixels**. The SDK itself lists what is
still missing in the engine: per-frame resource tags (depth, motion vectors,
scaling input/output colour, HUD-less colour), low-resolution rendering with
TAA jitter, `slDLSSSetOptions` + `slEvaluateFeature` in the frame, and the DX12
compose-chain fix / migration described above. No claim of an active DLSS
upscale pass is made.

## Art asset pipeline

**Yes, the pipeline is done.** A production-style character asset was generated
(text-to-3D, PBR, 120k-face budget) and imported into the shipped exe:

- `art/`: `d5d70d1d4a7ec0a3e374b395cb1d9898.obj` (59,952 vertices / 119,968
  triangles), `material.mtl`, and four PBR textures (base colour, normal,
  metallic, roughness), plus `preview.png` of the model itself.
- Import chain in `native/WanderingBlade.cpp`: `tinyobjloader` parses OBJ/MTL,
  `stb_image` decodes the diffuse texture; missing vertex normals are rebuilt by
  accumulating adjacent face normals; the Y-up mesh is converted to the game's
  Z-up space, centred and normalised to a 2.8-unit hero. Texture colours are
  sampled per vertex (dense mesh keeps the detail) and cached in a triangle
  soup, then uploaded to a 400k-vertex dynamic buffer each frame with the same
  Gouraud + specular + fog shading as the rest of the scene.
- The hero is now this textured high-poly swordsman (topknot and silver crown,
  cyan scarf, silver-black shoulder armour, white/blue robe, ice-blue sword);
  the six wardens and the environment stay procedural. If `art/` is missing the
  game falls back to the procedural `HeroYishuihan()` model.
- `art/` is resolved relative to the exe, so double-clicking the binary works.

Remaining gaps versus a full commercial pipeline: skeletal/skinned animation,
normal/metallic/roughness maps actually driving the shading (only the diffuse
map is sampled today), shadow maps, MSAA/TAA and IBL/PBR. Those are engine-scale
features, not asset-import blockers.

## Verify

```bat
python verify.py
```

34 checks: static wiring (exe, project, level, GUID, JS, art assets) plus a real 60-frame
run of the shipped exe that reads back the **GPU backbuffer** and asserts the
1280x720 frame contains the courtyard ground, stone path/walls/roofs, vermilion
pillars, bamboo, gold ridge, steel blades, character robes, plus the hero's cyan
scarf, silver-leaf armour and Ice Soul blade, a high-poly OBJ import, the
open-world minimap, sky dome, sun disc, river/lake water, analytic shadows,
4x MSAA sub-pixel shades, HUD text+bars and a rich textured palette. Log-only success
is explicitly not accepted. Last run: **34/34 passed** (2026-12-17).

## Android (ZEngine player)

`scripts/build_wandering_blade_android_apk.py` builds an APK that boots this level
on `ZGameAndroid`. The Android player unpacks a project tree from
`assets/zengine/`, so the script layers the level, `BladeDirector` script and its
ScriptRegistry entry onto a known-good Android project base
(`ZGameSmoke-project`), which already carries the `asset/objects` prefab tree,
textures and cooked assets. Copying this project directly would leave the ten
prefab references in the level dangling (they are shared via a Windows junction
on desktop).

```sh
python3 scripts/build_wandering_blade_android_apk.py \
    --deps /root/workspace/.build-deps --out /sdcard/Download/DSH-Go
```

The APK opens `asset/level/wandering_blade.scene`; `BladeDirector.ts` is bound
through `AssetRegistry/script_registry.json` and its shipped tsc output. The
standalone Win32 + D3D11 renderer is **not** part of the Android path, so the
blank-backbuffer limitation below applies to this package too.

## Known limitations (honest boundary)

- The ZEngine player path (`ZGame.exe -p ...`) still presents a blank backbuffer
  in this checkout; its level/scripts/HUD/camera work is kept as an in-engine
  project layer, not the launch entry.
- Environment and wardens remain procedural low-poly with one directional
  shading term; only the hero uses the textured art asset. No skeletal
  animation, PBR/IBL, shadow maps, MSAA/TAA or audio; text uses a built-in
  5x7 bitmap font.
- No `bundle.build` / packaged-player integration; the game is a single exe
  built by `native/build.bat` with VS2022 MSVC.
