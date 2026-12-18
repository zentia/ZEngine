"""把单个 glb 转成 FBX（Blender headless 脚本，供 restore_scene.py 调用）。

用法（由 restore_scene.py 的 glb_to_fbx() 包装，勿手跑）：
    blender --background --python glb_to_fbx.py -- <glb> <fbx>

坐标系约定：glb 是 glTF Y-up；Blender importer 已转成 Z-up 局部坐标。
本脚本不做任何 anchor/旋转/缩放摆放 —— 只把局部网格原样导出成 FBX，
摆放交给 Unity 场景的 Transform（与现网 FBX 原始资产同一口径）。

材质：FBX 内不烘焙贴图字节（贴图由 restore_scene.py 单独抽成 PNG，
Unity 侧材质走现网 zboard_*.mat）；只保留网格几何 + UV + 法线。

超 65k 顶点拆分（2026-11-11 新增）：
    Unity 老式 meta（serializedVersion: 20）被硬编码强制 16 位索引，
    单 mesh 顶点数 >= 65535 会在导入时被 Unity 自动拆成 node_0_MeshPart0..N，
    导致 fileIDToRecycleName 里写死的 `4300000: node_0` 失效（引用丢失）。
    因此这里在导出前主动按面片区间拆成多个 < 65535 顶点的子 mesh，
    命名 `node_0_part00` / `node_0_part01` ...，fileID 用 4300000+N 序列可离线预测。

单位约定（2026-11-11 血泪教训）：
    FBX 顶点单位 = **厘米**（对齐现网 235 个 FBX：UnitScaleFactor=1.0，Unity 默认
    按 1 单位 = 1 厘米导入，顶点存的都是厘米数值）。glb 顶点是米数值，`--scale`
    参数是「米->米倍数」（把归一化模型放大到棋盘真实米尺寸）。脚本内部会 ×100
    把米数值转成厘米数值再导出，调用方不要自己 ×100。
"""

import sys

import bpy
import bmesh

# 拆分阈值：每个子 mesh 顶点数上限。留余量（Unity 16 位索引上限 65535）。
MAX_VERTS_PER_MESH = 65000


def split_mesh_by_verts(mesh_obj, max_verts=MAX_VERTS_PER_MESH):
    """把单个 mesh 按面片区间拆成多个 < max_verts 顶点的子 mesh object。

    用 bmesh（全程 OBJECT mode，`bmesh.new`/`from_mesh`/`to_mesh`，避免 edit-mode
    与 temp_override 的 API 差异）。按面片顺序累加顶点，攒到接近 max_verts 切一份，
    保证每个子 mesh 顶点数 < max_verts。

    返回拆分后子 mesh object 的 name 列表（无需拆分时返回 [原 name]）。
    """
    name = mesh_obj.name
    mesh = mesh_obj.data

    if len(mesh.vertices) < max_verts:
        return [name]

    bm = bmesh.new()
    bm.from_mesh(mesh)

    # 第一遍：按面片顺序切成若干份（每份顶点数 < max_verts）。
    # 只记录面 index（int），不持有 BMFace 引用（bm.free() 后引用会失效）。
    face_groups = []       # List[List[int]]
    cur_group = []
    cur_verts = set()
    for f in bm.faces:
        fv = {v.index for v in f.verts}
        merged = cur_verts | fv
        if len(merged) >= max_verts and cur_group:
            face_groups.append(cur_group)
            cur_group = []
            cur_verts = set()
        cur_group.append(f.index)
        cur_verts |= fv
    if cur_group:
        face_groups.append(cur_group)

    bm.free()

    # 无需拆分
    if len(face_groups) == 1:
        return [name]

    # 第二遍：每个 part 独立 from_mesh + 删面 + 删孤立顶点，to_mesh 写新 mesh data
    part_names = []
    for i, group in enumerate(face_groups):
        keep = set(group)
        part_bm = bmesh.new()
        part_bm.from_mesh(mesh)
        for f in list(part_bm.faces):
            if f.index not in keep:
                part_bm.faces.remove(f)
        for v in [v for v in part_bm.verts if not v.link_faces]:
            part_bm.verts.remove(v)
        part_bm.verts.ensure_lookup_table()

        part_name = "%s_part%02d" % (name, i)
        part_mesh = bpy.data.meshes.new(part_name)
        part_bm.to_mesh(part_mesh)
        part_bm.free()

        part_obj = bpy.data.objects.new(part_name, part_mesh)
        part_obj.matrix_world = mesh_obj.matrix_world
        bpy.context.collection.objects.link(part_obj)
        part_names.append(part_name)

    # 删除原始 mesh object（已被拆分替代）
    bpy.data.objects.remove(mesh_obj, do_unlink=True)
    if mesh.users == 0:
        bpy.data.meshes.remove(mesh)

    return part_names


