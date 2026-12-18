"""Gaussian Splatting `.ply` ↔ ZPLS Translator（A4 的第二个 Translator）。

规格：doc/plugin/EFFECT_PACKAGE_SPEC.md §4.2、doc/plugin/BLENDER_HOST_A4.md §9。
真源对照（只读参考，不复制代码）：`D:/blender/source/blender/io/ply/importer/
ply_import_gsplat.cc:55-119,182-195` 与 `D:/blender/source/blender/io/common/
IO_gsplat.hh:105-122`：

- 必需字段 `x,y,z / f_dc_0..2 / opacity / scale_0..2 / rot_0..3`；
- `opacity` 存的是 logit，解码 `sigmoid(x)`（`IO_gsplat.hh:114-117`）；
- `scale_*` 存的是 log-scale，Blender 解码成线性 scale 时用 `exp(x)`
  （`IO_gsplat.hh:118-121`）。**ZPLS 的 `ZSplatRecord.scale` 本身也存
  log-scale**（`zpls.py:62`、规格 §4.2），所以本 Translator 两个方向都
  原样搬运，`exp` 推迟到 `proxy_mesh.py` / 社区 `.splat` 写回时才做；
  不在这里多一次 `log(exp(x))` 往返，避免精度损失。
- `rot_0..3` 顺序是 **w,x,y,z**（`ply_import_gsplat.cc:111`），
  ZPLS 存 `xyzw`，两边显式互换并归一化。
- `f_rest_*` 是 **channel-major**：R 的全部系数，再 G，再 B
  （`ply_import_gsplat.cc:133-137,191-195`）。ZPLS `sh_rest` 数据段
  沿用同一种顺序（每 splat 内 R×N / G×N / B×N），所以这一段是纯字节搬运。
- `f_dc_*` 是 SH 的 L0 系数，显示色 = `0.5 + SH_C0 * f_dc`，
  `SH_C0 = 0.282094792`（Blender `gpu_shader_math_spherical_harmonics.bsl.hh:30`）。
  这里**不 clamp**：官方 f_dc 允许超出 [0,1]，clamp 会破坏
  `.ply -> ZPLS -> .ply` 往返；显示端的 clamp 由 `proxy_mesh._clamp01`
  与 `_byte()` 负责。

两种 profile：
- `gsplat`：官方 3DGS PLY，支持 0~3 阶 SH（f_rest 数量 0/9/24/45）；
  Blender 还支持 4 阶（72），但 ZPLS `_MAX_SH_DEGREE=3`，明确报错不静默截断。
- `pointcloud`：普通彩色点云 PLY（`red/green/blue` 或 `r/g/b`，
  可选 `alpha`、`scale_*`、`rot_*`），无高阶 SH。此 profile 里的
  `scale_*` 按**线性半径**解读，转成 ZPLS 的 log-scale。

支持 `ascii 1.0` / `binary_little_endian 1.0` / `binary_big_endian 1.0`，
标量属性类型 char/uchar/short/ushort/int/uint/float/double 及别名。
限制：只接受 `vertex` 为唯一非空元素、且属性全为标量的 PLY —— 3DGS
点云正是这种形态；带真实 face 列表的网格 PLY 明确报错，不做静默猜测。

纯 stdlib，不依赖 bpy / numpy / ZEngine DLL。
"""

from __future__ import annotations

import math
import os
import re
import struct
from dataclasses import dataclass, field
from typing import Any, Dict, List, Optional, Tuple

from .zpls import (
    ZPLS_FLAG_HAS_REST_SH, ZSplatCloud, ZSplatRecord, ZplsFormatError,
    normalize_quat,
)

SH_C0 = 0.28209479177387814
_EPS = 1.0e-6
_DEFAULT_LOG_SCALE = math.log(0.01)
_IDENTITY = (0.0, 0.0, 0.0, 1.0)
_MAX_HEADER_BYTES = 1 << 20

