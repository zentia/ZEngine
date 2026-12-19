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
        # Orbit camera motion: interpolate along the SPHERE (slerp of the
        # radial direction), never as a straight 3D lerp - a chord would cut
        # through the globe when lon/lat changes quickly. Radius is clamped
        # above the tallest terrain so rotation cannot clip into mountains.
        var lon: float = director.orbit_lon
        var lat: float = director.orbit_lat
        var dir := Vector3(cos(lat) * cos(lon), sin(lat), -cos(lat) * sin(lon))
        var r: float = float(director.PLANET_RADIUS)
        var want_r: float = r * float(director.orbit_zoom)
        # Above the tallest exaggerated terrain (435 m = 0.068R) so the camera
        # never clips into mountains while continuously zooming in.
        var min_r: float = r * 1.07
        var t: float = clampf(delta * 3.0, 0.0, 1.0)
        if global_position.length() < 1.0:
            global_position = dir * want_r
        else:
            var cur_dir := global_position.normalized()
            var new_dir := cur_dir.slerp(dir, t)
            var new_r: float = maxf(min_r, lerpf(global_position.length(), want_r, t))
            global_position = new_dir * new_r
        # Near plane follows altitude: at 100000 radii the default 0.05 near
        # would waste almost all depth precision on the huge far plane.
        cam.near = clampf(director.orbit_alt() * 0.02, 0.05, 100000.0)
        cam.far = maxf(60000.0, float(director.orbit_zoom) * r * 1.6)
        cam.look_at(Vector3.ZERO, Vector3(0, 1, 0))
    else:
        var b: Array = director.basis_at(up)
        var north: Vector3 = b[1]
        # The spawn is a landmark anchor with 90-unit-tall, 36-wide landmark
        # geometry: a 22/16 offset puts the camera inside it. Pull back past
        # the landmark (and its 68-wide cap) so O shows terrain, not its walls.
        var want := target.global_position + up * 140.0 - north * 160.0
        global_position = global_position.lerp(want, clamp(delta * 4.0, 0.0, 1.0))
        cam.far = 60000.0
        cam.look_at(target.global_position + up * 1.0, up)
        cam.near = 0.05
        cam.far = 60000.0
    # Same-frame uniform sync for the full-screen atmosphere pass.
    director.sync_atmosphere_uniforms()
