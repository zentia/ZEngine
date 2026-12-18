"""最小 bpy / bpy_extras 假模块：让 add-on 在没有 Blender 的机器上可测。

只实现 operators.py 实际用到的表面，任何新用到的 API 都会在这里报错，
从而逼迫我们注意到「又依赖了一个宿主 API」。真实 Blender 内的验证另见
integration/blender/README.md，本文件不冒充 bpy 的完整实现。
"""

from __future__ import annotations

import os
import sys
import types


class FakeColorDatum:
    def __init__(self):
        self.color = (0.0, 0.0, 0.0, 1.0)


class FakeAttributeData:
    def __init__(self):
        self._items = []

    def __getitem__(self, index):
        while len(self._items) <= index:
            self._items.append(FakeColorDatum())
        return self._items[index]

    def __len__(self):
        return len(self._items)


class FakeColorAttribute:
    def __init__(self, name, type, domain):
        self.name = name
        self.type = type
        self.domain = domain
        self.data = FakeAttributeData()


class FakeColorAttributes:
    def __init__(self):
        self.items = []

    def new(self, name, type, domain):
        attr = FakeColorAttribute(name, type, domain)
        self.items.append(attr)
        return attr


class FakeMesh:
    def __init__(self, name=""):
        self.name = name
        self.vertices = []
        self.polygons = []
        self.materials = []
        self.color_attributes = FakeColorAttributes()
        self.updated = False

    def from_pydata(self, vertices, edges, faces):
        self.vertices = list(vertices)
        self.polygons = list(faces)

    def update(self):
        self.updated = True


class FakeNode:
    def __init__(self, bl_idname):
        self.bl_idname = bl_idname
        self.attribute_name = ""
        self.outputs = {"Color": object(), "Alpha": object()}
        self.inputs = {}


class FakeBsdf:
    def __init__(self):
        self.inputs = {"Base Color": object(), "Alpha": object()}


class FakeNodes(dict):
    def __init__(self):
        super().__init__()
        self["Principled BSDF"] = FakeBsdf()
        self.created = []

    def new(self, bl_idname):
        node = FakeNode(bl_idname)
        self.created.append(node)
        return node


class FakeLinks:
    def __init__(self):
        self.links = []

    def new(self, out_socket, in_socket):
        self.links.append((out_socket, in_socket))


class FakeNodeTree:
    def __init__(self):
        self.nodes = FakeNodes()
        self.links = FakeLinks()


class FakeMaterial:
    def __init__(self, name=""):
        self.name = name
        self.use_nodes = False
        self.node_tree = FakeNodeTree()


class FakeObject:
    def __init__(self, name="", data=None):
        self.name = name
        self.data = data


class FakeObjectCollection:
    def __init__(self):
        self.linked = []

    def link(self, obj):
        self.linked.append(obj)


class FakeCollection:
    def __init__(self):
        self.objects = FakeObjectCollection()


class FakeIDCollection:
    def __init__(self, factory):
        self.factory = factory
        self.items = []

    def new(self, *args, **kwargs):
        obj = self.factory(*args, **kwargs)
        self.items.append(obj)
        return obj


class FakeData:
    def __init__(self):
        self.meshes = FakeIDCollection(FakeMesh)
        self.materials = FakeIDCollection(FakeMaterial)
        self.objects = FakeIDCollection(FakeObject)


class FakeMenu:
    def __init__(self):
        self.items = []

    def append(self, fn):
        self.items.append(fn)

    def remove(self, fn):
        self.items.remove(fn)


class FakeOperator:
    def report(self, levels, message):
        self.last_report = (set(levels), message)


class FakeImportHelper:
    pass


class FakeUtils:
    def __init__(self):
        self.registered = []

    def register_class(self, cls):
        self.registered.append(cls)

    def unregister_class(self, cls):
        self.registered.remove(cls)


def _property(**kwargs):
    return None


def install_fake_bpy():
    bpy = types.ModuleType("bpy")
    bpy.__path__ = []
    props = types.ModuleType("bpy.props")
    for name in ("StringProperty", "EnumProperty", "FloatProperty",
                 "BoolProperty", "IntProperty"):
        setattr(props, name, _property)
    bpy.props = props
    bpy.types = types.SimpleNamespace(
        Operator=FakeOperator, TOPBAR_MT_file_import=FakeMenu())
    bpy.utils = FakeUtils()
    bpy.path = types.SimpleNamespace(basename=os.path.basename)
    bpy.data = FakeData()
    bpy.context = types.SimpleNamespace(collection=FakeCollection())

    extras = types.ModuleType("bpy_extras")
    extras.__path__ = []
    io_utils = types.ModuleType("bpy_extras.io_utils")
    io_utils.ImportHelper = FakeImportHelper
    extras.io_utils = io_utils

    sys.modules["bpy"] = bpy
    sys.modules["bpy.props"] = props
    sys.modules["bpy_extras"] = extras
    sys.modules["bpy_extras.io_utils"] = io_utils
    return bpy


def reset_fake_bpy():
    bpy = sys.modules["bpy"]
    bpy.data = FakeData()
    bpy.context = types.SimpleNamespace(collection=FakeCollection())
    bpy.types.TOPBAR_MT_file_import = FakeMenu()
    bpy.utils = FakeUtils()
    return bpy