# PLY scalar type -> (struct code, byte size, is_integral)
PLY_SCALAR_TYPES: Dict[str, Tuple[str, int, bool]] = {
    "char": ("b", 1, True), "int8": ("b", 1, True),
    "uchar": ("B", 1, True), "uint8": ("B", 1, True),
    "short": ("h", 2, True), "int16": ("h", 2, True),
    "ushort": ("H", 2, True), "uint16": ("H", 2, True),
    "int": ("i", 4, True), "int32": ("i", 4, True),
    "uint": ("I", 4, True), "uint32": ("I", 4, True),
    "float": ("f", 4, False), "float32": ("f", 4, False),
    "double": ("d", 8, False), "float64": ("d", 8, False),
}

# f_rest 个数 -> SH degree（每个系数 3 个通道）
REST_TO_DEGREE = {0: 0, 9: 1, 24: 2, 45: 3}
DEGREE_TO_REST = {degree: count for count, degree in REST_TO_DEGREE.items()}


class PlyFormatError(ZplsFormatError):
    """PLY 头/数据不合法，或不是受支持的 3DGS / 彩色点云方言。"""


@dataclass
class PlyProperty:
    name: str
    type_name: str
    is_list: bool = False


@dataclass
class PlyElement:
    name: str
    count: int
    properties: List[PlyProperty] = field(default_factory=list)


@dataclass
class PlyHeader:
    format_name: str
    elements: List[PlyElement]
    data_offset: int

    @property
    def vertex(self) -> PlyElement:
        for element in self.elements:
            if element.name == "vertex":
                return element
        raise PlyFormatError("PLY has no `vertex` element")


def _clamp01(value: float) -> float:
    return max(0.0, min(1.0, float(value)))


def sigmoid(value: float) -> float:
    """数值稳定版 sigmoid（Blender IO_gsplat.hh:114-117 的公式）。"""
    value = float(value)
    if value >= 0.0:
        return 1.0 / (1.0 + math.exp(-value))
    exp_v = math.exp(value)
    return exp_v / (1.0 + exp_v)


def logit(alpha: float) -> float:
    alpha = min(max(float(alpha), _EPS), 1.0 - _EPS)
    return math.log(alpha / (1.0 - alpha))


def _find_header_end(data: bytes) -> int:
    """按**行**匹配 `end_header`，不用 `data.find(b"end_header")`。

    `comment` 行里出现 "end_header" 子串是完全合法的，子串匹配会把头部
    提前截断；同样要兼容 CRLF 与结尾没有换行的文件。头部扫描上限 1 MiB，
    避免对损坏的二进制文件做全量逐行扫描。
    """
    limit = min(len(data), _MAX_HEADER_BYTES)
    cursor = 0
    while cursor < limit:
        newline = data.find(b"\n", cursor, limit)
        stop = limit if newline < 0 else newline
        if data[cursor:stop].strip() == b"end_header":
            return stop + 1 if newline >= 0 else limit
        if newline < 0:
            break
        cursor = newline + 1
    raise PlyFormatError("PLY header has no `end_header` line")


def _parse_header(data: bytes) -> PlyHeader:
    data_offset = _find_header_end(data)
    try:
        text = data[:data_offset].decode("ascii")
    except UnicodeDecodeError as exc:
        raise PlyFormatError("PLY header is not ASCII") from exc
    lines = [line.strip() for line in text.splitlines() if line.strip()]
    if not lines or lines[0] != "ply":
        raise PlyFormatError("PLY must start with a `ply` line")

    format_name = ""
    elements: List[PlyElement] = []
    current: Optional[PlyElement] = None
    for line in lines[1:]:
        parts = line.split()
        keyword = parts[0]
        if keyword == "format":
            if len(parts) < 3:
                raise PlyFormatError("malformed `format` line")
            format_name = parts[1]
            if format_name not in ("ascii", "binary_little_endian", "binary_big_endian"):
                raise PlyFormatError("unsupported PLY format %r" % format_name)
            if parts[2] != "1.0":
                raise PlyFormatError("unsupported PLY version %r" % parts[2])
        elif keyword == "element":
            if len(parts) < 3:
                raise PlyFormatError("malformed `element` line")
            try:
                count = int(parts[2])
            except ValueError as exc:
                raise PlyFormatError("bad element count %r" % parts[2]) from exc
            if count < 0:
                raise PlyFormatError("negative element count")
            current = PlyElement(name=parts[1], count=count)
            elements.append(current)
        elif keyword == "property":
            if current is None:
                raise PlyFormatError("`property` before any `element`")
            if len(parts) >= 3 and parts[1] == "list":
                current.properties.append(PlyProperty(parts[-1], "list", True))
                continue
            if len(parts) < 3:
                raise PlyFormatError("malformed `property` line")
            type_name = parts[1].lower()
            if type_name not in PLY_SCALAR_TYPES:
                raise PlyFormatError("unsupported PLY property type %r" % parts[1])
            current.properties.append(PlyProperty(parts[2], type_name))
        # comment / obj_info / end_header are ignored.

    if not format_name:
        raise PlyFormatError("PLY header has no `format` line")
    header = PlyHeader(format_name, elements, data_offset)
    vertex = header.vertex
    if any(prop.is_list for prop in vertex.properties):
        raise PlyFormatError("list properties on `vertex` are not supported")
    for element in elements:
        if element is not vertex and element.count > 0:
            raise PlyFormatError(
                "PLY element %r has %d rows; only `vertex` is supported "
                "(mesh PLY with faces needs a separate importer)"
                % (element.name, element.count))
    return header


