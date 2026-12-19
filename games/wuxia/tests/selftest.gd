extends SceneTree

# Offline rule gate: no input, no rendering, just the BladeDirector rules.
#   godot --headless --path games/wuxia --script res://tests/selftest.gd

var main
var tested := false

func _initialize() -> void:
    var packed := load("res://scenes/main.tscn") as PackedScene
    main = packed.instantiate()
    root.add_child(main)

func _process(_delta: float) -> bool:
    if tested:
        return true
    tested = true
    var ok := true
    ok = ok and main.counter("Hard", "Soft") == 1.5
    ok = ok and main.counter("Soft", "Odd") == 1.5
    ok = ok and main.counter("Odd", "Hard") == 1.5
    ok = ok and main.counter("Soft", "Hard") == 0.65
    ok = ok and main.counter("Hard", "Odd") == 0.65
    ok = ok and main.counter("Odd", "Soft") == 0.65
    ok = ok and main.counter("Hard", "Hard") == 1.0

    main.player.position = main.WARDEN_POSITIONS[0] + Vector3(0, 0, 1)
    main.technique = "Hard"
    var before: int = int(main.wardens[0].hp)
    main.strike()
    var after: int = int(main.wardens[0].hp)
    ok = ok and after < before
    print("WUXIA_RULES_OK=", ok, " strike_damage=", before - after,
          " wardens=", main.wardens.size(), " chapter=", main.chapter)
    quit(0 if ok else 1)
    return true
