extends Node3D

# Spherical wuxia world: walk on an Earth-like globe (render scale 1:1000).
# Rules still ported from projects/WanderingBlade/Scripts/BladeDirector.ts.

const STANCES := ["Hard", "Soft", "Odd"]
const PLANET_RADIUS := 6371.0
# Direction from the planet toward the sun, shared by the DirectionalLight3D and
# the atmospheric scattering pass. Chosen so the terminator crosses the initial
# orbit view (visible hemisphere ~69 deg from the sun), not a flat-lit disc.
const SUN_DIR := Vector3(-0.11, 0.955, 0.27)
# Continuous zoom bounds, expressed as multiples of the planet radius. Zooming
# in past ORBIT_MIN_ZOOM starts a continuous LANDING (camera keeps approaching
# the surface) instead of jumping straight into the 1:1 surface mode.
const ORBIT_MIN_ZOOM := 1.02
const ORBIT_MAX_ZOOM := 100000.0
const LANDING_TIME := 2.5
const LANDING_MIN_ZOOM := 1.0005
const EARTH_RADIUS_KM := 6371.0
# Region anchors in Blender lon/lat (see art/spec/planet.json).
const REGIONS := {
    "MOUNTAIN GATE": Vector2(1.90, 0.60), "SNOW RIDGE": Vector2(1.50, 1.05),
    "BAMBOO SEA": Vector2(2.00, 0.35), "ANCIENT PAGODA": Vector2(1.40, 0.55),
    "RIVER FORD": Vector2(1.85, 0.50)
}
var elev_lut := []
var elev_w := 0
var elev_h := 0
var relief_scale := 220.0

var hp := 140
var max_hp := 140
var qi := 60.0
var max_qi := 60.0
var technique := "Hard"
var chapter := 1
var kills := 0
var strike_cooldown := 0.0
var wardens := []
var player: CharacterBody3D
var hud: CanvasLayer
var world_env: Environment
var sky_ground: Sky
var sky_space: Sky
var camera_rig: Node3D
var cloud_shell: MeshInstance3D
var surface_world: Node3D
var surface_mode := false
var landmark_index := 0
var country_labels: Node3D
var labels_on := false
var unified_world: Node3D
var unified_mode := false
var landing_active := false
var landing_t := 0.0
var _surface_from_orbit := false
var atmo_pass: ColorRect
# Start in orbit. The player spawn (1.90, 0.60) is the MOUNTAIN_GATE landmark
# anchor; a close third-person camera there sits INSIDE the landmark's coloured
# geometry and opens on giant flat pink/purple/green polygons.
var orbit_view := true
var orbit_zoom := 2.6
var orbit_lon := 1.90
var orbit_lat := 0.60
var orbit_spin := false
var _orbit_ground_sky := false
var terrain_surface: MeshInstance3D
var terrain_detail: ShaderMaterial
var _detail_on := false
var terrain_patch: MeshInstance3D
var _patch_daymap: Texture2D
var _patch_center := Vector2(-99.0, -99.0)
var _patch_span := 0.0
var _height_grid := PackedFloat32Array()

func _ready() -> void:
    _load_elevation()
    _build_world()
    print("WUXIA_DIRECTOR_READY chapter=", chapter, " wardens=", wardens.size(),
          " planet=", get_node_or_null("Planet") != null,
          " radius=", PLANET_RADIUS, " earth_km=", EARTH_RADIUS_KM)

func _count_nodes(n: Node) -> int:
    var total := 1
    for c in n.get_children():
        total += _count_nodes(c)
    return total

func toggle_orbit() -> void:
    orbit_view = not orbit_view
    if camera_rig != null:
        camera_rig.orbit_view = orbit_view
    _sync_atmosphere_visibility()
    _sync_orbit_environment(true)
    print("[WanderingBlade] orbit view=", orbit_view)

# One source of truth for the screen-space pass: only the space orbit view
# should get atmospheric scattering, never the third-person or 1:1 surface
# views (toggle_surface() hides/unhides the whole layer by name).
func _sync_atmosphere_visibility() -> void:
    if atmo_pass == null: return
    var show: bool = orbit_view and not surface_mode
    atmo_pass.visible = show
    var layer := atmo_pass.get_parent()
    if layer != null: layer.visible = show

# Below ~2% of the radius the camera is inside the atmosphere: restore the
# blue sky and distance fog so the terrain reads as ground, not a starfield.
func _sync_orbit_environment(force: bool = false) -> void:
    # The 1:1 surface world owns its own sky/fog state.
    if world_env == null or surface_mode: return
    var near_ground: bool = orbit_view and orbit_alt() < PLANET_RADIUS * 0.02
    if not force and near_ground == _orbit_ground_sky: return
    _orbit_ground_sky = near_ground
    world_env.sky = sky_ground if near_ground or not orbit_view else sky_space
    world_env.fog_enabled = not orbit_view or near_ground
    if orbit_view and not near_ground:
        world_env.ambient_light_source = Environment.AMBIENT_SOURCE_COLOR
        world_env.ambient_light_color = Color(0.10, 0.13, 0.20)
    else:
        world_env.ambient_light_source = Environment.AMBIENT_SOURCE_SKY

