extends Node3D

# Forbidden City (故宫) as a modular metre-scale landmark in the 1:1 surface
# world. Built entirely from parametric "prefabs" (hall / hip roof / wall /
# bridge), the same way a Unity prefab factory or an UE modular kit assembles
# a level: no external asset, no Blender, real 961 x 753 m palace footprint.
# Local +Z is north; the central axis runs from 午门 (south) to 御花园 (north).

const RED := Color(0.52, 0.10, 0.08)
const RED_DARK := Color(0.34, 0.07, 0.06)
const GOLD := Color(0.86, 0.66, 0.16)
const GREEN := Color(0.13, 0.32, 0.26)
const STONE := Color(0.74, 0.73, 0.68)
const PAVE := Color(0.62, 0.61, 0.57)
const WATER := Color(0.16, 0.34, 0.45)
const WOOD := Color(0.22, 0.13, 0.09)

var mats := {}

func _material(key: String, color: Color, rough: float = 0.85,
               metal: float = 0.0) -> StandardMaterial3D:
    if mats.has(key): return mats[key]
    var m := StandardMaterial3D.new()
    m.albedo_color = color
    m.roughness = rough
    m.metallic = metal
    # The fixed sun lights the north-facing side; keep the shaded red walls
    # readable instead of crushing them to black.
    if key == "red" or key == "gold":
        m.emission_enabled = true
        m.emission = color * 0.22
    mats[key] = m
    return m

func _box(parent: Node3D, pos: Vector3, size: Vector3,
          mat: Material, name: String = "") -> MeshInstance3D:
    var mi := MeshInstance3D.new()
    var bm := BoxMesh.new()
    bm.size = size
    mi.mesh = bm
    mi.position = pos
    mi.material_override = mat
    if name != "": mi.name = name
    parent.add_child(mi)
    return mi

# Chinese hip roof (庑殿顶): a short ridge plus four slopes with upturned
# eaves. Double-sided so winding cannot cull the visible face.
func _roof(parent: Node3D, c: Vector3, w: float, d: float,
           eave_y: float, ridge_y: float) -> void:
    var hw := w * 0.5
    var hd := d * 0.5
    var rhw := w * 0.30
    var lift := 2.6
    var a := c + Vector3(-rhw, ridge_y, 0)
    var b := c + Vector3(rhw, ridge_y, 0)
    var p0 := c + Vector3(-hw, eave_y + lift, -hd)
    var p1 := c + Vector3(hw, eave_y + lift, -hd)
    var p2 := c + Vector3(hw, eave_y + lift, hd)
    var p3 := c + Vector3(-hw, eave_y + lift, hd)
    var st := SurfaceTool.new()
    st.begin(Mesh.PRIMITIVE_TRIANGLES)
    # Four non-overlapping slopes: front/back trapezoids + two hip triangles.
    var tris := [[a, p0, b], [b, p0, p1], [a, b, p3], [b, p2, p3],
                 [a, p3, p0], [b, p1, p2]]
    for t in tris:
        for v in t: st.add_vertex(v)
    st.generate_normals()
    var mi := MeshInstance3D.new()
    mi.mesh = st.commit()
    var rm := _material("roof", GOLD, 0.42, 0.22)
    rm.cull_mode = BaseMaterial3D.CULL_DISABLED
    mi.material_override = rm
    parent.add_child(mi)
    # Ridge beam, chiwen finials and the painted eave band.
    _box(parent, c + Vector3(0, ridge_y + 0.8, 0),
         Vector3(rhw * 2.0 + 3.0, 1.6, 2.2), _material("green", GREEN))
    _box(parent, c + Vector3(-rhw - 1.0, ridge_y + 2.2, 0),
         Vector3(2.0, 3.0, 2.0), _material("gold", GOLD, 0.55, 0.18))
    _box(parent, c + Vector3(rhw + 1.0, ridge_y + 2.2, 0),
         Vector3(2.0, 3.0, 2.0), _material("gold", GOLD, 0.55, 0.18))
    for s in [-1.0, 1.0]:
        _box(parent, c + Vector3(0, eave_y + 0.6, s * hd),
             Vector3(w, 1.2, 1.6), _material("green", GREEN))
        _box(parent, c + Vector3(s * hw, eave_y + 0.6, 0),
             Vector3(1.6, 1.2, d), _material("green", GREEN))

# One palace hall: stone terrace, red wall body, colonnade, painted frieze,
# hip roof, optional second eave (重檐) for the top-rank halls.
func _hall(parent: Node3D, name: String, x: float, z: float,
           w: float, d: float, wall_h: float, roof_h: float,
           double_eave: bool = false) -> Node3D:
    var n := Node3D.new()
    n.name = name
    parent.add_child(n)
    var stone := _material("stone", STONE)
    var red := _material("red", RED)
    var gold := _material("gold", GOLD, 0.55, 0.18)
    var green := _material("green", GREEN)
    # 三层须弥座台基
    _box(n, Vector3(x, 1.2, z), Vector3(w + 12.0, 2.4, d + 12.0), stone)
    _box(n, Vector3(x, 2.7, z), Vector3(w + 7.0, 0.6, d + 7.0), stone)
    var base := 3.0
    _box(n, Vector3(x, base + wall_h * 0.5, z), Vector3(w, wall_h, d), red)
    # 檐柱 + 额枋 + 斗拱带
    var cols := maxi(4, int(w / 9.0))
    for i in range(cols):
        var cx: float = x - w * 0.5 + w * float(i) / float(cols - 1)
        for cz in [z - d * 0.5, z + d * 0.5]:
            _box(n, Vector3(cx, base + wall_h * 0.5, cz), Vector3(1.1, wall_h, 1.1), red)
    _box(n, Vector3(x, base + wall_h - 1.2, z), Vector3(w + 2.0, 1.6, d + 2.0), green)
    _box(n, Vector3(x, base + wall_h + 0.4, z), Vector3(w + 3.0, 1.2, d + 3.0), gold)
    var eave := base + wall_h + 1.0
    if double_eave:
        _roof(n, Vector3(x, 0.0, z), w + 10.0, d + 10.0, eave, eave + roof_h * 0.42)
        _box(n, Vector3(x, eave + roof_h * 0.46, z), Vector3(w * 0.76, 2.0, d * 0.72), red)
        eave += roof_h * 0.52
    _roof(n, Vector3(x, 0.0, z), w + 6.0, d + 6.0, eave, eave + roof_h)
    return n

