extends Node3D

# True 1:1 Earth surface mode: floating origin + local clipmap terrain.
# All RENDER coordinates are local to the player (metre-scale float32 friendly);
# the globe position is kept as double lon/lat and only used to sample real
# elevation/daymap data. The planet radius is the real 6.371e6 m.

const EARTH_R := 6371000.0
const REBUILD_DIST := 256.0
const DETAIL_AMP := 45.0
# Beijing 116.4 E / 39.9 N in radians; the Forbidden City origin.
const FORBIDDEN_LON := 2.0314
const FORBIDDEN_LAT := 0.6964
# Other real-world landmarks (radians); GLBs built by art/gen/build_landmarks.py.
const LANDMARKS := [
    {"name": "tiananmen", "lon": 2.0305, "lat": 0.6965, "label": "天安门广场",
     "glb": "res://assets/tiananmen.glb"},
    {"name": "yangtze", "lon": 1.9939, "lat": 0.5271, "label": "长江",
     "glb": "res://assets/yangtze.glb"},
    {"name": "yellow_river", "lon": 2.0054, "lat": 0.6126, "label": "黄河",
     "glb": "res://assets/yellow_river.glb"}
]

var director
var touch
var origin_lon := 1.90
var origin_lat := 0.60
var player_lon := 1.90
var player_lat := 0.60
var local_pos := Vector3.ZERO
var blocks: Node3D
var trees: MultiMeshInstance3D
var surface_player: CharacterBody3D
var surface_cam: Camera3D
var lut := []
var lut_w := 0
var lut_h := 0
var relief := 500.0
var daymap: Image
var rebuild_accum := 0.0
var first_person := false
var last_dir := Vector2(0, 1)
var view_yaw := 0.0
var view_pitch := 0.0
var terrain_mat: ShaderMaterial
var city: Node3D
var landmark_nodes := {}

func _ready() -> void:
    _load_data()
    blocks = Node3D.new()
    blocks.name = "Blocks"
    add_child(blocks)
    surface_player = CharacterBody3D.new()
    surface_player.name = "SurfacePlayer"
    add_child(surface_player)
    var hero_scene := load("res://assets/hero.glb") as PackedScene
    if hero_scene != null:
        var hero := hero_scene.instantiate()
        hero.name = "SurfaceHero"
        surface_player.add_child(hero)
    surface_cam = Camera3D.new()
    surface_cam.name = "SurfaceCamera"
    surface_cam.fov = 68.0
    surface_cam.far = 60000.0
    add_child(surface_cam)
    _make_terrain_material()
    rebuild()
    _sync_city()
    _sync_landmarks()

# Teleport the floating origin to a different real-world lon/lat and rebuild
# the clipmap, trees and landmarks around it.
func set_origin(lon: float, lat: float) -> void:
    origin_lon = lon
    origin_lat = lat
    player_lon = lon
    player_lat = lat
    local_pos = Vector3.ZERO
    if is_forbidden_city():
        # Stand on the ceremony square south of 太和殿 and face north along
        # the central axis; the raw origin (0,0) sits inside a hall terrace.
        local_pos = Vector3(0, 0, -240.0)
        last_dir = Vector2(0, -1)
    local_pos.y = height_at_local(local_pos.x, local_pos.z)
    surface_player.position = local_pos
    rebuild_accum = 0.0
    rebuild()
    _sync_city()
    _sync_landmarks()
    print("[WanderingBlade] surface origin=", lon, ",", lat)

func is_forbidden_city() -> bool:
    return absf(origin_lon - FORBIDDEN_LON) < 0.02 \
            and absf(origin_lat - FORBIDDEN_LAT) < 0.02

func _sync_city() -> void:
    var near: bool = is_forbidden_city()
    if near and city == null:
        city = Node3D.new()
        city.name = "ForbiddenCity"
        city.set_script(load("res://scripts/forbidden_city.gd"))
        add_child(city)
        city.call("build", altitude(origin_lon, origin_lat))
    elif city != null:
        city.visible = near