def main() -> None:
    argv = sys.argv
    if "--" not in argv:
        raise SystemExit("usage: blender --background --python glb_to_fbx.py -- <glb> <fbx> [--scale N]")
    args = argv[argv.index("--") + 1:]

    scale = 1.0
    if len(args) >= 4 and args[2] == "--scale":
        scale = float(args[3])
        args = args[:2] + args[4:]
    if len(args) != 2:
        raise SystemExit("expected <glb> <fbx> [--scale N], got %d args" % len(args))
    glb, out = args[0], args[1]

    # FBX 顶点单位 = 厘米。glb 顶点是「米数值」，scale 是「米->米倍数」。
    # Unity 对 UnitScaleFactor=1.0 的 FBX 默认按 1 单位 = 1 厘米导入，现网
    # 235 个 FBX 的顶点也全是「厘米数值」（如 M_OS_AC28_PC_Qipan_01.fbx 顶点
    # ±996 = 996 厘米 = 9.96 米）。所以烘焙时要 ×100 把「米数值」转成「厘米数值」，
    # 否则 Unity 会把米数值当厘米读、缩小 100 倍（2026-11-11 血泪：--scale
    # 14.224953 直接烘焙得到 ±8 米，Unity 读成 8 厘米显示太小）。
    scale *= 100.0

    bpy.ops.wm.read_factory_settings(use_empty=True)
    bpy.ops.import_scene.gltf(filepath=glb)

    meshes = [o for o in bpy.data.objects if o.type == "MESH"]
    if not meshes:
        raise SystemExit("no mesh in %s" % glb)

    # 超 65k 顶点拆分（在导出前主动拆，避免 Unity 导入时自动拆成 MeshPart）
    final_mesh_names = []
    for o in meshes:
        final_mesh_names.extend(split_mesh_by_verts(o))

    # 等比缩放烘焙到顶点坐标（混元输出是归一化单位模型，需放大到棋盘尺寸）。
    # 直接乘顶点坐标，法线方向不变（等比缩放）。用 matrix_world 保证局部坐标一致。
    if scale != 1.0:
        for o in bpy.data.objects:
            if o.type != "MESH":
                continue
            m = o.data
            for v in m.vertices:
                v.co *= scale
            m.update()

    # 导出所有 mesh（含层级）；局部坐标、不摆 anchor。
    bpy.ops.export_scene.fbx(
        filepath=out,
        use_selection=False,
        object_types={"MESH"},
        use_mesh_modifiers=True,
        mesh_smooth_type="OFF",     # 保留法线，不重算平滑
        use_tspace=False,           # 不烘焙切线（Unity 导入时算）
        path_mode="AUTO",
        axis_forward="-Z",          # Blender -Z forward -> glTF/Unity 常见约定
        axis_up="Y",                # FBX 用 Y-up（Unity 原生约定）
    )

    # 输出 mesh 名列表（供 restore_scene.py 解析，写 fileIDToRecycleName）
    print("GLB_TO_FBX_OK:", out)
    print("GLB_TO_FBX_MESHES:", ",".join(final_mesh_names))


if __name__ == "__main__":
    main()