def _read_rows(data: bytes, header: PlyHeader) -> List[Tuple[float, ...]]:
    vertex = header.vertex
    count = vertex.count
    names = [prop.name for prop in vertex.properties]
    if len(names) != len(set(names)):
        raise PlyFormatError("duplicate `vertex` property names")
    body = data[header.data_offset:]

    if header.format_name == "ascii":
        lines = [line for line in body.decode("ascii", "replace").splitlines()
                 if line.strip()]
        if len(lines) < count:
            raise PlyFormatError("ascii PLY has fewer rows than the vertex count")
        rows = []
        for line in lines[:count]:
            tokens = line.split()
            if len(tokens) != len(names):
                raise PlyFormatError(
                    "ascii PLY row has %d values, header declares %d"
                    % (len(tokens), len(names)))
            try:
                rows.append(tuple(float(token) for token in tokens))
            except ValueError as exc:
                raise PlyFormatError("non-numeric ascii PLY value") from exc
        return rows

    endian = "<" if header.format_name == "binary_little_endian" else ">"
    codes = "".join(PLY_SCALAR_TYPES[prop.type_name][0]
                    for prop in vertex.properties)
    row_struct = struct.Struct(endian + codes)
    needed = row_struct.size * count
    if len(body) < needed:
        raise PlyFormatError(
            "binary PLY truncated: need %d bytes, got %d" % (needed, len(body)))
    return [row_struct.unpack_from(body, index * row_struct.size)
            for index in range(count)]


def _index(header: PlyHeader) -> Dict[str, int]:
    return {prop.name: i for i, prop in enumerate(header.vertex.properties)}


def _require(index: Dict[str, int], names: Tuple[str, ...], profile: str) -> None:
    missing = [name for name in names if name not in index]
    if missing:
        raise PlyFormatError(
            "%s PLY is missing required properties: %s"
            % (profile, ", ".join(missing)))


def _color_channel(value: float, type_name: str) -> float:
    if PLY_SCALAR_TYPES[type_name][2]:
        return _clamp01(float(value) / 255.0)
    return _clamp01(float(value))