func _corner_tower(parent: Node3D, x: float, z: float) -> void:
    var n := Node3D.new()
    n.name = "CornerTower"
    parent.add_child(n)
    _box(n, Vector3(x, 6.0, z), Vector3(26.0, 12.0, 26.0), _material("red", RED))
    _roof(n, Vector3(x, 0.0, z), 34.0, 34.0, 12.0, 24.0)
    _roof(n, Vector3(x, 0.0, z), 22.0, 22.0, 22.0, 31.0)

func _walls(parent: Node3D) -> void:
    var red := _material("red", RED)
    var water := _material("water", WATER, 0.25, 0.12)
    # 宫墙 961 x 753 m, 10 m high; 筒子河 outside it.
    for side in [-1.0, 1.0]:
        _box(parent, Vector3(0, 5.0, side * 480.0), Vector3(760.0, 10.0, 12.0), red)
        _box(parent, Vector3(side * 380.0, 5.0, 0), Vector3(12.0, 10.0, 960.0), red)
        _box(parent, Vector3(0, 0.3, side * 525.0), Vector3(840.0, 0.6, 52.0), water)
        _box(parent, Vector3(side * 425.0, 0.3, 0), Vector3(52.0, 0.6, 1050.0), water)
    for x in [-380.0, 380.0]:
        for z in [-480.0, 480.0]:
            _corner_tower(parent, x, z)
    # 午门 凹形城台 + 五凤楼
    _box(parent, Vector3(0, 7.0, -480.0), Vector3(130.0, 14.0, 34.0), red)
    for x in [-62.0, 62.0]:
        _box(parent, Vector3(x, 7.0, -452.0), Vector3(24.0, 14.0, 60.0), red)
    _hall(parent, "WuMenLou", 0, -480.0, 90.0, 22.0, 12.0, 9.0, true)
    # 神武门 (north gate)
    _hall(parent, "ShenWuMen", 0, 480.0, 70.0, 20.0, 11.0, 8.0)
    # 金水河 + 五座石桥
    _box(parent, Vector3(0, 0.35, -398.0), Vector3(340.0, 0.7, 16.0), water)
    for i in range(5):
        var bx: float = -100.0 + float(i) * 50.0
        _box(parent, Vector3(bx, 1.0, -398.0), Vector3(14.0, 1.6, 26.0),
             _material("stone", STONE))

func _axis(parent: Node3D) -> void:
    var pave := _material("pave", PAVE)
    _box(parent, Vector3(0, 0.25, -100.0), Vector3(220.0, 0.5, 780.0), pave)
    _hall(parent, "TaiHeMen", 0, -300.0, 58.0, 24.0, 11.0, 8.0)
    _hall(parent, "TaiHeDian", 0, -120.0, 64.0, 36.0, 15.0, 13.0, true)
    _hall(parent, "ZhongHeDian", 0, -20.0, 32.0, 32.0, 9.0, 8.0)
    _hall(parent, "BaoHeDian", 0, 70.0, 52.0, 28.0, 12.0, 9.0)
    _hall(parent, "QianQingMen", 0, 180.0, 40.0, 18.0, 10.0, 7.0)
    _hall(parent, "QianQingGong", 0, 270.0, 52.0, 28.0, 12.0, 9.0)
    _hall(parent, "JiaoTaiDian", 0, 330.0, 26.0, 26.0, 8.0, 7.0)
    _hall(parent, "KunNingGong", 0, 390.0, 48.0, 26.0, 11.0, 8.0)
    # 东西六宫 (side halls along the inner court)
    for sx in [-160.0, 160.0]:
        for i in range(3):
            _hall(parent, "SidePalace", sx, 180.0 + float(i) * 90.0,
                  44.0, 24.0, 8.0, 6.0)
    # 御花园亭子
    _hall(parent, "YuHuaYuanPavilion", 0, 445.0, 20.0, 20.0, 7.0, 8.0)

func build(base_y: float) -> void:
    position = Vector3(0, base_y, 0)
    # Prefer the Blender-built real components (spec/forbidden_city.json +
    # art/gen/build_forbidden_city.py) over the parametric fallback below.
    var scene := load("res://assets/forbidden_city.glb") as PackedScene
    if scene != null:
        var palace := scene.instantiate()
        palace.name = "RealComponents"
        add_child(palace)
        print("[WanderingBlade] ForbiddenCity GLB meshes=", _count(palace))
        return
    _material("red", RED)
    _material("red_dark", RED_DARK)
    _material("gold", GOLD, 0.55, 0.18)
    _material("green", GREEN)
    _material("stone", STONE)
    _material("pave", PAVE)
    _material("water", WATER, 0.25, 0.12)
    _material("wood", WOOD)
    _walls(self)
    _axis(self)
    print("[WanderingBlade] ForbiddenCity built base_y=", base_y,
          " meshes=", _count(self))

func _count(n: Node) -> int:
    var total := 1
    for c in n.get_children(): total += _count(c)
    return total