func _sync_landmarks() -> void:
    for lm in LANDMARKS:
        var near: bool = absf(origin_lon - float(lm["lon"])) < 0.01 \
                and absf(origin_lat - float(lm["lat"])) < 0.01
        var node: Node3D = landmark_nodes.get(lm["name"])
        if near and node == null:
            var packed := load(lm["glb"]) as PackedScene
            if packed != null:
                node = packed.instantiate()
                node.name = "Landmark_" + lm["name"]
                add_child(node)
                landmark_nodes[lm["name"]] = node
        if node != null:
            node.visible = near
            node.position = Vector3(0, altitude(origin_lon, origin_lat), 0)

func set_first_person(v: bool) -> void:
    first_person = v
    var hero := surface_player.get_node_or_null("SurfaceHero")
    if hero != null: hero.visible = not v
    print("[WanderingBlade] surface first_person=", v)

# Unbounded yaw/pitch: the camera may look straight up/down and keep rotating.
func rotate_view(dyaw: float, dpitch: float) -> void:
    view_yaw += dyaw
    view_pitch += dpitch

func _load_data() -> void:
    var f := FileAccess.open("res://assets/elevation_lut.json", FileAccess.READ)
    if f != null:
        var d = JSON.parse_string(f.get_as_text())
        if d != null:
            lut_w = int(d["width"])
            lut_h = int(d["height"])
            relief = float(d["relief_scale"])
            lut = d["data"]
    var tex := load("res://assets/planet_earth_daymap.jpg")
    if tex != null and tex is Texture2D:
        var img: Image = (tex as Texture2D).get_image()
        if img != null:
            daymap = img

func _lut_at(lon: float, lat: float) -> float:
    if lut.is_empty(): return 0.0
    var u: float = (lon + PI) / (2.0 * PI) * float(lut_w - 1)
    var v: float = (lat + PI / 2.0) / PI * float(lut_h - 1)
    var i0 := clampi(int(floor(u)), 0, lut_w - 2)
    var j0 := clampi(int(floor(v)), 0, lut_h - 2)
    var fu: float = u - float(i0)
    var fv: float = v - float(j0)
    var a: float = lerpf(float(lut[j0 * lut_w + i0]), float(lut[j0 * lut_w + i0 + 1]), fu)
    var b: float = lerpf(float(lut[(j0 + 1) * lut_w + i0]), float(lut[(j0 + 1) * lut_w + i0 + 1]), fu)
    return lerpf(a, b, fv)

func _lonlat_of(x: float, z: float) -> Vector2:
    var lon: float = origin_lon + x / (EARTH_R * cos(origin_lat))
    var lat: float = origin_lat + z / EARTH_R
    return Vector2(lon, lat)

func altitude(lon: float, lat: float) -> float:
    # Real metre-scale relief (LUT max ~0.87 -> Everest ~8848 m).
    var h: float = _lut_at(lon, lat) / 0.87 * 8848.0
    return maxf(0.0, h - 400.0)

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

# Multi-octave value-noise relief on the fixed lon/lat grid (so floating-origin
# recentring never shifts the terrain pattern), faded out with distance because
# coarse outer clipmap rings cannot sample short wavelengths without aliasing.
func fbm(x: float, z: float, amp: float) -> float:
    var ll := _lonlat_of(x, z)
    # Base wavelength ~400 m, down to ~48 m at the finest octave: short enough
    # to read as hills/gullies at eye height, still above the 10.7 m vertex
    # spacing of the centre clipmap (no aliasing).
    var u: float = ll.x * 16000.0
    var v: float = ll.y * 16000.0
    var n: float = 0.25 * (_noise2(u, v) - 0.5) \
            + 0.30 * (_noise2(u * 2.03, v * 2.03) - 0.5) \
            + 0.28 * (_noise2(u * 4.11, v * 4.11) - 0.5) \
            + 0.17 * (_noise2(u * 8.23, v * 8.23) - 0.5)
    var d: float = Vector2(x, z).length()
    # The palace needs level ground: flatten the central 350 m around the
    # Forbidden City origin and blend the relief back in by 650 m.
    var flat: float = 1.0
    if is_forbidden_city():
        flat = smoothstep(350.0, 650.0, d)
    return amp * n * 2.0 * (1.0 - smoothstep(400.0, 1400.0, d)) * flat

