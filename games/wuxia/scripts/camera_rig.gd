extends Node3D

var target: Node3D
var director

func _process(delta: float) -> void:
    if target == null or director == null: return
    var up := target.global_position.normalized()
    var b: Array = director.basis_at(up)
    var north: Vector3 = b[1]
    var want := target.global_position + up * 15.0 - north * 11.5
    global_position = global_position.lerp(want, clamp(delta * 4.0, 0.0, 1.0))
    var cam := get_child(0) as Camera3D
    if cam != null:
        cam.look_at(target.global_position + up * 1.0, up)
