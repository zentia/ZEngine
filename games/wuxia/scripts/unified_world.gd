extends Node3D

# Phase 1 of the unified-scale world: ONE geometry set, continuous zoom from
# space (1e7 m) down to eye height (2 m). The render origin follows the camera:
# every vertex is (global point - camera global) computed in double precision
# before becoming a float32 Vector3, so there are no 6.371e6 m world coords.
# LOD levels are spherical clipmap rings that grow with the camera distance.

const EARTH_R := 6371000.0
const MIN_DIST := 2.0
const MAX_DIST := 2.0e7

var director
var touch
var cam: Camera3D
var blocks: Node3D
var cam_dist := 1.0e7
var origin_lon := 1.90
var origin_lat := 0.60
var view_yaw := 0.0
var view_pitch := -0.35
var lut := []
var lut_w := 0
var lut_h := 0
var daymap: Image
var rebuild_accum := 0.0
var lod_levels := []

func _ready() -> void:
    _load_data()
    blocks = Node3D.new()
    blocks.name = "UnifiedBlocks"
    add_child(blocks)
    cam = Camera3D.new()
    cam.name = "UnifiedCamera"
    cam.fov = 68.0
    add_child(cam)
    # LOD rings: block size (m) grows geometrically with distance.
    lod_levels = [512.0, 2048.0, 8192.0, 32768.0, 131072.0, 524288.0,
                  2097152.0, 8388608.0]
    rebuild()

func _load_data() -> void:
    var f := FileAccess.open("res://assets/elevation_lut.json", FileAccess.READ)
    if f != null:
        var d = JSON.parse_string(f.get_as_text())
        if d != null:
            lut_w = int(d["width"]); lut_h = int(d["height"]); lut = d["data"]
    var tex := load("res://assets/planet_earth_daymap.jpg")
    if tex != null and tex is Texture2D:
        daymap = (tex as Texture2D).get_image()

func _lut(lon: float, lat: float) -> float:
    if lut.is_empty(): return 0.0
    var u: float = (lon + PI) / (2.0 * PI) * float(lut_w - 1)
    var v: float = (lat + PI / 2.0) / PI * float(lut_h - 1)
    var i0 := clampi(int(floor(u)), 0, lut_w - 2)
    var j0 := clampi(int(floor(v)), 0, lut_h - 2)
    return float(lut[j0 * lut_w + i0])

func altitude(lon: float, lat: float) -> float:
    return maxf(0.0, _lut(lon, lat) / 0.87 * 8848.0 - 400.0)

func _day(lon: float, lat: float) -> Color:
    if daymap == null: return Color(0.3, 0.4, 0.3)
    var w := daymap.get_width(); var h := daymap.get_height()
    var u: float = (lon + PI) / (2.0 * PI)
    var v: float = (lat + PI / 2.0) / PI
    var px := clampi(int(u * (w - 1)), 0, w - 1)
    var py := clampi(int((1.0 - v) * (h - 1)), 0, h - 1)
    return daymap.get_pixel(px, py)

func camera_global() -> Array:
    # Camera sits above the origin along the radial direction at (EARTH_R + cam_dist).
    var lat: float = origin_lat
    var lon: float = origin_lon
    var d := Vector3(cos(lat) * cos(lon), sin(lat), -cos(lat) * sin(lon))
    var gx: float = d.x * (EARTH_R + cam_dist)
    var gy: float = d.y * (EARTH_R + cam_dist)
    var gz: float = d.z * (EARTH_R + cam_dist)
    return [gx, gy, gz]
    # Godot axes: X east, Y up, Z north-ish; d above is already in Godot frame.

func _local(lon: float, lat: float, cg: Array) -> Vector3:
    var r: float = EARTH_R + altitude(lon, lat)
    # Godot frame matching main.sphere_pos: (cos lat cos lon, sin lat, -cos lat sin lon).
    var gx: float = r * cos(lat) * cos(lon)
    var gy: float = r * sin(lat)
    var gz: float = -r * cos(lat) * sin(lon)
    return Vector3(gx - float(cg[0]), gy - float(cg[1]), gz - float(cg[2]))

