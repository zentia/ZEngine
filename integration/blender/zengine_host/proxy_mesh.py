"""ZPLS -> 代理 mesh 的纯数据转换（Tier C 写回前的宿主无关中间表示）。

这里刻意 **不依赖 bpy / mathutils / numpy**：四元数旋转用 stdlib 手写，
因此离线 harness 可以在没有 Blender 的机器上逐顶点对拍，也便于 A7
「同一 .zpls 在 Unity / Blender 显示一致」复用同一份公式。

两种代理形态：
- `quad`：每个 splat 一个 billboard 四边形（4 顶点 / 2 三角形），
  rotation 与 scale 决定朝向与尺寸，顶点色 = SH DC + opacity。
- `point`：每个 splat 一个孤立顶点，只有颜色，没有面。大点云用这个，
  避免 4 倍顶点膨胀（对照 Unity Mesh 的 UInt32 索引上限，见
  doc/plugin/BLENDER_HOST_A4.md §2）。
"""

from __future__ import annotations

import math
from dataclasses import dataclass, field
from typing import List, Tuple

from .zpls import ZSplatCloud, normalize_quat

_MAX_PROXY_SPLATS = 1_000_000
_MODES = ("quad", "point")

Vertex = Tuple[float, float, float]
Face = Tuple[int, int, int]
Color = Tuple[float, float, float, float]


@dataclass
class ProxyMesh:
    vertices: List[Vertex] = field(default_factory=list)
    faces: List[Face] = field(default_factory=list)
    colors: List[Color] = field(default_factory=list)
    splat_count: int = 0
    mode: str = "quad"

    def summary(self) -> str:
        return (f"{self.splat_count} splats -> {len(self.vertices)} verts / "
                f"{len(self.faces)} faces ({self.mode})")


def quat_rotate(q, v: Vertex) -> Vertex:
    """用归一化四元数 xyzw 旋转向量：v' = v + w*t + cross(q.xyz, t), t=2*cross(q,v)。"""
    qx, qy, qz, qw = normalize_quat(q)
    vx, vy, vz = v
    tx = 2.0 * (qy * vz - qz * vy)
    ty = 2.0 * (qz * vx - qx * vz)
    tz = 2.0 * (qx * vy - qy * vx)
    return (
        vx + qw * tx + qy * tz - qz * ty,
        vy + qw * ty + qz * tx - qx * tz,
        vz + qw * tz + qx * ty - qy * tx,
    )


def _clamp01(value: float) -> float:
    return max(0.0, min(1.0, float(value)))


def build_proxy_mesh(cloud: ZSplatCloud, mode: str = "quad",
                     size_scale: float = 1.0) -> ProxyMesh:
    if mode not in _MODES:
        raise ValueError(f"unknown proxy mode {mode!r} (want {_MODES})")
    if cloud.count > _MAX_PROXY_SPLATS:
        raise ValueError(
            f"{cloud.count} splats exceeds proxy cap {_MAX_PROXY_SPLATS}; "
            "downsample before importing")
    if not math.isfinite(size_scale) or size_scale <= 0.0:
        raise ValueError("size_scale must be a positive finite number")

    result = ProxyMesh(splat_count=cloud.count, mode=mode)
    for rec in cloud.records:
        rgba = (_clamp01(rec.sh_dc[0]), _clamp01(rec.sh_dc[1]),
                _clamp01(rec.sh_dc[2]), _clamp01(rec.opacity))
        if mode == "point":
            result.vertices.append(tuple(float(v) for v in rec.position))
            result.colors.append(rgba)
            continue

        cx, cy, cz = (float(v) for v in rec.position)
        sx = math.exp(float(rec.scale[0])) * size_scale
        sy = math.exp(float(rec.scale[1])) * size_scale
        u = quat_rotate(rec.rotation, (sx, 0.0, 0.0))
        v = quat_rotate(rec.rotation, (0.0, sy, 0.0))
        base = len(result.vertices)
        result.vertices.extend((
            (cx - u[0] - v[0], cy - u[1] - v[1], cz - u[2] - v[2]),
            (cx + u[0] - v[0], cy + u[1] - v[1], cz + u[2] - v[2]),
            (cx + u[0] + v[0], cy + u[1] + v[1], cz + u[2] + v[2]),
            (cx - u[0] + v[0], cy - u[1] + v[1], cz - u[2] + v[2]),
        ))
        result.colors.extend((rgba, rgba, rgba, rgba))
        result.faces.append((base, base + 1, base + 2))
        result.faces.append((base, base + 2, base + 3))
    return result
