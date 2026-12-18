"""ZPLS / 社区 .splat 的纯 stdlib 读写与 Translator（A4 Tier C 数据线）。

规格来源：doc/plugin/EFFECT_PACKAGE_SPEC.md §4.2。核心只读 ZPLS；社区
`.splat` 在本模块里转换，官方 3DGS `.ply` / 彩色点云 `.ply` 由
`zply.py` 的 Translator 转换，`load_splat_cloud` 统一按扩展名分派。

★ 规格修订（实现时发现三处自相矛盾，规格已同步）：
  1) ZSplatHeader 写成 `reserved[2]` 但注释 32 bytes（实际 40）
     -> 改为 `reserved[1]` = 32 B。
  2) ZSplatRecord 写成 `padding[1]` 但注释 64 bytes（实际 60）
     -> 改为 `padding[2]` = 64 B（16 个 float，正好 4 个 16B 对齐块，
        可零拷贝上传 SSBO / instance attribute）。
  3) magic 写成 `0x53504C5A "ZPLS"`，但 uint32 以 little-endian 落盘时
     字节是 b"ZLPS"。这里让文件头字面就是 b"ZPLS"（LE 整数 0x534C505A），
     便于十六进制排障，也和格式名一致。

本模块不依赖 bpy、不依赖 ZEngine DLL、不碰 GPU，可在任意 Python 3.8+
里 import。字节布局用模块级 assert 锁死，ABI 漂移立刻报错。
"""

from __future__ import annotations

import math
import os
import struct
from dataclasses import dataclass, field
from typing import List, Tuple

ZPLS_MAGIC = 0x534C505A  # little-endian uint32 of the literal b"ZPLS"
ZPLS_VERSION = 1
ZPLS_HEADER_SIZE = 32
ZPLS_RECORD_SIZE = 64
COMMUNITY_SPLAT_RECORD_SIZE = 32

ZPLS_FLAG_HAS_REST_SH = 1 << 0
ZPLS_FLAG_HAS_SORT_KEY = 1 << 1
_ZPLS_KNOWN_FLAGS = ZPLS_FLAG_HAS_REST_SH | ZPLS_FLAG_HAS_SORT_KEY

_MAX_SH_DEGREE = 3
_MAX_SPLATS = 20_000_000
_EPS = 1.0e-6

# magic, version, count, sh_degree, flags, reserved[1]
_HEADER = struct.Struct("<IIQIIQ")
# 3 position + 3 log-scale + 4 rotation(xyzw) + 1 opacity + 3 sh_dc + 2 padding
_RECORD = struct.Struct("<16f")
# 3 position + 3 scale + 4 rgba + 4 rotation(uint8 wxyz)
_COMMUNITY = struct.Struct("<6f8B")

assert _HEADER.size == ZPLS_HEADER_SIZE, _HEADER.size
assert _RECORD.size == ZPLS_RECORD_SIZE, _RECORD.size
assert _COMMUNITY.size == COMMUNITY_SPLAT_RECORD_SIZE, _COMMUNITY.size


class ZplsFormatError(ValueError):
    """文件不是合法 ZPLS / 社区 .splat，或已损坏。"""


@dataclass(frozen=True)
class ZSplatRecord:
    position: Tuple[float, float, float]
    scale: Tuple[float, float, float]       # log-scale
    rotation: Tuple[float, float, float, float]  # quaternion xyzw, normalised
    opacity: float                          # 已过 sigmoid
    sh_dc: Tuple[float, float, float]       # RGB DC 项


@dataclass
class ZSplatCloud:
    records: List[ZSplatRecord] = field(default_factory=list)
    sh_degree: int = 0
    flags: int = 0
    sh_rest: bytes = b""                    # 高阶 SH，数据段尾部

    @property
    def count(self) -> int:
        return len(self.records)


def sh_rest_coeffs(sh_degree: int) -> int:
    """除 DC 之外的 SH 系数个数：(degree+1)^2 - 1。"""
    if sh_degree < 0 or sh_degree > _MAX_SH_DEGREE:
        raise ZplsFormatError(f"unsupported sh_degree {sh_degree}")
    return (sh_degree + 1) * (sh_degree + 1) - 1