func _make_block(cg: Array, cx: float, cz: float, size: float, seg: int) -> void:
    # cx/cz are angular offsets from the origin; convert to lon/lat corners.
    var st := SurfaceTool.new()
    st.begin(Mesh.PRIMITIVE_TRIANGLES)
    var verts := []; var cols := []
    for j in range(seg + 1):
        var row := []; var crow := []
        for i in range(seg + 1):
            var dlon: float = (cx + (float(i) / float(seg) - 0.5) * size) / (EARTH_R * cos(origin_lat))
            var dlat: float = (cz + (float(j) / float(seg) - 0.5) * size) / EARTH_R
            var lon: float = origin_lon + dlon
            var lat: float = origin_lat + dlat
            row.append(_local(lon, lat, cg))
            crow.append(_day(lon, lat))
        verts.append(row); cols.append(crow)
    for j in range(seg):
        for i in range(seg):
            st.set_color(cols[j][i]); st.add_vertex(verts[j][i])
            st.set_color(cols[j+1][i+1]); st.add_vertex(verts[j+1][i+1])
            st.set_color(cols[j][i+1]); st.add_vertex(verts[j][i+1])
            st.set_color(cols[j][i]); st.add_vertex(verts[j][i])
            st.set_color(cols[j+1][i]); st.add_vertex(verts[j+1][i])
            st.set_color(cols[j+1][i+1]); st.add_vertex(verts[j+1][i+1])
    st.generate_normals()
    var mi := MeshInstance3D.new()
    mi.mesh = st.commit()
    var mat := StandardMaterial3D.new()
    mat.vertex_color_use_as_albedo = true
    mat.roughness = 0.92
    mi.material_override = mat
    blocks.add_child(mi)

func rebuild() -> void:
    for c in blocks.get_children():
        c.queue_free()
    var cg := camera_global()
    # Pick a base block size proportional to the camera distance, then add
    # coarser rings around it. This is the continuous LOD pyramid.
    var base: float = clampf(cam_dist * 0.35, 256.0, 8.0e6)
    var sizes := [base, base * 4.0, base * 16.0]
    for si in range(sizes.size()):
        var s: float = sizes[si]
        for j in range(-1, 1):
            for i in range(-1, 1):
                _make_block(cg, float(i) * s, float(j) * s, s, 16 if si == 0 else 8)
    # Camera at local origin, looking at the ground below (towards -Y of the
    # radial frame): orient by yaw/pitch, unbounded.
    var fwd := Vector3(sin(view_yaw) * cos(view_pitch), sin(view_pitch),
                       -cos(view_yaw) * cos(view_pitch)).normalized()
    # Point the camera at the origin radial direction (towards the planet).
    var cgv := Vector3(float(cg[0]), float(cg[1]), float(cg[2]))
    var to_ground := -cgv.normalized()
    var up := Vector3(0, 1, 0)
    if absf(to_ground.dot(up)) > 0.98:
        up = Vector3(0, 0, 1)
    cam.position = Vector3.ZERO
    cam.far = maxf(1.0e8, cam_dist * 8.0)
    cam.near = maxf(0.05, cam_dist * 0.00002)
    cam.look_at(to_ground * 1000.0, up)

func zoom(delta: float) -> void:
    cam_dist = clampf(cam_dist * exp(delta), MIN_DIST, MAX_DIST)
    rebuild()

func rotate_view(dyaw: float, dpitch: float) -> void:
    view_yaw += dyaw
    view_pitch += dpitch

func _process(delta: float) -> void:
    if not visible: return
    if Input.is_key_pressed(KEY_W): zoom(-0.6 * delta * 5.0)
    if Input.is_key_pressed(KEY_S): zoom(0.6 * delta * 5.0)
    if touch != null and touch.joystick.length() > 0.1:
        zoom(-touch.joystick.y * delta * 3.0)