# The GLB surface is a 288x144 grid with one 4096x2048 daymap: inside 1.75R
# that texture is magnified heavily, so the terrain reads as a blurry smear
# with straight polygon edges. Override only the land surface with a
# close-range detail shader: multi-octave colour micro-variation plus a
# tangent-space normal perturbation derived from the same noise gradient.
# The original materials (and the ocean's roughness/metallic) stay untouched
# outside the close-range band, so the whole-globe view is unchanged.
func _build_terrain_detail(daymap: Texture2D) -> void:
    var sh := Shader.new()
    sh.code = """
shader_type spatial;
uniform sampler2D daymap : source_color, filter_linear, repeat_enable;
uniform float detail_scale;
uniform float detail_strength;

float hash(vec2 p) { return fract(sin(dot(p, vec2(127.1, 311.7))) * 43758.5453); }
float vnoise(vec2 p) {
    vec2 i = floor(p);
    vec2 f = fract(p);
    f = f * f * (3.0 - 2.0 * f);
    float a = hash(i);
    float b = hash(i + vec2(1.0, 0.0));
    float c = hash(i + vec2(0.0, 1.0));
    float d = hash(i + vec2(1.0, 1.0));
    return mix(mix(a, b, f.x), mix(c, d, f.x), f.y);
}
float fbm(vec2 p) {
    float s = 0.0;
    float a = 0.5;
    for (int i = 0; i < 3; i++) {
        s += a * vnoise(p);
        p *= 2.03;
        a *= 0.5;
    }
    return s;
}
void fragment() {
    vec3 base = texture(daymap, UV).rgb;
    // Unsharp mask at one texel: recovers edges lost when the 4K daymap is
    // magnified ~30x near the surface, without inventing aliasing noise.
    vec2 tx = vec2(1.0 / 4096.0, 1.0 / 2048.0);
    vec3 blur = (texture(daymap, UV + vec2(tx.x, 0.0)).rgb
               + texture(daymap, UV - vec2(tx.x, 0.0)).rgb
               + texture(daymap, UV + vec2(0.0, tx.y)).rgb
               + texture(daymap, UV - vec2(0.0, tx.y)).rgb) * 0.25;
    vec3 sharp = base + (base - blur) * 0.8;
    vec2 dp = UV * detail_scale;
    float n = fbm(dp);
    float ridge = 1.0 - abs(fbm(dp * 0.5) * 2.0 - 1.0);
    vec3 tint = sharp * (0.90 + 0.20 * n) + vec3(0.02, 0.024, 0.015) * (ridge - 0.5);
    ALBEDO = mix(base, tint, detail_strength);
    float e = 0.35;
    float nx = fbm(dp + vec2(e, 0.0)) - fbm(dp - vec2(e, 0.0));
    float ny = fbm(dp + vec2(0.0, e)) - fbm(dp - vec2(0.0, e));
    NORMAL = normalize(NORMAL + (TANGENT * nx + BINORMAL * ny) * detail_strength * 0.9);
    ROUGHNESS = 0.9;
    METALLIC = 0.0;
}
"""
    _patch_daymap = daymap
    terrain_detail = ShaderMaterial.new()
    terrain_detail.shader = sh
    terrain_detail.set_shader_parameter("daymap", daymap)
    terrain_detail.set_shader_parameter("detail_scale", 1800.0)
    terrain_detail.set_shader_parameter("detail_strength", 0.60)

# --- close-range terrain LOD ----------------------------------------------
# The shipped GLB surface is a 288x144 lon/lat grid (~139 units per cell), so
# no amount of shader trickery creates real relief. Rebuild a 64x64 patch
# around the orbit focus: heights are bilinearly interpolated from the same
# 289x145 elevation LUT the GLB was generated from (so it sits on the original
# surface), plus three octaves of micro-relief. UVs stay equirectangular and
# use the same daymap, so the patch blends with the globe instead of tiling.
const PATCH_N := 64
const PATCH_LON := 288
const PATCH_LAT := 144

func _build_height_grid() -> void:
    if elev_lut.is_empty(): return
    var W: int = PATCH_LON + 1
    _height_grid.resize(W * (PATCH_LAT + 1))
    for j in range(PATCH_LAT + 1):
        var sj: int = clampi(j, 0, elev_h - 1)
        for i in range(PATCH_LON + 1):
            var si: int = clampi(i, 0, elev_w - 1)
            _height_grid[j * W + i] = float(elev_lut[sj * elev_w + si]) * relief_scale

func _glb_height(lon: float, lat: float) -> float:
    var W: int = PATCH_LON + 1
    var u: float = (lon + PI) / (2.0 * PI) * float(PATCH_LON)
    var v: float = (lat + PI * 0.5) / PI * float(PATCH_LAT)
    var i := clampi(floori(u), 0, PATCH_LON - 1)
    var j := clampi(floori(v), 0, PATCH_LAT - 1)
    var fu := clampf(u - float(i), 0.0, 1.0)
    var fv := clampf(v - float(j), 0.0, 1.0)
    var h00 := _height_grid[j * W + i]
    var h10 := _height_grid[j * W + i + 1]
    var h01 := _height_grid[(j + 1) * W + i]
    var h11 := _height_grid[(j + 1) * W + i + 1]
    return lerpf(lerpf(h00, h10, fu), lerpf(h01, h11, fu), fv)

func _hash2(i: int, j: int) -> float:
    return absf(fmod(sin(float(i) * 127.1 + float(j) * 311.7) * 43758.5453, 1.0))

func _noise2(x: float, y: float) -> float:
    var ix := floori(x)
    var iy := floori(y)
    var fx: float = x - float(ix)
    var fy: float = y - float(iy)
    fx = fx * fx * (3.0 - 2.0 * fx)
    fy = fy * fy * (3.0 - 2.0 * fy)
    return lerpf(lerpf(_hash2(ix, iy), _hash2(ix + 1, iy), fx),
                 lerpf(_hash2(ix, iy + 1), _hash2(ix + 1, iy + 1), fx), fy)

func _patch_h(lon: float, lat: float) -> float:
    var n: float = 6.0 * (_noise2(lon * 300.0, lat * 300.0) - 0.5) \
            + 3.0 * (_noise2(lon * 900.0, lat * 900.0) - 0.5) \
            + 1.5 * (_noise2(lon * 2700.0, lat * 2700.0) - 0.5)
    return _glb_height(lon, lat) + n + 25.0

