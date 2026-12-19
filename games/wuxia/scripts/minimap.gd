extends Control

# 148px equirectangular globe map: lon/lat in radians -> x/y.
const SIZE := 148.0
const REGION_MARKERS := [
    Vector2(1.90, 0.60), Vector2(1.50, 1.05), Vector2(2.00, 0.35),
    Vector2(1.40, 0.55), Vector2(1.85, 0.50)
]

var player_ll := Vector2.ZERO
var wardens := []

func set_state(lonlat: Vector2, active_wardens: Array) -> void:
    player_ll = lonlat
    wardens = active_wardens
    queue_redraw()

func _map(ll: Vector2) -> Vector2:
    return Vector2(SIZE / 2 + ll.x / (2.0 * PI) * SIZE,
                   SIZE / 2 - ll.y / PI * SIZE)

func _draw() -> void:
    draw_rect(Rect2(0, 0, SIZE, SIZE), Color(0.08, 0.11, 0.14, 0.78))
    draw_rect(Rect2(0, SIZE / 2 - 1, SIZE, 2), Color(0.30, 0.42, 0.52, 0.6))
    for r in REGION_MARKERS:
        draw_circle(_map(r), 3.0, Color(0.62, 0.74, 0.82))
    for w in wardens:
        var ll: Vector2 = w
        draw_circle(_map(ll), 2.5, Color(0.90, 0.32, 0.26))
    draw_circle(_map(player_ll), 4.0, Color(0.20, 0.88, 0.95))
    draw_rect(Rect2(0, 0, SIZE, SIZE), Color(0.55, 0.65, 0.75), false, 1.0)
