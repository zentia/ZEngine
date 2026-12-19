extends Node3D

var target: Node3D

func _process(delta: float) -> void:
    if target == null: return
    var want := target.global_position + Vector3(0, 15.0, 11.5)
    global_position = global_position.lerp(want, clamp(delta * 4.0, 0.0, 1.0))
    look_at(target.global_position + Vector3(0, 1.0, 0))