func _create_terrain_patch() -> void:
    if _patch_daymap == null or terrain_detail == null: return
    _build_height_grid()
    terrain_patch = MeshInstance3D.new()
    terrain_patch.name = "TerrainPatch"
    var pm := ShaderMaterial.new()
    pm.shader = terrain_detail.shader
    pm.set_shader_parameter("daymap", _patch_daymap)
    pm.set_shader_parameter("detail_scale", 1800.0)
    pm.set_shader_parameter("detail_strength", 0.60)
    terrain_patch.material_override = pm
    terrain_patch.visible = false
    add_child(terrain_patch)

func _rebuild_patch() -> void:
    if terrain_patch == null: return
    var st := SurfaceTool.new()
    st.begin(Mesh.PRIMITIVE_TRIANGLES)
    var N: int = PATCH_N
    for j in range(N + 1):
        for i in range(N + 1):
            var u: float = float(i) / float(N)
            var v: float = float(j) / float(N)
            var lon: float = _patch_center.x + (u - 0.5) * 2.0 * _patch_span
            var lat: float = clampf(_patch_center.y + (v - 0.5) * 2.0 * _patch_span, -1.55, 1.55)
            var radial := Vector3(cos(lat) * cos(lon), sin(lat), -cos(lat) * sin(lon))
            # glTF equirect UV: u=(lon+pi)/2pi, v is flipped (1 at south pole).
            st.set_uv(Vector2((lon + PI) / (2.0 * PI), 1.0 - (lat + PI * 0.5) / PI))
            st.add_vertex(radial * (PLANET_RADIUS + _patch_h(lon, lat)))
    for j in range(N):
        for i in range(N):
            var a: int = j * (N + 1) + i
            var b: int = a + 1
            var c: int = a + N + 1
            var d: int = c + 1
            st.add_index(a); st.add_index(c); st.add_index(b)
            st.add_index(b); st.add_index(c); st.add_index(d)
    st.generate_normals()
    terrain_patch.mesh = st.commit()

func _sync_terrain_detail() -> void:
    if terrain_surface == null or terrain_detail == null: return
    # The orbit camera now stops at 1.25R, so the detail layer has to engage
    # inside the reachable band (1.25R..1.75R) rather than below 0.08R.
    var want: bool = orbit_view and not surface_mode \
            and orbit_alt() < PLANET_RADIUS * 0.75
    if want == _detail_on: return
    _detail_on = want
    if want:
        terrain_surface.set_surface_override_material(0, terrain_detail)
    else:
        terrain_surface.set_surface_override_material(0, null)
    if terrain_patch == null: return
    terrain_patch.visible = want
    if not want: return
    var span: float = clampf(orbit_alt() / PLANET_RADIUS * 3.0, 0.05, 0.25)
    var center := Vector2(orbit_lon, orbit_lat)
    if _patch_span == 0.0 or center.distance_to(_patch_center) > span * 0.4 \
            or absf(span - _patch_span) > span * 0.25:
        _patch_center = center
        _patch_span = span
        _rebuild_patch()

func orbit_alt() -> float:
    return PLANET_RADIUS * (orbit_zoom - 1.0)

func zoom_orbit(delta: float) -> void:
    # Zoom is continuous across the scale boundary: past the closest global
    # preview we land in the 1:1 surface world at human eye height, and zooming
    # out steps back to third person and then to the orbit view. This makes the
    # wheel / pinch / + inputs reach a real first-person view without needing
    # a separate 地 button.
    if surface_mode:
        if delta > 0.0 and surface_world != null:
            if surface_world.first_person:
                surface_world.set_first_person(false)
            else:
                toggle_surface()
        return
    if delta < 0.0 and orbit_view and orbit_zoom <= ORBIT_MIN_ZOOM + 0.0001:
        start_landing()
        return
    # Multiplicative (exponential) zoom: one step is a constant ratio at any
    # scale. The lower bound keeps the orbit camera OUTSIDE every shell (largest
    # atmosphere shell is R+700) and far enough that the 4K global daymap has
    # useful resolution: 1.25 radii is ~1590 m above sea level. Camera far
    # grows with the zoom (see camera_rig.gd).
    orbit_zoom = clampf(orbit_zoom * exp(delta), ORBIT_MIN_ZOOM, ORBIT_MAX_ZOOM)

func start_landing() -> void:
    if landing_active or surface_mode: return
    landing_active = true
    landing_t = 0.0
    print("[WanderingBlade] landing start (continuous zoom)")

func _advance_landing(delta: float) -> void:
    if not landing_active: return
    landing_t += delta / LANDING_TIME
    var u: float = clampf(landing_t, 0.0, 1.0)
    # Camera keeps zooming in continuously: no mode switch until it arrives.
    orbit_zoom = lerpf(ORBIT_MIN_ZOOM, LANDING_MIN_ZOOM, u)
    if landing_t >= 1.0:
        landing_active = false
        if surface_world != null:
            surface_world.set_origin(orbit_lon, orbit_lat)
        toggle_surface()
        if surface_world != null:
            surface_world.set_first_person(true)
        print("[WanderingBlade] landing done -> 1:1 first person")

func rotate_orbit(dlon: float, dlat: float) -> void:
    # Near the ground an angular step would jump hundreds of units; scale it
    # with altitude so dragging becomes a smooth look-around/pan.
    var s: float = clampf(orbit_alt() / (PLANET_RADIUS * 0.3), 0.002, 1.0)
    orbit_lon = fmod(orbit_lon + dlon * s + PI, 2.0 * PI) - PI
    orbit_lat = clampf(orbit_lat + dlat * s, -1.45, 1.45)

