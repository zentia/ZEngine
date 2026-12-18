"""ZEngine Host — Blender add-on（A4 / Tier C 纯数据回写）。

分发：Blender 4.2+ 读同目录的 `blender_manifest.toml`（extension）；
Blender 3.6~4.1 读下面的 `bl_info`（legacy add-on）。两者共用同一份代码。
"""

bl_info = {
    "name": "ZEngine Host — Splat Data Line",
    "author": "ZEngine",
    "version": (0, 1, 0),
    "blender": (3, 6, 0),
    "location": "File > Import > ZEngine Splat (.zpls / .splat / .ply)",
    "description": "Import ZPLS / community .splat / 3DGS .ply as a proxy mesh + vertex-colour material",
    "category": "Import-Export",
}

from . import operators  # noqa: E402  (Blender 约定：bl_info 必须在最前)


def register():
    operators.register()


def unregister():
    operators.unregister()
