extends Node3D

func _count_nodes(n: Node) -> int:
	var total := 1
	for c in n.get_children():
		total += _count_nodes(c)
	return total

func _ready() -> void:
	$Camera3D.look_at(Vector3(0, 1.0, 0))
	var meshes := 0
	for n in $Hero.find_children("*", "MeshInstance3D", true, false):
		meshes += 1
	print("WUXIA_READY meshes=", meshes, " hero_nodes=", _count_nodes($Hero))

func _process(delta: float) -> void:
	$Hero.rotate_y(delta * 0.4)
