extends SceneTree

# Offline rule gate: no input, no rendering, just the BladeDirector rules,
# touch layer and spherical navigation.
#   godot --headless --path games/wuxia --script res://tests/selftest.gd

var main
var tested := false

func _initialize() -> void:
    var packed := load("res://scenes/main.tscn") as PackedScene
    main = packed.instantiate()
    root.add_child(main)

func _process(_delta: float) -> bool:
    if tested:
        return true
    tested = true
    var ok := true
    ok = ok and main.counter("Hard", "Soft") == 1.5
    ok = ok and main.counter("Soft", "Odd") == 1.5
    ok = ok and main.counter("Odd", "Hard") == 1.5
    ok = ok and main.counter("Soft", "Hard") == 0.65
    ok = ok and main.counter("Hard", "Odd") == 0.65
    ok = ok and main.counter("Odd", "Soft") == 0.65
    ok = ok and main.counter("Hard", "Hard") == 1.0
    ok = ok and main.get_node_or_null("Clouds") != null
    ok = ok and main.get_node_or_null("GeoDetails") != null
    ok = ok and main.get_node_or_null("SurfaceWorld") != null
    ok = ok and main.get_node_or_null("Atmosphere") != null
    ok = ok and main.cloud_shell.material_override is StandardMaterial3D
    # Atmosphere is one full-screen deferred-style pass, not stacked shells.
    var atmo = main.get_node_or_null("Atmosphere")
    ok = ok and atmo is CanvasLayer
    ok = ok and atmo != null and atmo.get_child_count() == 2
    ok = ok and atmo.get_child(0) is BackBufferCopy
    ok = ok and atmo.get_child(1).material is ShaderMaterial
    # The app now starts in orbit (the spawn is inside landmark geometry).
    ok = ok and main.orbit_view and main.camera_rig.orbit_view
    ok = ok and main.atmo_pass != null and main.atmo_pass.visible
    var asm: ShaderMaterial = main.atmo_pass.material
    ok = ok and asm.get_shader_parameter("elev_lut") != null \
            and asm.get_shader_parameter("relief_scale") > 0.0

    # Spherical navigation: moving along a tangent keeps us on the globe.
    var p0: Vector3 = main.player.position
    var moved: Vector3 = main.sphere_move(p0, Vector2(1, 0), 5.0, 1.0)
    ok = ok and absf(moved.length() - p0.length()) < 20.0
    ok = ok and absf(main.planet_height(main.player.position.normalized())) < 600.0

    main.player.position = main.sphere_pos(1.90, 0.60)
    main.technique = "Hard"
    var before: int = int(main.wardens[0].hp)
    main.strike()
    var after: int = int(main.wardens[0].hp)
    ok = ok and after < before
    # Touch layer gate: joystick drag + technique button + qi button.
    var touch = main.player.touch
    touch._on_touch(touch.joy_center + Vector2(0, -touch.joy_radius), true, 7)
    ok = ok and touch.joystick.y < -0.9
    var soft_btn = touch.buttons[2]
    touch._on_touch(soft_btn["pos"], true, 8)
    ok = ok and main.technique == "Soft"
    main.qi = 0.0
    var qi_btn = touch.buttons[4]
    touch._on_touch(qi_btn["pos"], true, 9)
    ok = ok and main.qi > 0.0
    # Step back to third person so the toggle gates below start from their
    # original state.
    main.toggle_orbit()
    ok = ok and not main.orbit_view and not main.atmo_pass.visible
    main.toggle_orbit()
    ok = ok and main.orbit_view and main.camera_rig.orbit_view
    ok = ok and main.atmo_pass.visible
    main.toggle_orbit()
    ok = ok and not main.orbit_view
    ok = ok and not main.atmo_pass.visible
    # Orbit button must toggle exactly once (no duplicate mouse/touch events).
    var orbit_btn = touch.buttons[6]
    touch._on_touch(orbit_btn["pos"], true, 10)
    ok = ok and main.orbit_view
    touch._on_touch(orbit_btn["pos"], false, 10)
    # Fast rotation must slerp along the sphere, never cut a chord into it.
    var rig = main.camera_rig
    for k in range(5):
        main.orbit_lon += 1.2
        rig._process(0.05)
        ok = ok and rig.global_position.length() >= main.PLANET_RADIUS * 1.07
    var zin = touch.buttons[7]
    touch._on_touch(zin["pos"], true, 11)
    ok = ok and main.orbit_zoom < 2.6
    touch._on_touch(zin["pos"], false, 11)
    main.orbit_zoom = 2.6
    main.toggle_surface()
    ok = ok and main.surface_mode
    ok = ok and not main.atmo_pass.visible  # no space scattering on the ground
    ok = ok and main.surface_world.get_node_or_null("SurfacePlayer/SurfaceHero") != null
    # Clipmap triangles must face up (+Y normals), or the ground is culled and
    # the 1:1 view shows nothing but blue sky and trees.
    var blk: ArrayMesh = main.surface_world.blocks.get_child(0).mesh
    var barr: Array = blk.surface_get_arrays(0)
    var nrm: PackedVector3Array = barr[Mesh.ARRAY_NORMAL]
    ok = ok and nrm.size() > 0 and nrm[0].y > 0.0
    ok = ok and barr[Mesh.ARRAY_TEX_UV] != null
    var tm: ShaderMaterial = main.surface_world.terrain_mat
    ok = ok and tm != null and tm.get_shader_parameter("detail_tex") != null
    main.surface_world._process(0.016)
    var sc: Camera3D = main.surface_world.surface_cam
    var sg: float = main.surface_world.height_at_local(sc.global_position.x,
                                                       sc.global_position.z)
    ok = ok and sc.global_position.y >= sg + 1.9
    ok = ok and absf(sc.global_position.distance_to(main.surface_world.local_pos) - 26.0) < 3.0
    main.surface_world._process(0.016)
    ok = ok and main.surface_world.local_pos.y > 100.0
    main.surface_world.set_first_person(true)
    ok = ok and main.surface_world.first_person
    main.surface_world.set_first_person(false)
    main.toggle_surface()
    ok = ok and not main.surface_mode
    main.orbit_zoom = main.ORBIT_MIN_ZOOM
    main.orbit_view = true
    touch._on_touch(zin["pos"], true, 13)
    ok = ok and main.landing_active and not main.surface_mode  # continuous, no jump
    main._advance_landing(1.0)
    ok = ok and main.orbit_zoom < main.ORBIT_MIN_ZOOM  # still zooming in
    touch._on_touch(zin["pos"], false, 13)
    main._advance_landing(3.0)
    ok = ok and main.surface_mode and main.surface_world.first_person
    main.toggle_surface()
    main.orbit_zoom = 2.6
    main.zoom_orbit(2.0)
    ok = ok and main.orbit_zoom > 15.0
    main.zoom_orbit(100.0)
    ok = ok and main.orbit_zoom <= 100000.0 and main.orbit_zoom > 1000.0
    main.zoom_orbit(-100.0)
    ok = ok and main.orbit_zoom >= main.ORBIT_MIN_ZOOM and main.orbit_zoom < main.ORBIT_MIN_ZOOM + 0.05
    # Wheel/pinch zoom continues past the lower bound into a first-person 1:1
    # view, and zooming out reverses the whole chain back to orbit.
    main.zoom_orbit(-100.0)
    ok = ok and main.landing_active
    main._advance_landing(3.0)
    ok = ok and main.surface_mode and main.surface_world.first_person
    main.zoom_orbit(0.25)
    ok = ok and not main.surface_world.first_person
    main.zoom_orbit(0.25)
    ok = ok and not main.surface_mode and main.orbit_view
    ok = ok and main.orbit_zoom >= main.ORBIT_MIN_ZOOM  # back to orbit bounds
    main.orbit_zoom = 2.6
    main.rotate_orbit(0.5, 0.2)
    ok = ok and main.orbit_lat > 0.6
    var spin_btn = touch.buttons[9]
    touch._on_touch(spin_btn["pos"], true, 12)
    ok = ok and main.orbit_spin
    touch._on_touch(spin_btn["pos"], false, 12)
    main.toggle_spin()
    # Close-range terrain LOD: patch on inside 0.75R, off in the whole-globe
    # view. toggle_surface() leaves orbit_view off, so restore it first.
    main.orbit_view = true
    main.orbit_zoom = 1.05708
    main._sync_terrain_detail()
    ok = ok and main.terrain_patch != null and main.terrain_patch.visible
    ok = ok and main.terrain_patch.mesh != null and main.terrain_patch.mesh.get_surface_count() == 1
    ok = ok and main._height_grid.size() == 289 * 145
    main.orbit_zoom = 2.6
    main._sync_terrain_detail()
    ok = ok and not main.terrain_patch.visible
    # 故宫 landmark: the G key / 宫 button relocates the floating origin to
    # Beijing, flattens the palace precinct and builds the modular city.
    main.goto_forbidden_city()
    var sw = main.surface_world
    ok = ok and main.surface_mode and sw.first_person
    ok = ok and absf(sw.origin_lon - sw.FORBIDDEN_LON) < 1e-6 \
            and absf(sw.origin_lat - sw.FORBIDDEN_LAT) < 1e-6
    ok = ok and sw.is_forbidden_city() and sw.city != null and sw.city.visible
    var real: Node = sw.city.get_node_or_null("RealComponents")
    ok = ok and real != null \
            and sw.city.find_children("*", "MeshInstance3D", true, false).size() >= 5
    ok = ok and sw.local_pos.z < -200.0  # ceremony square south of 太和殿
    ok = ok and absf(sw.height_at_local(0.0, 0.0) -
                     sw.altitude(sw.origin_lon, sw.origin_lat)) < 0.01
    # Unbounded view rotation, and the camera never goes underground.
    sw.rotate_view(0.5, 20.0)
    ok = ok and sw.view_pitch >= 20.0
    sw._process(0.016)
    var cam_y: float = sw.surface_cam.global_position.y
    var g0: float = sw.height_at_local(sw.surface_cam.global_position.x,
                                       sw.surface_cam.global_position.z)
    ok = ok and cam_y >= g0 + 1.6
    sw.set_first_person(false)
    sw.rotate_view(0.0, 20.0)
    sw._process(0.016)
    var cam_y2: float = sw.surface_cam.global_position.y
    var g1: float = sw.height_at_local(sw.surface_cam.global_position.x,
                                       sw.surface_cam.global_position.z)
    ok = ok and cam_y2 >= g1 + 1.9
    # 景 button cycles real-world landmarks and instantiates their GLBs.
    main.next_landmark()
    ok = ok and absf(sw.origin_lon - float(sw.LANDMARKS[1]["lon"])) < 1e-6
    ok = ok and sw.landmark_nodes.has("yangtze")
    var lm_node: Node3D = sw.landmark_nodes["yangtze"]
    ok = ok and lm_node != null and lm_node.visible
    ok = ok and main.get_node_or_null("CountryBorders") != null
    ok = ok and main.country_labels != null and main.country_labels.get_child_count() == 177
    main.toggle_country_labels()
    ok = ok and main.labels_on
    main.toggle_country_labels()
    main.toggle_unified()
    ok = ok and main.unified_mode and main.unified_world.visible
    var uw = main.unified_world
    var d0: float = uw.cam_dist
    uw.zoom(-0.5)
    ok = ok and uw.cam_dist < d0
    main.toggle_unified()
    print("WUXIA_RULES_OK=", ok, " strike_damage=", before - after,
          " globe_radius=", moved.length(),
          " touch_joy=", touch.joystick.y, " touch_technique=", main.technique,
          " wardens=", main.wardens.size(), " chapter=", main.chapter)
    quit(0 if ok else 1)
    return true
