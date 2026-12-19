extends CharacterBody3D

# Walks on the globe: input is a tangent (east, north) vector, not world XZ.
# WASD move, LeftShift sprint, 1/2/3 technique, Space or J strike, Q gather qi.
const SPEED := 5.0

var director
var touch

func _physics_process(delta: float) -> void:
    if director == null: return
    var dir := Vector2.ZERO
    if Input.is_key_pressed(KEY_W): dir.y += 1
    if Input.is_key_pressed(KEY_S): dir.y -= 1
    if Input.is_key_pressed(KEY_A): dir.x -= 1
    if Input.is_key_pressed(KEY_D): dir.x += 1
    if touch != null:
        dir += Vector2(touch.joystick.x, -touch.joystick.y)
    if dir.length() > 1.0:
        dir = dir.normalized()

    var sprint: bool = (Input.is_key_pressed(KEY_SHIFT) or
                        (touch != null and touch.sprint_held)) and float(director.qi) > 4.0
    if sprint:
        director.qi = max(0.0, director.qi - 12.0 * delta)
    if dir.length() > 0.05:
        position = director.sphere_move(position, dir, SPEED * (1.8 if sprint else 1.0), delta)
        var up := position.normalized()
        var b: Array = director.basis_at(up)
        var forward: Vector3 = b[0] * dir.x + b[1] * dir.y
        look_at(position + forward, up)

    if Input.is_key_pressed(KEY_SPACE) or Input.is_key_pressed(KEY_J):
        director.strike()
    if Input.is_key_pressed(KEY_1): director.technique = "Hard"
    if Input.is_key_pressed(KEY_2): director.technique = "Soft"
    if Input.is_key_pressed(KEY_3): director.technique = "Odd"
    if Input.is_key_pressed(KEY_Q):
        director.qi = min(director.max_qi, director.qi + 20.0 * delta)