def _decode_gsplat(rows, header: PlyHeader) -> ZSplatCloud:
    index = _index(header)
    _require(index, ("x", "y", "z", "f_dc_0", "f_dc_1", "f_dc_2", "opacity",
                     "scale_0", "scale_1", "scale_2",
                     "rot_0", "rot_1", "rot_2", "rot_3"), "3DGS")

    rest_names = [prop.name for prop in header.vertex.properties
                  if re.fullmatch(r"f_rest_\d+", prop.name)]
    rest_names.sort(key=lambda name: int(name.rsplit("_", 1)[1]))
    expected_numbers = list(range(len(rest_names)))
    if [int(name.rsplit("_", 1)[1]) for name in rest_names] != expected_numbers:
        raise PlyFormatError("f_rest_<i> indices are not contiguous from 0")
    if len(rest_names) not in REST_TO_DEGREE:
        raise PlyFormatError(
            "%d f_rest_* properties: expected 0/9/24/45 (SH degree 0..3); "
            "Blender supports degree 4 (72) but ZPLS does not" % len(rest_names))
    sh_degree = REST_TO_DEGREE[len(rest_names)]
    float32 = struct.Struct("<f")

    records: List[ZSplatRecord] = []
    rest_bytes = bytearray()
    for row in rows:
        # scale_* 在官方 PLY 里已经是 log-scale，ZPLS 也存 log-scale -> 原样搬运。
        # rot_0..3 是 wxyz，ZSplatRecord.rotation 是 xyzw -> 显式换序。
        records.append(ZSplatRecord(
            position=(float(row[index["x"]]), float(row[index["y"]]),
                      float(row[index["z"]])),
            scale=(float(row[index["scale_0"]]), float(row[index["scale_1"]]),
                   float(row[index["scale_2"]])),
            rotation=normalize_quat((
                float(row[index["rot_1"]]), float(row[index["rot_2"]]),
                float(row[index["rot_3"]]), float(row[index["rot_0"]]))),
            opacity=sigmoid(float(row[index["opacity"]])),
            sh_dc=tuple(0.5 + SH_C0 * float(row[index["f_dc_%d" % c]])
                        for c in range(3)),
        ))
        for name in rest_names:
            rest_bytes.extend(float32.pack(float(row[index[name]])))

    flags = ZPLS_FLAG_HAS_REST_SH if sh_degree > 0 else 0
    return ZSplatCloud(records=records, sh_degree=sh_degree,
                       flags=flags, sh_rest=bytes(rest_bytes))


def _decode_pointcloud(rows, header: PlyHeader) -> ZSplatCloud:
    index = _index(header)
    _require(index, ("x", "y", "z"), "pointcloud")
    color_keys = None
    for candidate in (("red", "green", "blue"), ("r", "g", "b")):
        if all(key in index for key in candidate):
            color_keys = candidate
            break
    if color_keys is None:
        raise PlyFormatError(
            "PLY is neither 3DGS nor a coloured point cloud: "
            "no f_dc_0..2 and no red/green/blue (or r/g/b)")

    alpha_key = next((key for key in ("alpha", "a") if key in index), None)
    prop_by_name = {prop.name: prop for prop in header.vertex.properties}
    has_scale = all(key in index for key in ("scale_0", "scale_1", "scale_2"))
    has_rot_wxyz = all(key in index for key in ("rot_0", "rot_1", "rot_2", "rot_3"))
    has_rot_xyzw = all(key in index for key in ("rot_x", "rot_y", "rot_z", "rot_w"))

    records = []
    for row in rows:
        sh_dc = tuple(_color_channel(row[index[key]],
                                     prop_by_name[key].type_name)
                      for key in color_keys)
        opacity = (_color_channel(row[index[alpha_key]],
                                  prop_by_name[alpha_key].type_name)
                   if alpha_key else 1.0)
        if has_scale:
            # pointcloud profile 的 scale_* 按线性半径解读；与 gsplat
            # profile（已是 log-scale）不同，不共用换算。
            scale = tuple(math.log(max(float(row[index["scale_%d" % i]]), _EPS))
                          for i in range(3))
        else:
            scale = (_DEFAULT_LOG_SCALE,) * 3
        if has_rot_wxyz:
            rotation = normalize_quat((
                float(row[index["rot_1"]]), float(row[index["rot_2"]]),
                float(row[index["rot_3"]]), float(row[index["rot_0"]])))
        elif has_rot_xyzw:
            rotation = normalize_quat(tuple(float(row[index[key]]) for key in
                                            ("rot_x", "rot_y", "rot_z", "rot_w")))
        else:
            rotation = _IDENTITY
        records.append(ZSplatRecord(
            position=(float(row[index["x"]]), float(row[index["y"]]),
                      float(row[index["z"]])),
            scale=scale, rotation=rotation, opacity=opacity, sh_dc=sh_dc))
    return ZSplatCloud(records=records, sh_degree=0, flags=0)


def from_ply_bytes(data: bytes) -> ZSplatCloud:
    header = _parse_header(data)
    rows = _read_rows(data, header)
    index = _index(header)
    profile = "gsplat" if "f_dc_0" in index else "pointcloud"
    if profile == "gsplat":
        return _decode_gsplat(rows, header)
    return _decode_pointcloud(rows, header)