func curvature(x: float, z: float) -> float:
    return (x * x + z * z) / (2.0 * EARTH_R)

func height_at_local(x: float, z: float) -> float:
    var ll := _lonlat_of(x, z)
    return altitude(ll.x, ll.y) - curvature(x, z) + fbm(x, z, DETAIL_AMP)

func _day_color(lon: float, lat: float) -> Color:
    if daymap == null: return Color(0.3, 0.4, 0.3)
    var w := daymap.get_width()
    var h := daymap.get_height()
    var u: float = (lon + PI) / (2.0 * PI)
    var v: float = (lat + PI / 2.0) / PI
    var px := clampi(int(u * (w - 1)), 0, w - 1)
    var py := clampi(int((1.0 - v) * (h - 1)), 0, h - 1)
    return daymap.get_pixel(px, py)

# Layered terrain material (Unity Terrain / UE Landscape style): the real
# daymap is the albedo texture, slope and altitude blend rock/snow layers, and
# multi-octave noise adds colour micro-variation and normal detail. Vertex
# colours (one daymap pixel per ~16 m vertex) cannot resolve real terrain.
# Periodic value noise so the 32 m detail tile has no visible seam.
func _noise2p(x: float, y: float, period: int) -> float:
    var ix := floori(x)
    var iy := floori(y)
    var fx: float = x - float(ix)
    var fy: float = y - float(iy)
    fx = fx * fx * (3.0 - 2.0 * fx)
    fy = fy * fy * (3.0 - 2.0 * fy)
    return lerpf(lerpf(_hash2(wrapi(ix, 0, period), wrapi(iy, 0, period)),
                       _hash2(wrapi(ix + 1, 0, period), wrapi(iy, 0, period)), fx),
                 lerpf(_hash2(wrapi(ix, 0, period), wrapi(iy + 1, 0, period)),
                       _hash2(wrapi(ix + 1, 0, period), wrapi(iy + 1, 0, period)), fx), fy)

func _make_detail_texture() -> ImageTexture:
    var N := 256
    var img := Image.create(N, N, false, Image.FORMAT_RGBA8)
    for j in range(N):
        for i in range(N):
            var u: float = float(i) / float(N) * 16.0
            var v: float = float(j) / float(N) * 16.0
            var grain: float = 0.55 * _noise2p(u, v, 16) \
                    + 0.28 * _noise2p(u * 2.0, v * 2.0, 32) \
                    + 0.12 * _noise2p(u * 4.0, v * 4.0, 64) \
                    + 0.05 * _noise2p(u * 8.0, v * 8.0, 128)
            var speck: float = _noise2p(u * 16.0, v * 16.0, 256)
            img.set_pixel(i, j, Color(clampf(grain * 1.6, 0.0, 1.0), speck, 0.0, 1.0))
    # Mipmaps let the hardware average the tiling grain at grazing angles;
    # without them a manual distance fade shows up as a horizontal colour band.
    img.generate_mipmaps()
    return ImageTexture.create_from_image(img)