func toggle_spin() -> void:
    orbit_spin = not orbit_spin
    print("[WanderingBlade] orbit spin=", orbit_spin)

func toggle_surface() -> void:
    if not surface_mode:
        _surface_from_orbit = orbit_view
    surface_mode = not surface_mode
    if camera_rig != null:
        var orbit_cam := camera_rig.get_child(0) as Camera3D
        if orbit_cam != null: orbit_cam.current = not surface_mode
    if surface_world != null:
        surface_world.visible = surface_mode
        var sc := surface_world.get_node_or_null("SurfaceCamera") as Camera3D
        if sc != null: sc.current = surface_mode
    for n in ["Planet", "GeoDetails", "Clouds", "Atmosphere", "TerrainPatch",
              "CountryBorders"]:
        var node := get_node_or_null(n)
        if node != null: node.visible = not surface_mode
    if country_labels != null:
        country_labels.visible = labels_on and not surface_mode
    if player != null: player.visible = not surface_mode
    for w in wardens:
        w.visible = (not surface_mode) and w.active
    if world_env != null:
        world_env.sky = sky_ground
        world_env.fog_enabled = not surface_mode
    orbit_view = false
    # Leaving a zoom-driven landing returns to the orbit view (so the wheel can
    # keep zooming out); leaving the 地 button returns to third person.
    if not surface_mode and _surface_from_orbit:
        orbit_view = true
        orbit_zoom = ORBIT_MIN_ZOOM
        if camera_rig != null: camera_rig.orbit_view = true
        # The surface mode owns sky/fog/ambient; force the orbit environment
        # back (starfield, no fog) rather than relying on the cached state.
        _sync_orbit_environment(true)
    _sync_atmosphere_visibility()
    print("[WanderingBlade] surface mode=", surface_mode)

# Jump straight to the Forbidden City landmark in the 1:1 surface world.
func goto_forbidden_city() -> void:
    if surface_world == null: return
    if not surface_mode:
        toggle_surface()
    surface_world.set_origin(surface_world.FORBIDDEN_LON,
                             surface_world.FORBIDDEN_LAT)
    surface_world.set_first_person(true)
    print("[WanderingBlade] goto Forbidden City")

func goto_landmark(idx: int) -> void:
    if surface_world == null: return
    if not surface_mode:
        toggle_surface()
    var lm = surface_world.LANDMARKS[idx]
    surface_world.set_origin(float(lm["lon"]), float(lm["lat"]))
    surface_world.set_first_person(true)
    print("[WanderingBlade] goto landmark=", lm["label"])

func next_landmark() -> void:
    if surface_world == null: return
    landmark_index = (landmark_index + 1) % surface_world.LANDMARKS.size()
    goto_landmark(landmark_index)

func toggle_country_labels() -> void:
    labels_on = not labels_on
    if country_labels != null:
        country_labels.visible = labels_on and not surface_mode
    print("[WanderingBlade] country labels=", labels_on)

func toggle_unified() -> void:
    unified_mode = not unified_mode
    if unified_world != null:
        unified_world.visible = unified_mode
        var uc := unified_world.get_node_or_null("UnifiedCamera") as Camera3D
        if uc != null: uc.current = unified_mode
    if camera_rig != null:
        var oc := camera_rig.get_child(0) as Camera3D
        if oc != null: oc.current = not unified_mode
    for n in ["Planet", "GeoDetails", "Clouds", "Atmosphere", "TerrainPatch",
              "CountryBorders"]:
        var node := get_node_or_null(n)
        if node != null: node.visible = not unified_mode and not surface_mode
    if country_labels != null: country_labels.visible = labels_on and not unified_mode and not surface_mode
    if surface_world != null: surface_world.visible = surface_mode and not unified_mode
    orbit_view = false
    print("[WanderingBlade] unified mode=", unified_mode)

func _build_country_labels() -> void:
    var f := FileAccess.open("res://assets/country_labels.json", FileAccess.READ)
    if f == null: return
    var d = JSON.parse_string(f.get_as_text())
    if d == null: return
    country_labels = Node3D.new()
    country_labels.name = "CountryLabels"
    add_child(country_labels)
    var font := SystemFont.new()
    for e in d:
        var lab := Label3D.new()
        lab.text = e["zh"] if e["zh"] != "" else e["en"]
        lab.font = font
        lab.font_size = 32
        lab.pixel_size = 0.02
        lab.billboard = BaseMaterial3D.BILLBOARD_ENABLED
        lab.modulate = Color(0.95, 0.98, 1.0, 0.9)
        var lon: float = float(e["lon"])
        var lat: float = float(e["lat"])
        var up := Vector3(cos(lat) * cos(lon), sin(lat), -cos(lat) * sin(lon))
        lab.position = up * (PLANET_RADIUS + planet_h(lon, lat) + 90.0)
        country_labels.add_child(lab)
    country_labels.visible = false
    print("[WanderingBlade] country labels built=", country_labels.get_child_count())

func _input(event: InputEvent) -> void:
    if event is InputEventKey and event.pressed and event.keycode == KEY_O:
        toggle_orbit()
    elif event is InputEventKey and event.pressed and event.keycode == KEY_G:
        goto_forbidden_city()
    elif event is InputEventKey and event.pressed and orbit_view:
        if event.keycode == KEY_LEFT: rotate_orbit(-0.12, 0.0)
        elif event.keycode == KEY_RIGHT: rotate_orbit(0.12, 0.0)
        elif event.keycode == KEY_UP: rotate_orbit(0.0, 0.10)
        elif event.keycode == KEY_DOWN: rotate_orbit(0.0, -0.10)
        elif event.keycode == KEY_R: toggle_spin()
    elif event is InputEventKey and event.pressed and surface_mode and surface_world != null:
        if event.keycode == KEY_LEFT: surface_world.rotate_view(-0.12, 0.0)
        elif event.keycode == KEY_RIGHT: surface_world.rotate_view(0.12, 0.0)
        elif event.keycode == KEY_UP: surface_world.rotate_view(0.0, -0.10)
        elif event.keycode == KEY_DOWN: surface_world.rotate_view(0.0, 0.10)
    elif event is InputEventMouseButton and event.pressed and (orbit_view or surface_mode):
        if event.button_index == MOUSE_BUTTON_WHEEL_UP:
            zoom_orbit(-0.22)
        elif event.button_index == MOUSE_BUTTON_WHEEL_DOWN:
            zoom_orbit(0.22)

