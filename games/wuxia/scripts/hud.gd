extends CanvasLayer

var title: Label
var status: Label
var region_label: Label
var minimap: Control

func _ready() -> void:
    title = Label.new()
    title.position = Vector2(24, 18)
    title.text = "WANDERING BLADE"
    add_child(title)
    status = Label.new()
    status.position = Vector2(24, 48)
    status.text = "HP 140/140   QI 60/60   TECHNIQUE Hard   KILLS 0"
    add_child(status)
    region_label = Label.new()
    region_label.position = Vector2(24, 76)
    region_label.text = "MOUNTAIN GATE   LAT 0  LON 0   NEAREST -   ZOOM 2.600   ALT 10194 km"
    add_child(region_label)
    minimap = Control.new()
    minimap.set_script(load("res://scripts/minimap.gd"))
    minimap.position = Vector2(24, 104)
    minimap.custom_minimum_size = Vector2(148, 148)
    add_child(minimap)

func set_status(title_text: String, status_text: String, region: String,
                lonlat: Vector2, nearest: float, wardens: Array, zoom: float,
                surface_text: String = "") -> void:
    if title != null: title.text = title_text
    if status != null: status.text = status_text
    if region_label != null:
        # 1 render unit = 1 km of real Earth; show both the zoom ratio (useful
        # when zooming out to 100000 radii) and the altitude in Earth km.
        var alt: float = (zoom - 1.0) * 6371.0
        var scale_text: String = surface_text
        if scale_text == "":
            scale_text = "ZOOM %.3f   ALT %.0f km" % [zoom, alt]
        region_label.text = "%s   LAT %.1f  LON %.1f   NEAREST %.1f   %s" % \
            [region, rad_to_deg(lonlat.y), rad_to_deg(lonlat.x), nearest, scale_text]
    if minimap != null:
        minimap.set_state(lonlat, wardens)
