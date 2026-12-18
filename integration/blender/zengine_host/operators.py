"""Blender 侧的导入 Operator：解析 -> 代理 mesh -> 顶点色材质 -> 挂到当前集合。

对照 Unity 的 ScriptedImporter（见 doc/plugin/BLENDER_HOST_A4.md §2）：
Unity 在 `OnImportAsset(ctx)` 里 `new Mesh()` 然后 `ctx.AddObjectToAsset` /
`SetMainObject` 交给 AssetDatabase 落库；Blender 在这里用
`bpy.data.meshes.new` / `objects.new` / `collection.objects.link` 交给
blend 文件管理。两者都**只创建宿主原生对象**，插件不接管资产数据库、
场景图、Undo 与序列化格式（ZHOST_ABI_SPEC.md §11）。
"""

from __future__ import annotations

import os

import bpy
from bpy.props import EnumProperty, FloatProperty, StringProperty
from bpy_extras.io_utils import ImportHelper

from .proxy_mesh import build_proxy_mesh
from .zhost_ctypes import HostSession
from .zpls import ZplsFormatError, load_splat_cloud

COLOR_ATTRIBUTE_NAME = "ZEngineColor"


class ZENGINE_OT_import_splat(bpy.types.Operator, ImportHelper):
    bl_idname = "zengine.import_splat"
    bl_label = "ZEngine Splat (.zpls / .splat / .ply)"
    bl_options = {"REGISTER", "UNDO"}

    filename_ext = ".zpls"
    filter_glob: StringProperty = StringProperty(
        default="*.zpls;*.splat;*.ply", options={"HIDDEN"})

    proxy_mode: EnumProperty = EnumProperty(
        name="Proxy",
        description="How each splat is represented in the Blender mesh",
        items=(("QUAD", "Billboard quads", "4 vertices / 2 faces per splat"),
               ("POINT", "Point cloud", "1 isolated vertex per splat")),
        default="QUAD",
    )
    size_scale: FloatProperty = FloatProperty(
        name="Size Scale", description="Multiplier applied to the splat extents",
        default=1.0, min=0.0001, max=1000.0,
    )

    def execute(self, context):
        try:
            cloud = load_splat_cloud(self.filepath)
        except (OSError, ZplsFormatError) as exc:
            self.report({"ERROR"}, f"ZEngine: cannot read splat file: {exc}")
            return {"CANCELLED"}

        mode = "point" if self.proxy_mode == "POINT" else "quad"
        try:
            proxy = build_proxy_mesh(cloud, mode=mode, size_scale=self.size_scale)
        except ValueError as exc:
            self.report({"ERROR"}, f"ZEngine: {exc}")
            return {"CANCELLED"}

        name = os.path.splitext(bpy.path.basename(self.filepath))[0] or "ZEngineSplat"
        mesh = bpy.data.meshes.new(name)
        mesh.from_pydata(proxy.vertices, [], proxy.faces)
        mesh.update()
        _write_vertex_colors(mesh, proxy.colors)
        mesh.materials.append(_make_material(name))

        obj = bpy.data.objects.new(name, mesh)
        collection = getattr(context, "collection", None)
        if collection is None:
            collection = bpy.context.collection
        collection.objects.link(obj)

        with HostSession() as session:
            host_status = session.describe()
        self.report({"INFO"}, f"ZEngine: {proxy.summary()} | ZHost: {host_status}")
        return {"FINISHED"}


def _write_vertex_colors(mesh, colors) -> None:
    # color_attributes 是 Blender 3.2+ 的 API；POINT domain 让 quad 与
    # point 两种模式共用一套逐顶点颜色写入逻辑。
    attr = mesh.color_attributes.new(
        name=COLOR_ATTRIBUTE_NAME, type="FLOAT_COLOR", domain="POINT")
    for index, rgba in enumerate(colors):
        attr.data[index].color = rgba


def _make_material(name):
    material = bpy.data.materials.new(name=f"{name}_ZEngine")
    material.use_nodes = True
    nodes = material.node_tree.nodes
    links = material.node_tree.links
    bsdf = nodes.get("Principled BSDF")
    attribute = nodes.new("ShaderNodeAttribute")
    attribute.attribute_name = COLOR_ATTRIBUTE_NAME
    if bsdf is not None:
        if "Color" in attribute.outputs and "Base Color" in bsdf.inputs:
            links.new(attribute.outputs["Color"], bsdf.inputs["Base Color"])
        if "Alpha" in attribute.outputs and "Alpha" in bsdf.inputs:
            links.new(attribute.outputs["Alpha"], bsdf.inputs["Alpha"])
    # 3.x 用 blend_method，4.2+ 用 surface_render_method；不猜版本，按属性存在与否设置。
    for prop, value in (("surface_render_method", "DITHERED"),
                        ("blend_method", "BLEND")):
        if hasattr(material, prop):
            try:
                setattr(material, prop, value)
            except (AttributeError, TypeError, ValueError):
                pass
    return material


def menu_func_import(self, context):
    self.layout.operator(ZENGINE_OT_import_splat.bl_idname,
                         text="ZEngine Splat (.zpls / .splat / .ply)")


def register() -> None:
    bpy.utils.register_class(ZENGINE_OT_import_splat)
    bpy.types.TOPBAR_MT_file_import.append(menu_func_import)


def unregister() -> None:
    bpy.types.TOPBAR_MT_file_import.remove(menu_func_import)
    bpy.utils.unregister_class(ZENGINE_OT_import_splat)
