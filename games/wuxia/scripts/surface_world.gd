extends Node3D

# True 1:1 Earth surface mode: floating origin + local clipmap terrain.
# All RENDER coordinates are local to the player (metre-scale float32 friendly);
# the globe position is kept as double lon/lat and only used to sample real
# elevation/daymap data. The planet radius is the real 6.371e6 m.

const EARTH_R := 6371000.0
const REBUILD_DIST := 256.0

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
    rebuild()

func set_first_person(v: bool) -> void:
    first_person = v
    var hero := surface_player.get_node_or_null("SurfaceHero")
    if hero != null: hero.visible = not v
    print("[WanderingBlade] surface first_person=", v)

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

func fbm(x: float, z: float, amp: float) -> float:
    return amp * (sin(x * 0.021) * cos(z * 0.017)
                 + 0.45 * sin(x * 0.073 + z * 0.041)
                 + 0.2 * cos(x * 0.19 - z * 0.13))

func curvature(x: float, z: float) -> float:
    return (x * x + z * z) / (2.0 * EARTH_R)

func height_at_local(x: float, z: float) -> float:
    var ll := _lonlat_of(x, z)
    return altitude(ll.x, ll.y) - curvature(x, z) + fbm(x, z, 6.0)

func _day_color(lon: float, lat: float) -> Color:
    if daymap == null: return Color(0.3, 0.4, 0.3)
    var w := daymap.get_width()
    var h := daymap.get_height()
    var u: float = (lon + PI) / (2.0 * PI)
    var v: float = (lat + PI / 2.0) / PI
    var px := clampi(int(u * (w - 1)), 0, w - 1)
    var py := clampi(int((1.0 - v) * (h - 1)), 0, h - 1)
    return daymap.get_pixel(px, py)

func _make_block(cx: float, cz: float, size: float, seg: int, detail: float) -> void:
    var st := SurfaceTool.new()
    st.begin(Mesh.PRIMITIVE_TRIANGLES)
    var step: float = size / float(seg)
    var verts := []
    var cols := []
    for j in range(seg + 1):
        var row := []
        var crow := []
        for i in range(seg + 1):
            var x: float = cx - size / 2.0 + float(i) * step
            var z: float = cz - size / 2.0 + float(j) * step
            var ll := _lonlat_of(x, z)
            var y: float = altitude(ll.x, ll.y) - curvature(x, z) + fbm(x, z, detail)
            row.append(Vector3(x, y, z))
            # Daymap pixels are sRGB; vertex colours are linear, otherwise the
            # 1.6-energy sun washes the terrain out to a pale white-green.
            crow.append(_day_color(ll.x, ll.y).srgb_to_linear())
        verts.append(row)
        cols.append(crow)
    for j in range(seg):
        for i in range(seg):
            var a: Vector3 = verts[j][i]
            var b: Vector3 = verts[j][i + 1]
            var c: Vector3 = verts[j + 1][i + 1]
            var d: Vector3 = verts[j + 1][i]
            var ca: Color = cols[j][i]
            var cb: Color = cols[j][i + 1]
            var cc: Color = cols[j + 1][i + 1]
            var cd: Color = cols[j + 1][i]
            st.set_color(ca); st.add_vertex(a)
            st.set_color(cb); st.add_vertex(b)
            st.set_color(cc); st.add_vertex(c)
            st.set_color(ca); st.add_vertex(a)
            st.set_color(cc); st.add_vertex(c)
            st.set_color(cd); st.add_vertex(d)
    st.generate_normals()
    var mi := MeshInstance3D.new()
    mi.mesh = st.commit()
    var mat := StandardMaterial3D.new()
    mat.vertex_color_use_as_albedo = true
    mat.roughness = 0.92
    mi.material_override = mat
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
    # 3-level clipmap: centre 512 m blocks (8 m/vertex), then 2 km, then 8 km.
    for j in range(-1, 1):
        for i in range(-1, 1):
            _make_block(float(i) * 512.0 + 256.0, float(j) * 512.0 + 256.0, 512.0, 32, 6.0)
    for j in range(-2, 2):
        for i in range(-2, 2):
            if absi(i) <= 1 and absi(j) <= 1: continue
            _make_block(float(i) * 2048.0, float(j) * 2048.0, 2048.0, 16, 2.0)
    for j in range(-2, 2):
        for i in range(-2, 2):
            _make_block(float(i) * 8192.0, float(j) * 8192.0, 8192.0, 8, 0.0)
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
    if dir.length() > 0.05:
        last_dir = dir.normalized()
    if first_person:
        var eye := local_pos + Vector3(0, 1.7, 0)
        var fwd := Vector3(last_dir.x, 0, -last_dir.y).normalized()
        surface_cam.global_position = eye
        surface_cam.look_at(eye + fwd * 100.0, Vector3(0, 1, 0))
    else:
        surface_cam.global_position = local_pos + Vector3(0, 22, 16)
        surface_cam.look_at(local_pos + Vector3(0, 2, 0), Vector3(0, 1, 0))