def _ply_properties(cloud: ZSplatCloud) -> List[str]:
    rest_count = DEGREE_TO_REST[cloud.sh_degree]
    names = ["x", "y", "z", "nx", "ny", "nz"]
    names += ["f_dc_%d" % i for i in range(3)]
    names += ["f_rest_%d" % i for i in range(rest_count)]
    names += ["opacity", "scale_0", "scale_1", "scale_2",
              "rot_0", "rot_1", "rot_2", "rot_3"]
    return names


def to_gsplat_ply_bytes(cloud: ZSplatCloud, ascii_format: bool = False) -> bytes:
    """写出官方 3DGS 方言的 PLY（binary_little_endian 或 ascii 1.0）。

    `nx/ny/nz` 按官方头文件习惯写占位 0；`sh_rest` 按 channel-major 顺序
    展开成 `f_rest_<i>`。ZPLS 只写回官方 gsplat 方言 —— `pointcloud`
    profile 是**只导入**的兼容路径（核心只认 ZPLS，见规格 §4.2）。
    """
    if cloud.sh_degree not in DEGREE_TO_REST:
        raise PlyFormatError("unsupported sh_degree %d" % cloud.sh_degree)
    rest_count = DEGREE_TO_REST[cloud.sh_degree]
    expected_rest = cloud.count * rest_count * 4
    if len(cloud.sh_rest) != expected_rest:
        raise PlyFormatError(
            "sh_rest size mismatch: got %d, expect %d" %
            (len(cloud.sh_rest), expected_rest))

    names = _ply_properties(cloud)
    header_lines = [
        "ply",
        "format %s 1.0" % ("ascii" if ascii_format else "binary_little_endian"),
        "comment generated by ZEngine ZPLS Translator",
        "element vertex %d" % cloud.count,
    ]
    header_lines += ["property float %s" % name for name in names]
    header_lines.append("end_header")
    header_bytes = ("\n".join(header_lines) + "\n").encode("ascii")

    rows: List[Tuple[float, ...]] = []
    rest_values = struct.unpack("<%df" % (len(cloud.sh_rest) // 4), cloud.sh_rest) \
        if cloud.sh_rest else ()
    for index, rec in enumerate(cloud.records):
        # ZPLS 是 xyzw；官方 PLY 的 rot_0..3 是 wxyz，必须换序后再写。
        x, y, z, w = normalize_quat(rec.rotation)
        row: List[float] = [
            rec.position[0], rec.position[1], rec.position[2],
            0.0, 0.0, 0.0,
            (rec.sh_dc[0] - 0.5) / SH_C0,
            (rec.sh_dc[1] - 0.5) / SH_C0,
            (rec.sh_dc[2] - 0.5) / SH_C0,
        ]
        if rest_count:
            base = index * rest_count
            row.extend(rest_values[base:base + rest_count])
        row += [logit(rec.opacity),
                rec.scale[0], rec.scale[1], rec.scale[2],
                w, x, y, z]
        rows.append(tuple(row))

    if ascii_format:
        body = "".join(" ".join("%.9g" % value for value in row) + "\n"
                       for row in rows).encode("ascii")
    else:
        row_struct = struct.Struct("<%df" % len(names))
        body = b"".join(row_struct.pack(*row) for row in rows)
    return header_bytes + body


def load_ply(path: str) -> ZSplatCloud:
    with open(path, "rb") as handle:
        return from_ply_bytes(handle.read())


def save_gsplat_ply(cloud: ZSplatCloud, path: str,
                    ascii_format: bool = False) -> None:
    with open(path, "wb") as handle:
        handle.write(to_gsplat_ply_bytes(cloud, ascii_format))


def describe(path: str) -> Dict[str, Any]:
    """给宿主 UI 用的轻量探测：格式、profile、点数、SH 阶数。"""
    with open(path, "rb") as handle:
        data = handle.read()
    header = _parse_header(data)
    index = _index(header)
    rest_count = sum(1 for name in index if re.fullmatch(r"f_rest_\d+", name))
    return {
        "format": header.format_name,
        "profile": "gsplat" if "f_dc_0" in index else "pointcloud",
        "vertex_count": header.vertex.count,
        "property_count": len(header.vertex.properties),
        "sh_degree": REST_TO_DEGREE.get(rest_count),
        "bytes": os.path.getsize(path) if os.path.isfile(path) else len(data),
    }
