extends Node3D

# Spherical wuxia world: walk on an Earth-like globe (render scale 1:1000).
# Rules still ported from projects/WanderingBlade/Scripts/BladeDirector.ts.

const STANCES := ["Hard", "Soft", "Odd"]
const PLANET_RADIUS := 6371.0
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
var orbit_view := false
var orbit_zoom := 2.6
var orbit_lon := 1.90
var orbit_lat := 0.60
var orbit_spin := false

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
    if world_env != null:
        # Distance fog would otherwise wash out the whole globe from space.
        world_env.fog_enabled = not orbit_view
        world_env.sky = sky_space if orbit_view else sky_ground
        if orbit_view:
            world_env.ambient_light_source = Environment.AMBIENT_SOURCE_COLOR
            world_env.ambient_light_color = Color(0.30, 0.33, 0.38)
        else:
            world_env.ambient_light_source = Environment.AMBIENT_SOURCE_SKY
    print("[WanderingBlade] orbit view=", orbit_view)

func zoom_orbit(delta: float) -> void:
    # Multiplicative (exponential) zoom: one step is a constant ratio at any
    # scale. The lower bound keeps the orbit camera OUTSIDE every shell (largest
    # atmosphere shell is R+700) and far enough that the 4K global daymap has
    # useful resolution: 1.25 radii is ~1590 m above sea level. Camera far
    # grows with the zoom (see camera_rig.gd).
    orbit_zoom = clampf(orbit_zoom * exp(delta), 1.25, 100000.0)

func rotate_orbit(dlon: float, dlat: float) -> void:
    orbit_lon = fmod(orbit_lon + dlon + PI, 2.0 * PI) - PI
    orbit_lat = clampf(orbit_lat + dlat, -1.45, 1.45)

func toggle_spin() -> void:
    orbit_spin = not orbit_spin
    print("[WanderingBlade] orbit spin=", orbit_spin)

func toggle_surface() -> void:
    surface_mode = not surface_mode
    if camera_rig != null:
        var orbit_cam := camera_rig.get_child(0) as Camera3D
        if orbit_cam != null: orbit_cam.current = not surface_mode
    if surface_world != null:
        surface_world.visible = surface_mode
        var sc := surface_world.get_node_or_null("SurfaceCamera") as Camera3D
        if sc != null: sc.current = surface_mode
    for n in ["Planet", "GeoDetails", "Clouds", "Atmosphere"]:
        var node := get_node_or_null(n)
        if node != null: node.visible = not surface_mode
    if player != null: player.visible = not surface_mode
    for w in wardens:
        w.visible = (not surface_mode) and w.active
    if world_env != null:
        world_env.sky = sky_ground
        world_env.fog_enabled = not surface_mode
    orbit_view = false
    print("[WanderingBlade] surface mode=", surface_mode)

func _input(event: InputEvent) -> void:
    if event is InputEventKey and event.pressed and event.keycode == KEY_O:
        toggle_orbit()
    elif event is InputEventKey and event.pressed and orbit_view:
        if event.keycode == KEY_LEFT: rotate_orbit(-0.12, 0.0)
        elif event.keycode == KEY_RIGHT: rotate_orbit(0.12, 0.0)
        elif event.keycode == KEY_UP: rotate_orbit(0.0, 0.10)
        elif event.keycode == KEY_DOWN: rotate_orbit(0.0, -0.10)
        elif event.keycode == KEY_R: toggle_spin()
    elif event is InputEventMouseButton and event.pressed and orbit_view:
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
    sun.rotation_degrees = Vector3(-45, 30, 0)
    sun.light_energy = 1.4
    add_child(sun)

    var planet := (load("res://assets/planet.glb") as PackedScene).instantiate()
    planet.name = "Planet"
    add_child(planet)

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
    cmat.shading_mode = BaseMaterial3D.SHADING_MODE_UNSHADED
    cmat.cull_mode = BaseMaterial3D.CULL_BACK
    cmat.depth_draw_mode = BaseMaterial3D.DEPTH_DRAW_DISABLED
    cmat.albedo_color = Color(1, 1, 1, 0.45)
    clouds.material_override = cmat
    add_child(clouds)
    cloud_shell = clouds

    # Atmosphere: three fading additive shells (inner bright cyan -> outer deep
    # blue) instead of one hard-edged film; day-side modulation via sun_dir.
    var atmo := Node3D.new()
    atmo.name = "Atmosphere"
    var ash := Shader.new()
    ash.code = """
shader_type spatial;
render_mode cull_front, unshaded, blend_add, depth_draw_never;
uniform vec3 sun_dir;
uniform float layer_alpha;
uniform vec3 layer_color;
void fragment() {
    float rim = pow(1.0 - abs(dot(normalize(NORMAL), normalize(VIEW))), 5.0);
    float sun = clamp(dot(normalize(NORMAL), normalize(sun_dir)) * 0.5 + 0.5, 0.12, 1.0);
    ALBEDO = layer_color;
    ALPHA = rim * layer_alpha * sun;
}
"""
    var layers := [
        [120.0, 0.42, Vector3(0.35, 0.65, 1.00)],
        [320.0, 0.22, Vector3(0.22, 0.48, 0.95)],
        [700.0, 0.10, Vector3(0.14, 0.32, 0.75)]
    ]
    for L in layers:
        var shell := MeshInstance3D.new()
        var sm := SphereMesh.new()
        sm.radius = PLANET_RADIUS + float(L[0])
        sm.height = sm.radius * 2.0
        sm.radial_segments = 64
        sm.rings = 32
        shell.mesh = sm
        var asm := ShaderMaterial.new()
        asm.shader = ash
        asm.set_shader_parameter("sun_dir", Vector3(0.45, 0.55, 0.70))
        asm.set_shader_parameter("layer_alpha", float(L[1]))
        asm.set_shader_parameter("layer_color", L[2])
        shell.material_override = asm
        atmo.add_child(shell)
    add_child(atmo)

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

    var meshes := 0
    for n in planet.find_children("*", "MeshInstance3D", true, false):
        meshes += 1
    print("WUXIA_ASSETS planet_meshes=", meshes,
          " hero_nodes=", _count_nodes(hero),
          " warden_nodes=", _count_nodes(wardens[0]))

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

func _process(delta: float) -> void:
    if cloud_shell != null:
        cloud_shell.rotate_y(delta * 0.0006)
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
        hud.set_status("WANDERING BLADE  ·  CHAPTER %d%s" %
                       [chapter, ("  ·  ORBIT" + ("  ·  SPIN" if orbit_spin else "")) if orbit_view else ""],
                       "HP %d/%d   QI %d/%d   TECHNIQUE %s   KILLS %d" %
                       [max(0, hp), max_hp, int(qi), int(max_qi), technique, kills],
                        region_at(player.position), ll, nearest, active_positions, orbit_zoom)