func _make_terrain_material() -> void:
    var sh := Shader.new()
    sh.code = """
shader_type spatial;
uniform sampler2D daymap : source_color, filter_linear, repeat_enable;
uniform sampler2D detail_tex : filter_linear, repeat_enable;
uniform float snow_line;
uniform float detail_strength;

varying vec2 v_uv;
varying vec3 v_world;
varying float v_alt;

float hash(vec2 p) { return fract(sin(dot(p, vec2(127.1, 311.7))) * 43758.5453); }
float vnoise(vec2 p) {
    vec2 i = floor(p);
    vec2 f = fract(p);
    f = f * f * (3.0 - 2.0 * f);
    return mix(mix(hash(i), hash(i + vec2(1.0, 0.0)), f.x),
               mix(hash(i + vec2(0.0, 1.0)), hash(i + vec2(1.0, 1.0)), f.x), f.y);
}
float fbm(vec2 p) {
    float s = 0.0;
    float a = 0.5;
    for (int i = 0; i < 4; i++) { s += a * vnoise(p); p *= 2.03; a *= 0.5; }
    return s;
}
void vertex() {
    v_uv = UV;
    v_world = (MODEL_MATRIX * vec4(VERTEX, 1.0)).xyz;
    v_alt = VERTEX.y;
}
void fragment() {
    // The 4096x2048 daymap is ~9.7 km per pixel at 1:1 scale, so a whole
    // local clipmap samples essentially ONE colour. All metre-scale detail
    // has to come from layered procedural noise, as in a UE Landscape material.
    vec3 base = texture(daymap, v_uv).rgb;
    vec2 p = v_world.xz;
    float macro = fbm(p * 0.0016);
    float meso = fbm(p * 0.018);
    float micro = vnoise(p * 0.22);
    // NORMAL is view-space; derive the world-space geometric normal from
    // screen derivatives so slope layers stay correct while turning.
    vec3 wn = normalize(cross(dFdx(v_world), dFdy(v_world)));
    if (wn.y < 0.0) wn = -wn;
    float slope = 1.0 - clamp(wn.y, 0.0, 1.0);
    // 32 m tiling detail texture (12.5 cm/texel): the metre-scale grass/soil
    // grain that a global daymap cannot carry. Fade it with view distance so
    // it never aliases into noise on the far clipmap rings.
    vec2 duv = p * 0.03125;
    vec3 dtex = texture(detail_tex, duv).rgb;
    float fade = 1.0 - smoothstep(600.0, 3000.0,
                                  length(p - CAMERA_POSITION_WORLD.xz));
    float grain = mix(0.80, dtex.r, fade);
    float speck = smoothstep(0.85, 0.98, dtex.g) * fade;
    float t = clamp((meso - 0.35) * 1.4 + (micro - 0.5) * 0.5
                    + (grain - 0.5) * 0.6 + 0.25, 0.0, 1.0);
    vec3 grass = base * (0.70 + 0.80 * t) * (0.75 + 0.50 * grain);
    vec3 soil = vec3(0.30, 0.24, 0.17) * (0.80 + 0.45 * macro)
                * (0.75 + 0.50 * grain);
    // Bare soil on steeper faces (slope-based layer), not just broad noise
    // bands that compress into horizontal stripes at grazing angles.
    float bare = clamp(smoothstep(0.06, 0.32, slope) * 0.65
                       + smoothstep(0.45, 0.85, 1.0 - t + (micro - 0.5) * 0.5) * 0.20,
                       0.0, 1.0);
    vec3 ground = mix(grass, soil, bare);
    ground = mix(ground, vec3(0.42, 0.39, 0.34) * (0.60 + 0.80 * grain), speck * 0.18);
    float rock = smoothstep(0.08, 0.32, slope + (meso - 0.5) * 0.25);
    vec3 rock_color = mix(vec3(0.26, 0.23, 0.20), vec3(0.50, 0.46, 0.40), macro * 1.5);
    vec3 albedo = mix(ground, rock_color, rock);
    float snow = smoothstep(snow_line, snow_line + 1400.0, v_alt + (macro - 0.5) * 900.0);
    albedo = mix(albedo, vec3(0.90, 0.93, 0.97) * (0.90 + 0.18 * micro),
                 snow * (1.0 - rock * 0.45));
    ALBEDO = albedo;
    ROUGHNESS = 0.93;
    METALLIC = 0.0;
    float e = 1.0;
    float nx = vnoise((p + vec2(e, 0.0)) * 0.12) - vnoise((p - vec2(e, 0.0)) * 0.12);
    float nz = vnoise((p + vec2(0.0, e)) * 0.12) - vnoise((p - vec2(0.0, e)) * 0.12);
    vec3 wnoise = vec3(-nx, 0.0, -nz) * detail_strength * 6.0;
    NORMAL = normalize(NORMAL + (INV_VIEW_MATRIX * vec4(wnoise, 0.0)).xyz);
}
"""
    terrain_mat = ShaderMaterial.new()
    terrain_mat.shader = sh
    terrain_mat.set_shader_parameter("daymap", load("res://assets/planet_earth_daymap.jpg"))
    terrain_mat.set_shader_parameter("detail_tex", _make_detail_texture())
    terrain_mat.set_shader_parameter("snow_line", 4200.0)
    terrain_mat.set_shader_parameter("detail_strength", 0.45)

