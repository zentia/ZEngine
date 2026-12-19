extends Node3D

# Port of projects/WanderingBlade/Scripts/BladeDirector.ts rules:
# Hard beats Soft, Soft beats Odd, Odd beats Hard (x1.5 / x0.65),
# three chapters of stone wardens. Godot owns the loop and scene graph.
# Open-world layer mirrors native/WanderingBlade.cpp TerrainH / regions.

const STANCES := ["Hard", "Soft", "Odd"]
# Godot Z = -Blender Y. Region outposts spread across the 320x320 world.
const WARDEN_POSITIONS := [
    Vector3(-12, 0, 4), Vector3(10, 0, -8), Vector3(0, 0, -62),
    Vector3(60, 0, -8), Vector3(-70, 0, 20), Vector3(0, 0, 68)
]
const REGIONS := {
    "MOUNTAIN GATE": Vector2(0, 0), "SNOW RIDGE": Vector2(0, 90),
    "BAMBOO SEA": Vector2(85, 10), "ANCIENT PAGODA": Vector2(-95, -25),
    "RIVER FORD": Vector2(0, -95), "VILLAGE": Vector2(40, -40)
}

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

func _ready() -> void:
    _build_world()
    print("WUXIA_DIRECTOR_READY chapter=", chapter, " wardens=", wardens.size(),
          " world=", get_node_or_null("World") != null)

func _count_nodes(n: Node) -> int:
    var total := 1
    for c in n.get_children():
        total += _count_nodes(c)
    return total

# Same height function as art/gen/build_world.py (Blender X,Y = Godot X,-Z).
func terrain_height(x: float, y: float) -> float:
    var r := sqrt(x * x + y * y)
    var flat: float = clampf((r - 22.0) / 28.0, 0.0, 1.0)
    var h: float = (1.7 * sin(x * 0.035) * cos(y * 0.031)
                    + 3.1 * sin((x + y) * 0.014)
                    + 1.2 * cos(x * 0.09 + y * 0.07)) * flat
    h += maxf(0.0, y - 58.0) * 0.27
    h += maxf(0.0, -x - 72.0) * 0.10
    h -= 3.0 * exp(-pow(y + 95.0, 2) / 900.0)
    var d1: float = pow((x - 62.0) / 34.0, 2) + pow((y + 66.0) / 26.0, 2)
    var d2: float = pow((x + 112.0) / 30.0, 2) + pow((y - 58.0) / 23.0, 2)
    var d3: float = pow((x - 12.0) / 17.0, 2) + pow((y - 28.0) / 13.0, 2)
    h -= 7.0 * exp(-d1 * 2.0) + 7.0 * exp(-d2 * 2.0) + 5.0 * exp(-d3 * 2.0)
    var cy: float = -96.0 + 16.0 * sin(x * 0.020)
    h -= 4.0 * exp(-pow(y - cy, 2) / 160.0)
    return h

func region_at(p: Vector3) -> String:
    var x := p.x
    var y := -p.z
    if y > 58.0: return "SNOW RIDGE"
    if x > 58.0: return "BAMBOO SEA"
    if x < -58.0 and y > -55.0: return "ANCIENT PAGODA"
    if y < -58.0: return "RIVER FORD"
    return "MOUNTAIN GATE"

func _build_world() -> void:
    var sky := WorldEnvironment.new()
    var env := Environment.new()
    env.background_mode = Environment.BG_COLOR
    env.background_color = Color(0.53, 0.81, 0.98)
    env.ambient_light_source = Environment.AMBIENT_SOURCE_COLOR
    env.ambient_light_color = Color(0.45, 0.46, 0.50)
    env.fog_enabled = true
    env.fog_light_color = Color(0.62, 0.74, 0.82)
    env.fog_density = 0.0
    env.fog_depth_begin = 70.0
    env.fog_depth_end = 250.0
    sky.environment = env
    add_child(sky)

    var sun := DirectionalLight3D.new()
    sun.rotation_degrees = Vector3(-45, 30, 0)
    sun.light_energy = 1.4
    add_child(sun)

    var world := (load("res://assets/world.glb") as PackedScene).instantiate()
    world.name = "World"
    add_child(world)

    player = CharacterBody3D.new()
    player.set_script(load("res://scripts/player.gd"))
    player.position = Vector3(0, 0, -2)
    player.director = self
    add_child(player)
    var hero := (load("res://assets/hero.glb") as PackedScene).instantiate()
    player.add_child(hero)

    var warden_scene := load("res://assets/warden.glb") as PackedScene
    for i in range(WARDEN_POSITIONS.size()):
        var w := Node3D.new()
        w.set_script(load("res://scripts/warden.gd"))
        w.name = "Blade_Dummy_%d" % (i + 1)
        w.position = WARDEN_POSITIONS[i]
        w.position.y = terrain_height(w.position.x, -w.position.z) + 0.05
        w.stance = STANCES[i % 3]
        w.active = i < 3
        w.visible = w.active
        w.add_child(warden_scene.instantiate())
        add_child(w)
        wardens.append(w)

    var rig := Node3D.new()
    rig.set_script(load("res://scripts/camera_rig.gd"))
    rig.target = player
    var cam := Camera3D.new()
    cam.current = true
    cam.fov = 68.0
    cam.far = 800.0
    rig.add_child(cam)
    add_child(rig)

    hud = CanvasLayer.new()
    hud.set_script(load("res://scripts/hud.gd"))
    add_child(hud)

    var touch := Control.new()
    touch.set_script(load("res://scripts/touch_controls.gd"))
    touch.director = self
    hud.add_child(touch)
    player.touch = touch

    var meshes := 0
    for n in world.find_children("*", "MeshInstance3D", true, false):
        meshes += 1
    print("WUXIA_ASSETS world_meshes=", meshes,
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
    strike_cooldown = max(0.0, strike_cooldown - delta)
    qi = min(max_qi, qi + delta * 3.0)
    var active_positions := []
    var nearest := -1.0
    for w in wardens:
        if not w.active: continue
        active_positions.append(w.position)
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
        hud.set_status("WANDERING BLADE  ·  CHAPTER %d" % chapter,
                       "HP %d/%d   QI %d/%d   TECHNIQUE %s   KILLS %d" %
                       [max(0, hp), max_hp, int(qi), int(max_qi), technique, kills],
                       region_at(player.position), player.position, nearest,
                       active_positions)
