extends CanvasLayer

var title: Label
var status: Label

func _ready() -> void:
    title = Label.new()
    title.position = Vector2(24, 18)
    title.text = "WANDERING BLADE"
    add_child(title)
    status = Label.new()
    status.position = Vector2(24, 48)
    status.text = "HP 140/140   QI 60/60   TECHNIQUE Hard   KILLS 0"
    add_child(status)

func set_status(title_text: String, status_text: String) -> void:
    if title != null: title.text = title_text
    if status != null: status.text = status_text
