extends Node3D

var target: Node3D
var director
var orbit_view := false

func _process(delta: float) -> void:
    if target == null or director == null: return
    var cam := get_child(0) as Camera3D
    if cam == null: return
    var up := target.global_position.normalized()
    if orbit_view:
        # Space view: pull out to 2.6 radii and look at the planet centre,
        # with the north pole (Godot +Y) up.
        var lon: float = director.orbit_lon
        var lat: float = director.orbit_lat
        var dir := Vector3(cos(lat) * cos(lon), sin(lat), -cos(lat) * sin(lon))
        var want: Vector3 = dir * (float(director.PLANET_RADIUS) * float(director.orbit_zoom))
        global_position = global_position.lerp(want, clamp(delta * 3.0, 0.0, 1.0))
        cam.far = maxf(60000.0, float(director.orbit_zoom) * float(director.PLANET_RADIUS) * 1.6)
        if float(director.orbit_zoom) < 1.0:
            # Inside the globe: look outward at the inner wall instead of at
            # the (behind-us) centre.
            cam.look_at(dir * (float(director.PLANET_RADIUS) * 2.0), Vector3(0, 1, 0))
        else:
            cam.look_at(Vector3.ZERO, Vector3(0, 1, 0))
    else:
        var b: Array = director.basis_at(up)
        var north: Vector3 = b[1]
        var want := target.global_position + up * 22.0 - north * 16.0
        global_position = global_position.lerp(want, clamp(delta * 4.0, 0.0, 1.0))
        cam.far = 60000.0
        cam.look_at(target.global_position + up * 1.0, up)
