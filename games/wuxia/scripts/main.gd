extends Node3D

# Port of projects/WanderingBlade/Scripts/BladeDirector.ts rules:
# Hard beats Soft, Soft beats Odd, Odd beats Hard (x1.5 / x0.65),
# three chapters of stone wardens. Godot owns the loop and scene graph.

const STANCES := ["Hard", "Soft", "Odd"]
const WARDEN_POSITIONS := [
    Vector3(-4, 0, 3), Vector3(0, 0, 5), Vector3(4, 0, 3),
    Vector3(-4, 0, 8), Vector3(0, 0, 10), Vector3(4, 0, 8)
]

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
          " courtyard=", get_node_or_null("Courtyard") != null)

func _count_nodes(n: Node) -> int:
    var total := 1
    for c in n.get_children():
        total += _count_nodes(c)
    return total

func _build_world() -> void:
    var sky := WorldEnvironment.new()
    var env := Environment.new()
    env.background_mode = Environment.BG_COLOR
    env.background_color = Color(0.53, 0.81, 0.98)
    env.ambient_light_source = Environment.AMBIENT_SOURCE_COLOR
    env.ambient_light_color = Color(0.45, 0.46, 0.50)
    sky.environment = env
    add_child(sky)

    var sun := DirectionalLight3D.new()
    sun.rotation_degrees = Vector3(-45, 30, 0)
    sun.light_energy = 1.4
    add_child(sun)

    var courtyard := (load("res://assets/courtyard.glb") as PackedScene).instantiate()
    courtyard.name = "Courtyard"
    add_child(courtyard)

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
    rig.add_child(cam)
    add_child(rig)

    hud = CanvasLayer.new()
    hud.set_script(load("res://scripts/hud.gd"))
    add_child(hud)

    var meshes := 0
    for n in courtyard.find_children("*", "MeshInstance3D", true, false):
        meshes += 1
    print("WUXIA_ASSETS courtyard_meshes=", meshes,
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
    for w in wardens:
        if not w.active: continue
        w.cooldown = max(0.0, w.cooldown - delta)
        w.shift_timer -= delta
        if w.shift_timer <= 0.0:
            w.shift_timer = 4.0 + randf() * 2.0
            w.stance = STANCES[(STANCES.find(w.stance) + 1) % 3]
        if w.position.distance_to(player.position) < 3.0 and w.cooldown <= 0.0:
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
                       [max(0, hp), max_hp, int(qi), int(max_qi), technique, kills])