# --- spherical navigation -------------------------------------------------
# Real elevation LUT (baked from art/elevation.jpg by build_planet.py), so the
# player's ground height matches the globe's actual mesh exactly.
func _load_elevation() -> void:
    var f := FileAccess.open("res://assets/elevation_lut.json", FileAccess.READ)
    if f == null:
        return
    var d = JSON.parse_string(f.get_as_text())
    if d == null:
        return
    elev_w = int(d["width"])
    elev_h = int(d["height"])
    relief_scale = float(d["relief_scale"])
    elev_lut = d["data"]

# Same LUT as a 289x145 greyscale texture, so the screen-space atmosphere pass
# can reconstruct the real terrain occlusion instead of assuming a sphere.
func _make_elev_texture() -> ImageTexture:
    if elev_lut.is_empty(): return null
    var img := Image.create(elev_w, elev_h, false, Image.FORMAT_RGBA8)
    for j in range(elev_h):
        for i in range(elev_w):
            var v: float = clampf(float(elev_lut[j * elev_w + i]), 0.0, 1.0)
            img.set_pixel(i, j, Color(v, v, v, 1.0))
    return ImageTexture.create_from_image(img)

func planet_h(lon: float, lat: float) -> float:
    if elev_lut.is_empty():
        return 0.0
    var u: float = (lon + PI) / (2.0 * PI) * float(elev_w - 1)
    var v: float = (lat + PI / 2.0) / PI * float(elev_h - 1)
    var i0 := clampi(int(floor(u)), 0, elev_w - 2)
    var j0 := clampi(int(floor(v)), 0, elev_h - 2)
    var fu: float = u - float(i0)
    var fv: float = v - float(j0)
    var h00: float = float(elev_lut[j0 * elev_w + i0])
    var h10: float = float(elev_lut[j0 * elev_w + i0 + 1])
    var h01: float = float(elev_lut[(j0 + 1) * elev_w + i0])
    var h11: float = float(elev_lut[(j0 + 1) * elev_w + i0 + 1])
    return lerpf(lerpf(h00, h10, fu), lerpf(h01, h11, fu), fv) * relief_scale

# Godot (X,Y,Z) = Blender (x,z,-y); radial unit vector -> lon/lat.
func lonlat_of(up: Vector3) -> Vector2:
    return Vector2(atan2(-up.z, up.x), asin(clampf(up.y, -1.0, 1.0)))

func planet_height(up: Vector3) -> float:
    var ll := lonlat_of(up)
    return planet_h(ll.x, ll.y)

func sphere_pos(lon: float, lat: float) -> Vector3:
    var up := Vector3(cos(lat) * cos(lon), sin(lat), -cos(lat) * sin(lon))
    return up * (PLANET_RADIUS + planet_h(lon, lat))

func basis_at(up: Vector3) -> Array:
    var east := Vector3(0, 1, 0).cross(up).normalized()
    if east.length() < 0.001:
        east = Vector3(1, 0, 0)
    var north := up.cross(east).normalized()
    return [east, north]

func sphere_move(pos: Vector3, dir: Vector2, speed: float, delta: float) -> Vector3:
    var up := pos.normalized()
    var b := basis_at(up)
    var tangent: Vector3 = b[0] * dir.x + b[1] * dir.y
    var next := pos + tangent * speed * delta
    var nup := next.normalized()
    return nup * (PLANET_RADIUS + planet_height(nup))

func region_at(p: Vector3) -> String:
    var ll := lonlat_of(p.normalized())
    var best := ""
    var best_d := 99.0
    for name in REGIONS:
        var r: Vector2 = REGIONS[name]
        var d: float = absf(ll.x - r.x) + absf(ll.y - r.y)
        if d < best_d:
            best_d = d
            best = name
    return best

