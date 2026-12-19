extends CharacterBody3D

# WASD move, LeftShift sprint, 1/2/3 technique, Space or J strike, Q gather qi.
const SPEED := 5.0

var director
var touch

func _physics_process(delta: float) -> void:
    if director == null: return
    var dir := Vector3.ZERO
    if Input.is_key_pressed(KEY_W): dir.z -= 1
    if Input.is_key_pressed(KEY_S): dir.z += 1
    if Input.is_key_pressed(KEY_A): dir.x -= 1
    if Input.is_key_pressed(KEY_D): dir.x += 1
    if touch != null:
        dir.x += touch.joystick.x
        dir.z += touch.joystick.y
    if dir.length() > 0.0: dir = dir.normalized()

    var sprint: bool = (Input.is_key_pressed(KEY_SHIFT) or
                        (touch != null and touch.sprint_held)) and float(director.qi) > 4.0
    if sprint:
        director.qi = max(0.0, director.qi - 12.0 * delta)
    velocity = dir * (SPEED * (1.8 if sprint else 1.0))
    velocity.y = 0.0
    move_and_slide()
    position.y = director.terrain_height(position.x, -position.z) + 0.05

    if dir.length() > 0.0:
        rotation.y = lerp_angle(rotation.y, atan2(-dir.x, -dir.z), delta * 10.0)

    if Input.is_key_pressed(KEY_SPACE) or Input.is_key_pressed(KEY_J):
        director.strike()
    if Input.is_key_pressed(KEY_1): director.technique = "Hard"
    if Input.is_key_pressed(KEY_2): director.technique = "Soft"
    if Input.is_key_pressed(KEY_3): director.technique = "Odd"
    if Input.is_key_pressed(KEY_Q):
        director.qi = min(director.max_qi, director.qi + 20.0 * delta)
