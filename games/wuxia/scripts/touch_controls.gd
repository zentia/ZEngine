extends Control

# Full-screen touch layer: left virtual joystick + right action buttons.
# Uses InputEventScreenTouch/Drag (Android) with mouse fallback for desktop.

var joystick := Vector2.ZERO
var sprint_held := false
var director

var _joy_index := -1
var _btn_indices := {}
var _mouse_down := false
var joy_center := Vector2.ZERO
var joy_radius := 90.0
var buttons := []
var labels := {}
var debug_label: Label

func _ready() -> void:
    # _input() receives raw InputEventScreenTouch/Drag regardless of GUI hit
    # testing (Viewport may convert touches to mouse events for _gui_input).
    mouse_filter = Control.MOUSE_FILTER_IGNORE
    set_anchors_and_offsets_preset(Control.PRESET_FULL_RECT)
    _layout()

func _notification(what: int) -> void:
    if what == NOTIFICATION_RESIZED:
        _layout()

func _layout() -> void:
    var s := get_viewport_rect().size
    joy_center = Vector2(s.x * 0.16, s.y * 0.78)
    joy_radius = minf(s.x, s.y) * 0.11
    var bx: float = s.x - 130.0
    var by: float = s.y - 150.0
    buttons = [
        {"id": "strike", "pos": Vector2(bx, by), "r": 62.0, "label": "击"},
        {"id": "hard", "pos": Vector2(bx - 150, by - 90), "r": 36.0, "label": "硬"},
        {"id": "soft", "pos": Vector2(bx - 110, by - 160), "r": 36.0, "label": "软"},
        {"id": "odd", "pos": Vector2(bx - 40, by - 190), "r": 36.0, "label": "奇"},
        {"id": "qi", "pos": Vector2(bx - 160, by + 20), "r": 34.0, "label": "气"},
        {"id": "sprint", "pos": Vector2(bx - 90, by + 60), "r": 34.0, "label": "疾"}
    ]
    for b in buttons:
        var id: String = b["id"]
        var lab: Label = labels.get(id)
        if lab == null:
            lab = Label.new()
            add_child(lab)
            labels[id] = lab
        lab.text = b["label"]
        lab.position = b["pos"] - Vector2(10, 12)
    if debug_label == null:
        debug_label = Label.new()
        add_child(debug_label)
    debug_label.position = joy_center + Vector2(-70, -joy_radius - 40)
    _refresh_debug()
    queue_redraw()

func _refresh_debug() -> void:
    if debug_label != null:
        debug_label.text = "JOY %.2f,%.2f  TOUCH %d" % \
            [joystick.x, joystick.y, _btn_indices.size() + (1 if _joy_index != -1 else 0)]

func _draw() -> void:
    draw_circle(joy_center, joy_radius, Color(0.10, 0.12, 0.16, 0.45))
    draw_circle(joy_center + joystick * joy_radius * 0.6, joy_radius * 0.36,
                Color(0.20, 0.78, 0.85, 0.75))
    for b in buttons:
        var col: Color = Color(0.78, 0.26, 0.22, 0.72) if b["id"] == "strike" \
            else Color(0.18, 0.24, 0.30, 0.72)
        draw_circle(b["pos"], b["r"], col)

func _input(event: InputEvent) -> void:
    if event is InputEventScreenTouch:
        _on_touch(event.position, event.pressed, event.index)
    elif event is InputEventScreenDrag and event.index == _joy_index:
        _update_joy(event.position)
    elif event is InputEventMouseButton:
        _mouse_down = event.pressed
        _on_touch(event.position, event.pressed, -2)
    elif event is InputEventMouseMotion and _mouse_down and _joy_index == -2:
        _update_joy(event.position)

func _on_touch(pos: Vector2, pressed: bool, index: int) -> void:
    if pressed:
        if (pos - joy_center).length() <= joy_radius * 1.3 and _joy_index < 0:
            _joy_index = index
            _update_joy(pos)
        else:
            for b in buttons:
                if (pos - b["pos"]).length() <= b["r"] * 1.2:
                    _press(b["id"], true)
                    _btn_indices[index] = b["id"]
                    break
    else:
        if index == _joy_index:
            _joy_index = -1
            joystick = Vector2.ZERO
            queue_redraw()
        if _btn_indices.has(index):
            _press(_btn_indices[index], false)
            _btn_indices.erase(index)
    _refresh_debug()

func _update_joy(pos: Vector2) -> void:
    var d := pos - joy_center
    joystick = d / joy_radius
    if joystick.length() > 1.0:
        joystick = joystick.normalized()
    _refresh_debug()
    queue_redraw()

func _press(id: String, down: bool) -> void:
    if director == null:
        return
    match id:
        "strike":
            if down: director.strike()
        "hard":
            if down: director.technique = "Hard"
        "soft":
            if down: director.technique = "Soft"
        "odd":
            if down: director.technique = "Odd"
        "qi":
            if down: director.qi = min(director.max_qi, director.qi + 20.0)
        "sprint":
            sprint_held = down