func _build_world() -> void:
    var sky := WorldEnvironment.new()
    var env := Environment.new()
    env.background_mode = Environment.BG_SKY
    var mat := ProceduralSkyMaterial.new()
    mat.sky_top_color = Color(0.22, 0.42, 0.72)
    mat.sky_horizon_color = Color(0.72, 0.82, 0.90)
    mat.ground_bottom_color = Color(0.36, 0.52, 0.68)
    mat.ground_horizon_color = Color(0.62, 0.72, 0.82)
    sky_ground = Sky.new()
    sky_ground.sky_material = mat
    sky_space = Sky.new()
    var pano := PanoramaSkyMaterial.new()
    pano.panorama = load("res://assets/starfield.png")
    sky_space.sky_material = pano
    env.sky = sky_ground
    env.ambient_light_source = Environment.AMBIENT_SOURCE_SKY
    env.fog_enabled = true
    env.fog_light_color = Color(0.62, 0.74, 0.82)
    env.fog_density = 0.0
    env.fog_depth_begin = 120.0
    env.fog_depth_end = 3000.0
    sky.environment = env
    add_child(sky)
    world_env = env

    var sun := DirectionalLight3D.new()
    # Local -Z is the light's travel direction; align it with -SUN_DIR so the
    # lighting and the atmosphere agree on where the day side is.
    sun.quaternion = Quaternion(Vector3(0, 0, -1), -SUN_DIR)
    sun.light_energy = 1.6
    add_child(sun)

    var planet := (load("res://assets/planet.glb") as PackedScene).instantiate()
    planet.name = "Planet"
    add_child(planet)
    var borders := (load("res://assets/country_borders.glb") as PackedScene)
    if borders != null:
        var b := borders.instantiate()
        b.name = "CountryBorders"
        add_child(b)
    _build_country_labels()
    terrain_surface = planet.find_child("Planet_Surface", true, false) as MeshInstance3D
    if terrain_surface != null:
        var land := terrain_surface.mesh.surface_get_material(0) as StandardMaterial3D
        if land != null and land.albedo_texture != null:
            _build_terrain_detail(land.albedo_texture)
            _create_terrain_patch()

    # Real river centerlines + biome-driven forest trees (same lon/lat frame).
    var details := (load("res://assets/details.glb") as PackedScene).instantiate()
    details.name = "GeoDetails"
    add_child(details)

    # Cloud shell: baked RGBA (white + tRNS cloud amount as alpha).
    var clouds := MeshInstance3D.new()
    clouds.name = "Clouds"
    var cm := SphereMesh.new()
    cm.radius = PLANET_RADIUS + 180.0
    cm.height = cm.radius * 2.0
    cm.radial_segments = 64
    cm.rings = 32
    clouds.mesh = cm
    var cmat := StandardMaterial3D.new()
    cmat.albedo_texture = load("res://assets/clouds_rgba.png")
    cmat.transparency = BaseMaterial3D.TRANSPARENCY_ALPHA
    cmat.shading_mode = BaseMaterial3D.SHADING_MODE_PER_PIXEL
    cmat.cull_mode = BaseMaterial3D.CULL_BACK
    cmat.depth_draw_mode = BaseMaterial3D.DEPTH_DRAW_DISABLED
    cmat.albedo_color = Color(1, 1, 1, 0.45)
    clouds.material_override = cmat
    add_child(clouds)
    cloud_shell = clouds

    # Atmosphere: one full-screen deferred-style lighting pass. The three
    # additive shells used before each drew a rim^5 silhouette, stacking into
    # hard concentric rings. Here the planet is a perfect sphere, so analytic
    # ray/sphere depth replaces a GBuffer and the scattering integral runs once
    # per screen pixel; the chord length goes to zero at the shell silhouette,
    # so the glow fades out continuously with no geometry edge.
    var atmo := CanvasLayer.new()
    atmo.name = "Atmosphere"
    atmo.layer = -1  # behind the HUD (default layer 0)
    var bbc := BackBufferCopy.new()
    bbc.copy_mode = BackBufferCopy.COPY_MODE_VIEWPORT
    atmo.add_child(bbc)
    var rect := ColorRect.new()
    rect.name = "AtmospherePass"
    rect.set_anchors_preset(Control.PRESET_FULL_RECT)
    rect.mouse_filter = Control.MOUSE_FILTER_IGNORE
    var ash := Shader.new()
    ash.code = """
shader_type canvas_item;
uniform sampler2D screen_tex : hint_screen_texture, repeat_disable, filter_nearest;
uniform vec3 cam_pos;
uniform vec3 cam_right;
uniform vec3 cam_up;
uniform vec3 cam_forward;
uniform vec3 sun_dir;
uniform float tan_half_fov;
uniform float aspect;
uniform float planet_r;
uniform float strength;
uniform sampler2D elev_lut : filter_linear, repeat_disable;
uniform float relief_scale;

vec2 ray_sphere(vec3 ro, vec3 rd, float r) {
    float b = dot(ro, rd);
    float c = dot(ro, ro) - r * r;
    float h = b * b - c;
    if (h < 0.0) return vec2(-1.0, -1.0);
    h = sqrt(h);
    return vec2(-b - h, -b + h);
}

// Real terrain height (render units) in a radial direction, from the same
// elevation LUT that generated the GLB. The globe is NOT a perfect sphere:
// peaks reach relief_scale above planet_r, so a sphere-only occlusion would
// light up rays that actually graze a mountain ridge and draw a jagged blue
// staircase along the limb.
float terrain_h(vec3 n) {
    float lon = atan(-n.z, n.x);
    float lat = asin(clamp(n.y, -1.0, 1.0));
    vec2 uv = clamp(vec2((lon + PI) / (2.0 * PI), (lat + PI * 0.5) / PI),
                    vec2(0.0), vec2(1.0));
    return texture(elev_lut, uv).r * relief_scale;
}

void fragment() {
    vec3 scene = texture(screen_tex, SCREEN_UV).rgb;
    vec3 glow = vec3(0.0);
    if (strength > 0.0) {
        vec2 ndc = SCREEN_UV * 2.0 - 1.0;
        vec3 rd = normalize(cam_forward
            + cam_right * (ndc.x * tan_half_fov * aspect)
            - cam_up * (ndc.y * tan_half_fov));
        vec3 ro = cam_pos;
        vec3 sd = normalize(sun_dir);
        // Thin shell at a realistic 2.5% of the radius. The sphere is only an
        // integration interval: the chord length vanishes continuously at its
        // silhouette, so no projected ring can appear.
        float shell = planet_r * 0.032;
        float atmo_r = planet_r + shell;
        float H = shell / 3.0;
        float soft = shell * 0.25;
        vec2 ta = ray_sphere(ro, rd, atmo_r);
        if (ta.y > 0.0) {
            float t0 = max(ta.x, 0.0);
            float t1 = ta.y;
            float tc = max(-dot(ro, rd), 0.0);
            vec3 q = ro + rd * tc;
            float dmin = length(q);
            // Depth-buffer equivalent: occlusion by the real relief along this
            // ray's closest-approach direction, not by an analytic sphere.
            float surface_r = planet_r + terrain_h(q / max(dmin, 1.0));
            const int STEPS = 32;
            float seg = max((t1 - t0) / float(STEPS), 0.0);
            float acc = 0.0;
            for (int i = 0; i < STEPS; i++) {
                vec3 p = ro + rd * (t0 + (float(i) + 0.5) * seg);
                float r = length(p);
                float h = max(r - surface_r, 0.0);
                // Soft terrain occlusion = continuous "GBuffer depth".
                float visible = smoothstep(surface_r - soft, surface_r + soft, r);
                float dens = exp(-h / H);
                // Wide day ramp: bright day limb, dark night limb, no seam.
                float sun = smoothstep(-0.35, 0.65, dot(p / max(r, 1.0), sd));
                acc += dens * visible * sun * seg;
            }
            float cos_t = dot(rd, sd);
            float phase = 0.75 + 0.25 * cos_t * cos_t;
            float scatter = 1.0 - exp(-acc * phase / 150.0);
            // A disc-wide haze used to peak right at the limb and light up the
            // stepped 288x144 GLB silhouette, drawing a jagged white/cyan
            // crack. Keep only a weak, wide aerial perspective over the disc
            // (flat at the silhouette, so no mesh outline is highlighted) and
            // let the analytic shell supply the smooth arc on the sky side.
            float disc = smoothstep(planet_r - shell * 20.0, surface_r, dmin);
            float sky = smoothstep(surface_r, surface_r + shell * 0.5, dmin);
            float aerial = 0.45 * disc + 0.55 * sky;
            // Twilight warmth near the terminator, Rayleigh blue elsewhere.
            float sd_dot = dot(q / max(dmin, 1.0), sd);
            float twilight = exp(-pow((sd_dot - 0.05) / 0.35, 2.0));
            vec3 tint = mix(vec3(0.24, 0.52, 1.00), vec3(1.00, 0.52, 0.28), twilight * 0.50);
            float cam_fade = smoothstep(0.0, shell * 3.0, length(ro) - surface_r);
            glow = tint * scatter * aerial * strength * 1.0 * cam_fade;
        }
    }
    COLOR = vec4(scene + glow, 1.0);
}
"""
    var asm := ShaderMaterial.new()
    asm.shader = ash
    asm.set_shader_parameter("sun_dir", SUN_DIR)
    asm.set_shader_parameter("planet_r", PLANET_RADIUS)
    asm.set_shader_parameter("strength", 1.0)
    var elev_tex := _make_elev_texture()
    if elev_tex != null:
        asm.set_shader_parameter("elev_lut", elev_tex)
        asm.set_shader_parameter("relief_scale", relief_scale)
    rect.material = asm
    rect.visible = orbit_view
    atmo.add_child(rect)
    add_child(atmo)
    atmo_pass = rect

    player = CharacterBody3D.new()
    player.set_script(load("res://scripts/player.gd"))
    player.position = sphere_pos(1.90, 0.60)
    player.director = self
    add_child(player)
    var hero := (load("res://assets/hero.glb") as PackedScene).instantiate()
    player.add_child(hero)

    # Six wardens at region anchors (plus an extra near the gate).
    var anchors := [Vector2(1.90, 0.60), Vector2(1.94, 0.62), Vector2(1.50, 1.05),
                    Vector2(2.00, 0.35), Vector2(1.40, 0.55), Vector2(1.85, 0.50)]
    var warden_scene := load("res://assets/warden.glb") as PackedScene
    for i in range(anchors.size()):
        var a: Vector2 = anchors[i]
        var w := Node3D.new()
        w.set_script(load("res://scripts/warden.gd"))
        w.name = "Blade_Dummy_%d" % (i + 1)
        w.position = sphere_pos(a.x, a.y)
        w.quaternion = Quaternion(Vector3.UP, w.position.normalized())
        w.stance = STANCES[i % 3]
        w.active = i < 3
        w.visible = w.active
        w.add_child(warden_scene.instantiate())
        add_child(w)
        wardens.append(w)

    var rig := Node3D.new()
    rig.set_script(load("res://scripts/camera_rig.gd"))
    rig.target = player
    rig.director = self
    var cam := Camera3D.new()
    cam.current = true
    cam.fov = 68.0
    cam.far = 60000.0
    rig.add_child(cam)
    add_child(rig)
    camera_rig = rig

    hud = CanvasLayer.new()
    hud.set_script(load("res://scripts/hud.gd"))
    add_child(hud)

    var touch := Control.new()
    touch.set_script(load("res://scripts/touch_controls.gd"))
    touch.director = self
    hud.add_child(touch)
    player.touch = touch

    # True 1:1 surface mode (floating origin + local clipmap), hidden until
    # the 地 button is pressed.
    var surface := Node3D.new()
    surface.name = "SurfaceWorld"
    surface.set_script(load("res://scripts/surface_world.gd"))
    surface.director = self
    surface.touch = touch
    surface.visible = false
    add_child(surface)
    surface_world = surface

    var unified := Node3D.new()
    unified.name = "UnifiedWorld"
    unified.set_script(load("res://scripts/unified_world.gd"))
    unified.director = self
    unified.touch = touch
    unified.visible = false
    add_child(unified)
    unified_world = unified

    var meshes := 0
    for n in planet.find_children("*", "MeshInstance3D", true, false):
        meshes += 1
    print("WUXIA_ASSETS planet_meshes=", meshes,
          " hero_nodes=", _count_nodes(hero),
          " warden_nodes=", _count_nodes(wardens[0]))
    # Sync the initial orbit view before the first _process() frame: camera rig,
    # atmosphere pass visibility, starfield sky/fog/ambient and its uniforms.
    camera_rig.orbit_view = orbit_view
    _sync_atmosphere_visibility()
    _sync_orbit_environment(true)
    sync_atmosphere_uniforms()