def _pack_record(rec: ZSplatRecord) -> bytes:
    return _RECORD.pack(
        rec.position[0], rec.position[1], rec.position[2],
        rec.scale[0], rec.scale[1], rec.scale[2],
        rec.rotation[0], rec.rotation[1], rec.rotation[2], rec.rotation[3],
        rec.opacity,
        rec.sh_dc[0], rec.sh_dc[1], rec.sh_dc[2],
        0.0, 0.0,
    )


def to_zpls_bytes(cloud: ZSplatCloud) -> bytes:
    count = cloud.count
    rest = b""
    flags = cloud.flags
    if cloud.sh_degree > 0:
        expected = count * sh_rest_coeffs(cloud.sh_degree) * 3 * 4
        if len(cloud.sh_rest) != expected:
            raise ZplsFormatError(
                f"sh_rest size mismatch: got {len(cloud.sh_rest)}, "
                f"expect {expected} for sh_degree={cloud.sh_degree}")
        rest = cloud.sh_rest
        flags |= ZPLS_FLAG_HAS_REST_SH
    else:
        flags &= ~ZPLS_FLAG_HAS_REST_SH
    header = _HEADER.pack(ZPLS_MAGIC, ZPLS_VERSION, count,
                          cloud.sh_degree, flags, 0)
    return header + b"".join(_pack_record(r) for r in cloud.records) + rest


def from_zpls_bytes(data: bytes) -> ZSplatCloud:
    if len(data) < ZPLS_HEADER_SIZE:
        raise ZplsFormatError("ZPLS file shorter than its 32-byte header")
    magic, version, count, sh_degree, flags, _reserved = _HEADER.unpack_from(data, 0)
    if magic != ZPLS_MAGIC:
        raise ZplsFormatError(f"bad ZPLS magic 0x{magic:08X}")
    if version != ZPLS_VERSION:
        raise ZplsFormatError(f"unsupported ZPLS version {version}")
    if count > _MAX_SPLATS:
        raise ZplsFormatError(f"splat count {count} exceeds safety cap")
    if sh_degree > _MAX_SH_DEGREE:
        raise ZplsFormatError(f"unsupported sh_degree {sh_degree}")
    if flags & ~_ZPLS_KNOWN_FLAGS:
        raise ZplsFormatError(f"unknown ZPLS flags 0x{flags:X}")

    rest_bytes = count * sh_rest_coeffs(sh_degree) * 3 * 4
    expected = ZPLS_HEADER_SIZE + count * ZPLS_RECORD_SIZE + rest_bytes
    if len(data) != expected:
        raise ZplsFormatError(
            f"ZPLS size mismatch: got {len(data)}, expect {expected} "
            f"for count={count} sh_degree={sh_degree}")
    if sh_degree > 0 and not (flags & ZPLS_FLAG_HAS_REST_SH):
        raise ZplsFormatError("sh_degree > 0 but HAS_REST_SH flag is not set")

    records = []
    offset = ZPLS_HEADER_SIZE
    for _ in range(count):
        f = _RECORD.unpack_from(data, offset)
        offset += ZPLS_RECORD_SIZE
        records.append(ZSplatRecord(
            position=(f[0], f[1], f[2]),
            scale=(f[3], f[4], f[5]),
            rotation=(f[6], f[7], f[8], f[9]),
            opacity=f[10],
            sh_dc=(f[11], f[12], f[13]),
        ))
    rest = data[offset:]
    return ZSplatCloud(records=records, sh_degree=sh_degree,
                       flags=flags, sh_rest=rest)


def normalize_quat(q) -> Tuple[float, float, float, float]:
    length = math.sqrt(sum(float(v) * float(v) for v in q))
    if length < _EPS:
        return (0.0, 0.0, 0.0, 1.0)
    return tuple(float(v) / length for v in q)  # type: ignore[return-value]


