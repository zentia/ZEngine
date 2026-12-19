extends Control

# 148px minimap: region markers, active wardens and the player over a 320x320 world.
const SIZE := 148.0
const WORLD_EXTENT := 320.0
const REGION_MARKERS := [
    Vector2(0, 0), Vector2(0, 90), Vector2(85, 10),
    Vector2(-95, -25), Vector2(0, -95), Vector2(40, -40)
]

var player_pos := Vector3.ZERO
var wardens := []

func set_state(pos: Vector3, active_wardens: Array) -> void:
    player_pos = pos
    wardens = active_wardens
    queue_redraw()

func _map(v: Vector2) -> Vector2:
    return Vector2(SIZE / 2 + v.x / WORLD_EXTENT * SIZE,
                   SIZE / 2 - v.y / WORLD_EXTENT * SIZE)

func _draw() -> void:
    draw_rect(Rect2(0, 0, SIZE, SIZE), Color(0.08, 0.11, 0.14, 0.78))
    for r in REGION_MARKERS:
        draw_circle(_map(r), 3.0, Color(0.62, 0.74, 0.82))
    for w in wardens:
        var p: Vector3 = w
        draw_circle(_map(Vector2(p.x, -p.z)), 2.5, Color(0.90, 0.32, 0.26))
    draw_circle(_map(Vector2(player_pos.x, -player_pos.z)), 4.0,
                Color(0.20, 0.88, 0.95))
    draw_rect(Rect2(0, 0, SIZE, SIZE), Color(0.55, 0.65, 0.75), false, 1.0)