func _make_block(cx: float, cz: float, size: float, seg: int, detail: float) -> void:
    var st := SurfaceTool.new()
    st.begin(Mesh.PRIMITIVE_TRIANGLES)
    var step: float = size / float(seg)
    var verts := []
    var uvs := []
    for j in range(seg + 1):
        var row := []
        var urow := []
        for i in range(seg + 1):
            var x: float = cx - size / 2.0 + float(i) * step
            var z: float = cz - size / 2.0 + float(j) * step
            var ll := _lonlat_of(x, z)
            var y: float = altitude(ll.x, ll.y) - curvature(x, z) + fbm(x, z, detail)
            row.append(Vector3(x, y, z))
            # glTF/daymap equirect convention: v=0 at the north pole.
            urow.append(Vector2((ll.x + PI) / (2.0 * PI),
                                1.0 - (ll.y + PI * 0.5) / PI))
        verts.append(row)
        uvs.append(urow)
    for j in range(seg):
        for i in range(seg):
            var a: Vector3 = verts[j][i]
            var b: Vector3 = verts[j][i + 1]
            var c: Vector3 = verts[j + 1][i + 1]
            var d: Vector3 = verts[j + 1][i]
            st.set_uv(uvs[j][i]); st.add_vertex(a)
            st.set_uv(uvs[j][i + 1]); st.add_vertex(b)
            st.set_uv(uvs[j + 1][i + 1]); st.add_vertex(c)
            st.set_uv(uvs[j][i]); st.add_vertex(a)
            st.set_uv(uvs[j + 1][i + 1]); st.add_vertex(c)
            st.set_uv(uvs[j + 1][i]); st.add_vertex(d)
    st.generate_normals()
    var mi := MeshInstance3D.new()
    mi.mesh = st.commit()
    mi.material_override = terrain_mat
    blocks.add_child(mi)

func _tree_mesh() -> ArrayMesh:
    var st := SurfaceTool.new()
    st.begin(Mesh.PRIMITIVE_TRIANGLES)
    var h := 20.0
    var w := 4.0
    for q in range(4):
        var a0: float = 2.0 * PI * float(q) / 4.0
        var a1: float = 2.0 * PI * float(q + 1) / 4.0
        var p0 := Vector3(cos(a0) * w, 0.0, sin(a0) * w)
        var p1 := Vector3(cos(a1) * w, 0.0, sin(a1) * w)
        var top := Vector3(0.0, h, 0.0)
        st.add_vertex(p0); st.add_vertex(p1); st.add_vertex(top)
    st.generate_normals()
    return st.commit()

func _build_trees() -> void:
    var mm := MultiMesh.new()
    mm.transform_format = MultiMesh.TRANSFORM_3D
    mm.mesh = _tree_mesh()
    var xs := []
    var zs := []
    var n := 0
    for j in range(-12, 13):
        for i in range(-12, 13):
            var hash: float = fmod(float((i + 32) * 73 + (j + 32) * 151), 97.0) / 97.0
            if hash > 0.42: continue
            var x: float = float(i) * 48.0 + (hash - 0.5) * 30.0
            var z: float = float(j) * 48.0 + (fmod(hash * 7.0, 1.0) - 0.5) * 30.0
            # The palace precinct is paved, not forested: a 20 m tree right at
            # the camera would fill half the screen with a dark green cone.
            if is_forbidden_city() and absf(x) < 500.0 and absf(z) < 600.0:
                continue
            var ll := _lonlat_of(x, z)
            var col := _day_color(ll.x, ll.y)
            if not (col.g > col.r * 1.12 and col.g > col.b * 1.05): continue
            xs.append(x); zs.append(z); n += 1
    mm.instance_count = n
    for k in range(n):
        var x: float = xs[k]
        var z: float = zs[k]
        var t := Transform3D(Basis.IDENTITY, Vector3(x, height_at_local(x, z), z))
        mm.set_instance_transform(k, t)
    trees = MultiMeshInstance3D.new()
    trees.name = "Trees"
    trees.multimesh = mm
    var mat := StandardMaterial3D.new()
    mat.albedo_color = Color(0.10, 0.30, 0.14)
    mat.roughness = 0.9
    trees.material_override = mat
    add_child(trees)