func counter(attack: String, guard: String) -> float:
    if attack == "Hard" and guard == "Soft": return 1.5
    if attack == "Soft" and guard == "Odd": return 1.5
    if attack == "Odd" and guard == "Hard": return 1.5
    if guard == "Hard" and attack == "Soft": return 0.65
    if guard == "Odd" and attack == "Hard": return 0.65
    if guard == "Soft" and attack == "Odd": return 0.65
    return 1.0

func strike() -> void:
    if strike_cooldown > 0.0 or qi < 6.0: return
    qi -= 6.0
    strike_cooldown = 0.4
    var hits := 0
    for w in wardens:
        if not w.active: continue
        if w.position.distance_to(player.position) > 4.5: continue
        var factor := counter(technique, w.stance)
        var dmg := int(round(22.0 * factor))
        w.hp -= dmg
        hits += 1
        print("[WanderingBlade] ", technique, " vs ", w.stance, " x", factor,
              " -> ", w.name, " -", dmg, " (", max(0, w.hp), ")")
        if w.hp <= 0:
            w.active = false
            w.visible = false
            kills += 1
            _advance_chapter()
    if hits == 0:
        print("[WanderingBlade] strike misses - close within 4.5 units.")

func _advance_chapter() -> void:
    if chapter == 1 and kills >= 3:
        chapter = 2
        for i in range(3, wardens.size()):
            wardens[i].active = true
            wardens[i].visible = true
        print("[WanderingBlade] Chapter 2 - The Bamboo Formation. Three more wardens awake.")
    elif chapter == 2 and kills >= wardens.size():
        chapter = 3
        print("[WanderingBlade] Chapter 3 - The Blade Rests. Court cleared, ", hp, " hp left.")

