extends Control

# Full-screen touch layer: left virtual joystick + right action buttons.
# Uses InputEventScreenTouch/Drag (Android) with mouse fallback for desktop.

var joystick := Vector2.ZERO
var sprint_held := false
var director

var _joy_index := -1
var _btn_indices := {}
var _touches := {}
var _pinch_prev := -1.0
var pressed_buttons := {}
var joy_center := Vector2.ZERO
var joy_radius := 90.0
var buttons := []
var labels := {}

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
        {"id": "sprint", "pos": Vector2(bx - 90, by + 60), "r": 34.0, "label": "疾"},
        {"id": "orbit", "pos": Vector2(bx - 200, by - 210), "r": 34.0, "label": "瞰"},
        {"id": "zoom_in", "pos": Vector2(bx - 280, by - 270), "r": 30.0, "label": "+"},
        {"id": "zoom_out", "pos": Vector2(bx - 280, by - 190), "r": 30.0, "label": "-"},
        {"id": "spin", "pos": Vector2(bx - 280, by - 110), "r": 30.0, "label": "转"},
        {"id": "surface", "pos": Vector2(bx - 200, by - 110), "r": 30.0, "label": "地"},
        {"id": "palace", "pos": Vector2(bx - 280, by - 30), "r": 30.0, "label": "宫"},
        {"id": "landmark", "pos": Vector2(bx - 200, by - 30), "r": 30.0, "label": "景"},
        {"id": "borders", "pos": Vector2(bx - 280, by + 50), "r": 30.0, "label": "界"},
        {"id": "unified", "pos": Vector2(bx - 360, by + 50), "r": 30.0, "label": "宇"}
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
    queue_redraw()

func _draw() -> void:
    draw_circle(joy_center, joy_radius, Color(0.10, 0.12, 0.16, 0.45))
    draw_circle(joy_center + joystick * joy_radius * 0.6, joy_radius * 0.36,
                Color(0.20, 0.78, 0.85, 0.75))
    for b in buttons:
        var col: Color = Color(0.78, 0.26, 0.22, 0.72) if b["id"] == "strike" \
            else Color(0.18, 0.24, 0.30, 0.72)
        if pressed_buttons.has(b["id"]):
            col = Color(0.95, 0.82, 0.35, 0.92)
        draw_circle(b["pos"], b["r"], col)

func _input(event: InputEvent) -> void:
    if event is InputEventScreenTouch:
        if event.pressed:
            _touches[event.index] = event.position
        else:
            _touches.erase(event.index)
        _on_touch(event.position, event.pressed, event.index)
        _update_pinch()
    elif event is InputEventScreenDrag and event.index == _joy_index:
        _update_joy(event.position)
    if event is InputEventScreenDrag and _touches.has(event.index):
        _touches[event.index] = event.position
        _update_pinch()
        if (director != null and director.orbit_view and _touches.size() == 1
                and event.index != _joy_index and not _btn_indices.has(event.index)):
            director.rotate_orbit(-event.relative.x * 0.005, -event.relative.y * 0.005)
        elif (director != null and director.surface_mode and _touches.size() == 1
                and event.index != _joy_index and not _btn_indices.has(event.index)
                and director.surface_world != null):
            director.surface_world.rotate_view(-event.relative.x * 0.005,
                                               -event.relative.y * 0.005)

func _update_pinch() -> void:
    if _touches.size() != 2:
        _pinch_prev = -1.0
        return
    var pts := _touches.values()
    var a: Vector2 = pts[0]
    var b: Vector2 = pts[1]
    for p in [a, b]:
        var q: Vector2 = p
        if (q - joy_center).length() <= joy_radius * 1.3:
            _pinch_prev = -1.0
            return
        for btn in buttons:
            if (q - btn["pos"]).length() <= btn["r"] * 1.2:
                _pinch_prev = -1.0
                return
    var d: float = a.distance_to(b)
    if _pinch_prev > 0.0 and director != null:
        director.zoom_orbit(-(d - _pinch_prev) * 0.006)
    _pinch_prev = d

func _on_touch(pos: Vector2, pressed: bool, index: int) -> void:
    if pressed:
        if _btn_indices.has(index) or (index == _joy_index and _joy_index != -1):
            return
        if (pos - joy_center).length() <= joy_radius * 1.3 and _joy_index < 0:
            _joy_index = index
            _update_joy(pos)
        else:
            for b in buttons:
                if (pos - b["pos"]).length() <= b["r"] * 1.2:
                    _press(b["id"], true)
                    _btn_indices[index] = b["id"]
                    pressed_buttons[b["id"]] = true
                    queue_redraw()
                    break
    else:
        if index == _joy_index:
            _joy_index = -1
            joystick = Vector2.ZERO
            queue_redraw()
        if _btn_indices.has(index):
            var id: String = _btn_indices[index]
            _press(id, false)
            pressed_buttons.erase(id)
            _btn_indices.erase(index)
            queue_redraw()

func _update_joy(pos: Vector2) -> void:
    var d := pos - joy_center
    joystick = d / joy_radius
    if joystick.length() > 1.0:
        joystick = joystick.normalized()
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
        "orbit":
            if down: director.toggle_orbit()
        "zoom_in":
            if down:
                if director.surface_mode: director.surface_world.set_first_person(true)
                elif director.orbit_view and director.orbit_zoom <= director.ORBIT_MIN_ZOOM + 0.0001:
                    # Continuous landing: keep zooming in, no instant mode jump.
                    director.start_landing()
                else: director.zoom_orbit(-0.25)
        "zoom_out":
            if down:
                if director.surface_mode:
                    if director.surface_world.first_person:
                        director.surface_world.set_first_person(false)
                    else: director.toggle_surface()
                else: director.zoom_orbit(0.25)
        "spin":
            if down: director.toggle_spin()
        "surface":
            if down: director.toggle_surface()
        "landmark":
            if down: director.next_landmark()
        "borders":
            if down: director.toggle_country_labels()
        "unified":
            if down: director.toggle_unified()
        "palace":
            if down: director.goto_forbidden_city()