func rebuild() -> void:
    for c in blocks.get_children():
        c.queue_free()
    # 3-level clipmap: centre 512 m blocks (~10.7 m/vertex), then 2 km, then
    # 8 km. Every level uses the SAME height function; fbm() fades its short
    # wavelengths by distance, so the rings join without seams or aliasing.
    for j in range(-1, 1):
        for i in range(-1, 1):
            _make_block(float(i) * 512.0 + 256.0, float(j) * 512.0 + 256.0, 512.0, 48, DETAIL_AMP)
    for j in range(-2, 2):
        for i in range(-2, 2):
            if absi(i) <= 1 and absi(j) <= 1: continue
            _make_block(float(i) * 2048.0, float(j) * 2048.0, 2048.0, 20, DETAIL_AMP)
    for j in range(-2, 2):
        for i in range(-2, 2):
            _make_block(float(i) * 8192.0, float(j) * 8192.0, 8192.0, 8, DETAIL_AMP)
    _build_trees_again()

func _build_trees_again() -> void:
    if trees != null:
        trees.queue_free()
        trees = null
    _build_trees()

func _process(delta: float) -> void:
    if not visible: return
    var dir := Vector2.ZERO
    if Input.is_key_pressed(KEY_W): dir.y += 1
    if Input.is_key_pressed(KEY_S): dir.y -= 1
    if Input.is_key_pressed(KEY_A): dir.x -= 1
    if Input.is_key_pressed(KEY_D): dir.x += 1
    if touch != null:
        dir += Vector2(touch.joystick.x, -touch.joystick.y)
    if dir.length() > 1.0: dir = dir.normalized()
    var speed := 12.0
    if Input.is_key_pressed(KEY_SHIFT) or (touch != null and touch.sprint_held):
        speed = 30.0
    local_pos.x += dir.x * speed * delta
    local_pos.z -= dir.y * speed * delta
    local_pos.y = height_at_local(local_pos.x, local_pos.z)
    surface_player.position = local_pos
    # Double-precision globe position, advanced from local movement.
    player_lon = origin_lon + local_pos.x / (EARTH_R * cos(origin_lat))
    player_lat = origin_lat + local_pos.z / EARTH_R
    # Only HORIZONTAL travel triggers recentring - altitude (up to 8848 m)
    # must never be mistaken for player movement.
    rebuild_accum = Vector2(local_pos.x, local_pos.z).length()
    if rebuild_accum > REBUILD_DIST:
        # Floating origin: recentre everything on the player.
        origin_lon = player_lon
        origin_lat = player_lat
        local_pos = Vector3.ZERO
        local_pos.y = height_at_local(0.0, 0.0)
        rebuild_accum = 0.0
        rebuild()
    if first_person:
        var eye := local_pos + Vector3(0, 1.7, 0)
        var fwd := Vector3(sin(view_yaw) * cos(view_pitch), sin(view_pitch),
                           -cos(view_yaw) * cos(view_pitch)).normalized()
        var fp_up := Vector3(0, 1, 0)
        if absf(fwd.dot(fp_up)) > 0.98:
            fp_up = Vector3(0, 0, 1)
        surface_cam.global_position = eye
        surface_cam.look_at(eye + fwd * 100.0, fp_up)
    else:
        var d := 26.0
        var off := Vector3(sin(view_yaw) * cos(view_pitch) * d,
                           sin(view_pitch) * d,
                           cos(view_yaw) * cos(view_pitch) * d)
        var cam_pos := local_pos + off
        # Never let the camera go below the local terrain, no matter the pitch.
        var ground: float = height_at_local(cam_pos.x, cam_pos.z)
        cam_pos.y = maxf(cam_pos.y, ground + 2.0)
        var to_player: Vector3 = (local_pos + Vector3(0, 1.7, 0) - cam_pos).normalized()
        var up := Vector3(0, 1, 0)
        if absf(to_player.dot(up)) > 0.98:
            up = Vector3(0, 0, 1)
        surface_cam.global_position = cam_pos
        surface_cam.look_at(local_pos + Vector3(0, 1.7, 0), up)