def from_community_splat_bytes(data: bytes) -> ZSplatCloud:
    """社区 .splat（antimatter15 约定）：每 splat 32 B，无文件头。

    3×f32 position / 3×f32 scale / 4×u8 RGBA / 4×u8 四元数(wxyz)，
    四元数编码为 round(q*128)+128，解码为 b/128 - 1。
    """
    if len(data) < COMMUNITY_SPLAT_RECORD_SIZE or \
            len(data) % COMMUNITY_SPLAT_RECORD_SIZE != 0:
        raise ZplsFormatError(
            f"community .splat size {len(data)} is not a multiple of 32")
    count = len(data) // COMMUNITY_SPLAT_RECORD_SIZE
    if count > _MAX_SPLATS:
        raise ZplsFormatError(f"splat count {count} exceeds safety cap")

    records = []
    for index in range(count):
        f = _COMMUNITY.unpack_from(data, index * COMMUNITY_SPLAT_RECORD_SIZE)
        pos = (f[0], f[1], f[2])
        linear_scale = (f[3], f[4], f[5])
        rgba = f[6:10]
        rot_bytes = f[10:14]
        # log-scale：ZPLS 存指数，避免负值/零值丢失语义
        scale = tuple(math.log(max(float(s), _EPS)) for s in linear_scale)
        w, x, y, z = (b / 128.0 - 1.0 for b in rot_bytes)
        rotation = normalize_quat((x, y, z, w))
        sh_dc = (rgba[0] / 255.0, rgba[1] / 255.0, rgba[2] / 255.0)
        records.append(ZSplatRecord(pos, scale, rotation,
                                    rgba[3] / 255.0, sh_dc))
    return ZSplatCloud(records=records, sh_degree=0, flags=0)


def to_community_splat_bytes(cloud: ZSplatCloud) -> bytes:
    if cloud.sh_degree != 0:
        raise ZplsFormatError("community .splat cannot carry higher-order SH")

    def _byte(value: float) -> int:
        return max(0, min(255, int(round(value * 255.0))))

    def _quat_byte(value: float) -> int:
        return max(0, min(255, int(round((value + 1.0) * 128.0))))

    chunks = []
    for rec in cloud.records:
        x, y, z, w = normalize_quat(rec.rotation)
        scale = tuple(math.exp(float(s)) for s in rec.scale)
        chunks.append(_COMMUNITY.pack(
            rec.position[0], rec.position[1], rec.position[2],
            scale[0], scale[1], scale[2],
            _byte(rec.sh_dc[0]), _byte(rec.sh_dc[1]), _byte(rec.sh_dc[2]),
            _byte(rec.opacity),
            _quat_byte(w), _quat_byte(x), _quat_byte(y), _quat_byte(z),
        ))
    return b"".join(chunks)


def load_splat_cloud(path: str) -> ZSplatCloud:
    """按扩展名分派：.zpls / .splat / .ply。"""
    with open(path, "rb") as handle:
        data = handle.read()
    ext = os.path.splitext(path)[1].lower()
    if ext == ".zpls":
        return from_zpls_bytes(data)
    if ext == ".splat":
        return from_community_splat_bytes(data)
    if ext == ".ply":
        # 延迟 import：zply 依赖本模块，避免模块级循环。
        from .zply import from_ply_bytes
        return from_ply_bytes(data)
    raise ZplsFormatError(
        f"unsupported splat extension {ext!r} (want .zpls / .splat / .ply)")


def save_zpls(cloud: ZSplatCloud, path: str) -> None:
    with open(path, "wb") as handle:
        handle.write(to_zpls_bytes(cloud))


def save_splat_cloud(cloud: ZSplatCloud, path: str,
                     ascii_ply: bool = False) -> None:
    """按扩展名写回：.zpls / .splat / .ply（.ply 走官方 3DGS 方言）。"""
    ext = os.path.splitext(path)[1].lower()
    if ext == ".zpls":
        data = to_zpls_bytes(cloud)
    elif ext == ".splat":
        data = to_community_splat_bytes(cloud)
    elif ext == ".ply":
        from .zply import to_gsplat_ply_bytes
        data = to_gsplat_ply_bytes(cloud, ascii_format=ascii_ply)
    else:
        raise ZplsFormatError(
            f"unsupported splat extension {ext!r} (want .zpls / .splat / .ply)")
    with open(path, "wb") as handle:
        handle.write(data)