# Called from camera_rig.gd right after it moves/looks the camera, so the
# screen-space pass never renders with a one-frame-stale cam_pos while zooming.
func sync_atmosphere_uniforms() -> void:
    if atmo_pass == null or not atmo_pass.visible: return
    var cam := camera_rig.get_child(0) as Camera3D
    var xf := cam.global_transform
    var vs: Vector2i = get_viewport().size
    var asm := atmo_pass.material as ShaderMaterial
    asm.set_shader_parameter("cam_pos", xf.origin)
    asm.set_shader_parameter("cam_right", xf.basis.x)
    asm.set_shader_parameter("cam_up", xf.basis.y)
    asm.set_shader_parameter("cam_forward", -xf.basis.z)
    asm.set_shader_parameter("tan_half_fov", tan(deg_to_rad(cam.fov) * 0.5))
    asm.set_shader_parameter("aspect", float(vs.x) / maxf(1.0, float(vs.y)))

func _process(delta: float) -> void:
    _advance_landing(delta)
    if cloud_shell != null:
        cloud_shell.rotate_y(delta * 0.0006)
    sync_atmosphere_uniforms()
    _sync_orbit_environment()
    _sync_terrain_detail()
    if orbit_view and orbit_spin:
        rotate_orbit(delta * 0.06, 0.0)
    strike_cooldown = max(0.0, strike_cooldown - delta)
    qi = min(max_qi, qi + delta * 3.0)
    var active_positions := []
    var nearest := -1.0
    for w in wardens:
        if not w.active: continue
        active_positions.append(lonlat_of(w.position.normalized()))
        var d: float = w.position.distance_to(player.position)
        if nearest < 0.0 or d < nearest: nearest = d
        w.cooldown = max(0.0, w.cooldown - delta)
        w.shift_timer -= delta
        if w.shift_timer <= 0.0:
            w.shift_timer = 4.0 + randf() * 2.0
            w.stance = STANCES[(STANCES.find(w.stance) + 1) % 3]
        if d < 3.0 and w.cooldown <= 0.0:
            w.cooldown = 2.0
            var dmg := int(round(8.0 * counter(w.stance, technique)))
            hp -= dmg
            print("[WanderingBlade] ", w.name, " (", w.stance, ") hits you -", dmg,
                  " hp (", max(0, hp), ")")
            if hp <= 0:
                print("[WanderingBlade] The snow falls without a sound. You fell at chapter ", chapter)
                set_process(false)
                return
    if hud != null:
        var ll := lonlat_of(player.position.normalized())
        var view_tag: String = ""
        var scale_text: String = ""
        if surface_mode:
            view_tag = "  ·  1:1 SURFACE"
            if surface_world != null:
                ll = Vector2(surface_world.player_lon, surface_world.player_lat)
                var eye_label: String = "EYE 1.7 m" if surface_world.first_person else "CAM 22 m"
                scale_text = "1:1  %s  ELEV %d m" % [eye_label, int(surface_world.local_pos.y)]
                if surface_world.first_person:
                    view_tag += "  ·  FIRST PERSON"
                if surface_world.is_forbidden_city():
                    view_tag += "  ·  故宫"
                else:
                    for lm in surface_world.LANDMARKS:
                        if absf(surface_world.origin_lon - float(lm["lon"])) < 0.01 \
                                and absf(surface_world.origin_lat - float(lm["lat"])) < 0.01:
                            view_tag += "  ·  " + lm["label"]
        elif orbit_view:
            view_tag = "  ·  ORBIT" + ("  ·  SPIN" if orbit_spin else "")
        hud.set_status("WANDERING BLADE  ·  CHAPTER %d%s" % [chapter, view_tag],
                       "HP %d/%d   QI %d/%d   TECHNIQUE %s   KILLS %d" %
                       [max(0, hp), max_hp, int(qi), int(max_qi), technique, kills],
                        region_at(player.position), ll, nearest, active_positions,
                        orbit_zoom, scale_text)
