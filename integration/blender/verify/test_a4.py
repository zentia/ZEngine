"""A4 离线验收：无 Blender、无 GPU、无需 C++ 编译。

    python -m unittest discover -s integration/blender/verify -v

用 fake_bpy 注入最小宿主表面，验证：
  ZPLS 二进制布局 / 错误路径 -> 社区 .splat Translator -> 代理 mesh
  -> Blender Operator 写回 mesh+材质 -> ZHost 会话（native 或降级）。
"""

from __future__ import annotations

import ctypes
import math
import os
import struct
import sys
import tempfile
import unittest
from unittest import mock

HERE = os.path.dirname(os.path.abspath(__file__))
BLENDER_ROOT = os.path.dirname(HERE)
sys.path.insert(0, BLENDER_ROOT)
sys.path.insert(0, HERE)

import fake_bpy  # noqa: E402

fake_bpy.install_fake_bpy()

import zengine_host  # noqa: E402
from zengine_host import operators, proxy_mesh, zhost_ctypes, zpls, zply  # noqa: E402


def make_record(index=0):
    return zpls.ZSplatRecord(
        position=(float(index), 2.0 * index, 3.0 * index),
        scale=(math.log(0.5), math.log(0.25), 0.0),
        rotation=(0.0, 0.0, 0.0, 1.0),
        opacity=0.75,
        sh_dc=(0.25, 0.5, 1.0),
    )


def make_cloud(count=2):
    return zpls.ZSplatCloud(records=[make_record(i) for i in range(count)])


GSPLAT_BASE_NAMES = (
    "x", "y", "z", "nx", "ny", "nz", "f_dc_0", "f_dc_1", "f_dc_2",
    "opacity", "scale_0", "scale_1", "scale_2",
    "rot_0", "rot_1", "rot_2", "rot_3",
)


def gsplat_properties(rest_count=0):
    names = list(GSPLAT_BASE_NAMES[:9])
    names += ["f_rest_%d" % i for i in range(rest_count)]
    names += list(GSPLAT_BASE_NAMES[9:])
    return ["property float %s" % name for name in names]


def gsplat_row(position=(0.0, 0.0, 0.0), f_dc=(0.0, 0.0, 0.0),
               opacity_logit=0.0, log_scale=(-2.0, -3.0, -1.0),
               quat_wxyz=(1.0, 0.0, 0.0, 0.0), rest=()):
    return (list(position) + [0.0, 0.0, 0.0] + list(f_dc) +
            list(rest) + [opacity_logit] + list(log_scale) + list(quat_wxyz))


def make_ply(property_lines, rows=(), fmt="binary_little_endian",
             comments=(), tail_lines=(), vertex_count=None):
    """按官方 PLY 头语法拼一个只有 `vertex` 的最小测试样本。"""
    lines = ["ply", "format %s 1.0" % fmt]
    lines += list(comments)
    lines.append("element vertex %d" %
                 (len(rows) if vertex_count is None else vertex_count))
    lines += list(property_lines)
    lines += list(tail_lines)
    lines.append("end_header")
    header = ("\n".join(lines) + "\n").encode("ascii")
    if not rows:
        return header
    if fmt == "ascii":
        body = "".join(" ".join("%.17g" % float(value) for value in row) + "\n"
                       for row in rows).encode("ascii")
        return header + body
    endian = "<" if fmt == "binary_little_endian" else ">"
    codes = "".join(zply.PLY_SCALAR_TYPES[line.split()[1].lower()][0]
                    for line in property_lines)
    row_struct = struct.Struct(endian + codes)
    return header + b"".join(row_struct.pack(*row) for row in rows)


class TestLayout(unittest.TestCase):
    def test_zpls_header_is_32_bytes(self):
        self.assertEqual(zpls._HEADER.size, 32)
        self.assertEqual(zpls.ZPLS_HEADER_SIZE, 32)

    def test_zpls_record_is_64_bytes(self):
        self.assertEqual(zpls._RECORD.size, 64)
        self.assertEqual(zpls.ZPLS_RECORD_SIZE, 64)

    def test_community_record_is_32_bytes(self):
        self.assertEqual(zpls._COMMUNITY.size, 32)

    def test_ctypes_struct_layouts_match_native(self):
        self.assertEqual(ctypes.sizeof(zhost_ctypes.ZHostDesc), 176)
        self.assertEqual(ctypes.sizeof(zhost_ctypes.ZCapabilities), 32)
        self.assertEqual(ctypes.sizeof(zhost_ctypes.ZHostDeviceHandles), 72)
        self.assertEqual(ctypes.sizeof(zhost_ctypes.ZHostDiag), 32)


class TestZpls(unittest.TestCase):
    def test_dc_roundtrip(self):
        cloud = make_cloud(3)
        restored = zpls.from_zpls_bytes(zpls.to_zpls_bytes(cloud))
        self.assertEqual(restored.count, 3)
        self.assertEqual(restored.sh_degree, 0)
        for original, back in zip(cloud.records, restored.records):
            # 记录是 f32；float64 原值经 struct 量化后必然有 1 ulp 差。
            for field in ("position", "scale", "rotation", "sh_dc"):
                for a, b in zip(getattr(original, field), getattr(back, field)):
                    self.assertAlmostEqual(a, b, places=5)
            self.assertAlmostEqual(original.opacity, back.opacity, places=5)

    def test_header_bytes(self):
        data = zpls.to_zpls_bytes(make_cloud(2))
        self.assertEqual(data[:4], b"ZPLS")
        self.assertEqual(struct.unpack_from("<I", data, 4)[0], 1)
        self.assertEqual(struct.unpack_from("<Q", data, 8)[0], 2)
        self.assertEqual(struct.unpack_from("<I", data, 16)[0], 0)
        self.assertEqual(data[24:32], b"\x00" * 8)
        self.assertEqual(len(data), 32 + 2 * 64)

    def test_sh_rest_roundtrip(self):
        rest = bytes(range(72))
        cloud = zpls.ZSplatCloud(records=[make_record(0), make_record(1)],
                                 sh_degree=1, sh_rest=rest)
        restored = zpls.from_zpls_bytes(zpls.to_zpls_bytes(cloud))
        self.assertEqual(restored.sh_degree, 1)
        self.assertEqual(restored.sh_rest, rest)
        self.assertTrue(restored.flags & zpls.ZPLS_FLAG_HAS_REST_SH)

    def test_sh_rest_coeff_formula(self):
        self.assertEqual(zpls.sh_rest_coeffs(0), 0)
        self.assertEqual(zpls.sh_rest_coeffs(1), 3)
        self.assertEqual(zpls.sh_rest_coeffs(2), 8)
        self.assertEqual(zpls.sh_rest_coeffs(3), 15)

    def test_empty_cloud(self):
        cloud = zpls.ZSplatCloud()
        self.assertEqual(len(zpls.to_zpls_bytes(cloud)), 32)
        self.assertEqual(zpls.from_zpls_bytes(zpls.to_zpls_bytes(cloud)).count, 0)

    def test_reject_short_header(self):
        with self.assertRaises(zpls.ZplsFormatError):
            zpls.from_zpls_bytes(b"ZPLS")

    def test_reject_bad_magic(self):
        data = bytearray(zpls.to_zpls_bytes(make_cloud(1)))
        struct.pack_into("<I", data, 0, 0xDEADBEEF)
        with self.assertRaisesRegex(zpls.ZplsFormatError, "magic"):
            zpls.from_zpls_bytes(bytes(data))

    def test_reject_bad_version(self):
        data = bytearray(zpls.to_zpls_bytes(make_cloud(1)))
        struct.pack_into("<I", data, 4, 2)
        with self.assertRaisesRegex(zpls.ZplsFormatError, "version"):
            zpls.from_zpls_bytes(bytes(data))

    def test_reject_count_overflow(self):
        data = bytearray(zpls.to_zpls_bytes(make_cloud(1)))
        struct.pack_into("<Q", data, 8, 25_000_000)
        with self.assertRaisesRegex(zpls.ZplsFormatError, "count"):
            zpls.from_zpls_bytes(bytes(data))

    def test_reject_size_mismatch(self):
        data = zpls.to_zpls_bytes(make_cloud(1)) + b"\x00"
        with self.assertRaisesRegex(zpls.ZplsFormatError, "size mismatch"):
            zpls.from_zpls_bytes(data)

    def test_reject_unknown_flags(self):
        data = bytearray(zpls.to_zpls_bytes(make_cloud(1)))
        struct.pack_into("<I", data, 20, 1 << 4)
        with self.assertRaisesRegex(zpls.ZplsFormatError, "flags"):
            zpls.from_zpls_bytes(bytes(data))

    def test_reject_sh_degree_out_of_range(self):
        data = bytearray(zpls.to_zpls_bytes(make_cloud(1)))
        struct.pack_into("<I", data, 16, 9)
        with self.assertRaisesRegex(zpls.ZplsFormatError, "sh_degree"):
            zpls.from_zpls_bytes(bytes(data))

    def test_reject_sh_rest_size_mismatch(self):
        cloud = zpls.ZSplatCloud(records=[make_record()], sh_degree=1, sh_rest=b"")
        with self.assertRaises(zpls.ZplsFormatError):
            zpls.to_zpls_bytes(cloud)

    def test_save_and_load_by_extension(self):
        with tempfile.TemporaryDirectory() as tmp:
            path = os.path.join(tmp, "cloud.zpls")
            zpls.save_zpls(make_cloud(2), path)
            self.assertEqual(zpls.load_splat_cloud(path).count, 2)

    def test_reject_unsupported_extension(self):
        with tempfile.TemporaryDirectory() as tmp:
            path = os.path.join(tmp, "cloud.xyz")
            with open(path, "wb") as handle:
                handle.write(b"garbage")
            with self.assertRaises(zpls.ZplsFormatError):
                zpls.load_splat_cloud(path)


class TestCommunityTranslator(unittest.TestCase):
    def test_community_to_zpls_fields(self):
        raw = zpls._COMMUNITY.pack(
            1.0, 2.0, 3.0,          # position
            0.5, 0.25, 1.0,        # scale
            255, 128, 64, 200,     # RGBA
            255, 128, 128, 128,    # rotation wxyz (identity)
        )
        cloud = zpls.from_community_splat_bytes(raw)
        self.assertEqual(cloud.count, 1)
        rec = cloud.records[0]
        self.assertEqual(rec.position, (1.0, 2.0, 3.0))
        self.assertAlmostEqual(rec.scale[0], math.log(0.5), places=5)
        self.assertAlmostEqual(rec.scale[1], math.log(0.25), places=5)
        self.assertAlmostEqual(rec.scale[2], 0.0, places=5)
        self.assertAlmostEqual(rec.opacity, 200 / 255.0, places=5)
        self.assertAlmostEqual(rec.sh_dc[0], 1.0, places=5)
        self.assertAlmostEqual(rec.sh_dc[1], 128 / 255.0, places=5)
        self.assertAlmostEqual(rec.rotation[3], 1.0, places=3)
        self.assertEqual(cloud.sh_degree, 0)

    def test_zpls_to_community_roundtrip(self):
        cloud = make_cloud(2)
        raw = zpls.to_community_splat_bytes(cloud)
        self.assertEqual(len(raw), 2 * 32)
        restored = zpls.from_community_splat_bytes(raw)
        for original, back in zip(cloud.records, restored.records):
            self.assertEqual(back.position, original.position)
            for a, b in zip(back.scale, original.scale):
                self.assertAlmostEqual(a, b, places=4)
            for a, b in zip(back.sh_dc, original.sh_dc):
                self.assertAlmostEqual(a, b, delta=1.0 / 255)
            self.assertAlmostEqual(back.opacity, original.opacity, delta=1.0 / 255)

    def test_reject_non_multiple_of_32(self):
        with self.assertRaises(zpls.ZplsFormatError):
            zpls.from_community_splat_bytes(b"\x00" * 33)

    def test_community_cannot_carry_sh_rest(self):
        cloud = zpls.ZSplatCloud(records=[make_record()], sh_degree=1,
                                 sh_rest=b"\x00" * 36)
        with self.assertRaises(zpls.ZplsFormatError):
            zpls.to_community_splat_bytes(cloud)

    def test_load_splat_extension(self):
        with tempfile.TemporaryDirectory() as tmp:
            path = os.path.join(tmp, "cloud.splat")
            with open(path, "wb") as handle:
                handle.write(zpls.to_community_splat_bytes(make_cloud(1)))
            self.assertEqual(zpls.load_splat_cloud(path).count, 1)


class TestPlyTranslator(unittest.TestCase):
    """官方 3DGS PLY / 彩色点云 PLY 的字段约定与错误路径。

    字段真源：D:/blender/source/blender/io/ply/importer/ply_import_gsplat.cc
    与 IO_gsplat.hh；这里逐项对拍，避免"能读但是语义读错"。
    """

    def test_error_type_is_caught_by_operator(self):
        self.assertTrue(issubclass(zply.PlyFormatError, zpls.ZplsFormatError))

    def test_gsplat_binary_le_decodes_activations(self):
        f_dc = (0.5, 0.0, -0.5)
        row = gsplat_row(position=(1.0, 2.0, 3.0), f_dc=f_dc,
                         opacity_logit=0.0, log_scale=(-1.0, -2.0, -3.0),
                         quat_wxyz=(0.2, 0.6, -0.3, 0.7))
        cloud = zply.from_ply_bytes(make_ply(gsplat_properties(), [row]))
        self.assertEqual(cloud.count, 1)
        self.assertEqual(cloud.sh_degree, 0)
        rec = cloud.records[0]
        self.assertEqual(rec.position, (1.0, 2.0, 3.0))
        # opacity 是 logit -> sigmoid(0) = 0.5
        self.assertAlmostEqual(rec.opacity, 0.5, places=6)
        # f_dc 是 SH DC 系数 -> 显示色 0.5 + SH_C0 * f_dc
        for channel, dc in enumerate(f_dc):
            self.assertAlmostEqual(rec.sh_dc[channel],
                                   0.5 + zply.SH_C0 * dc, places=6)
        # 两边都存 log-scale：原样搬运，不 exp
        self.assertEqual(rec.scale, (-1.0, -2.0, -3.0))
        # rot_0..3 = wxyz -> ZPLS xyzw，带归一化
        expected = zpls.normalize_quat((0.6, -0.3, 0.7, 0.2))
        for a, b in zip(rec.rotation, expected):
            self.assertAlmostEqual(a, b, places=6)

    def test_f_dc_is_not_clamped(self):
        f_dc = (10.0, -10.0, 0.0)
        data = make_ply(gsplat_properties(), [gsplat_row(f_dc=f_dc)])
        cloud = zply.from_ply_bytes(data)
        self.assertGreater(cloud.records[0].sh_dc[0], 1.0)
        self.assertLess(cloud.records[0].sh_dc[1], 0.0)
        back = zply.to_gsplat_ply_bytes(cloud)
        header = zply._parse_header(back)
        row = zply._read_rows(back, header)[0]
        index = zply._index(header)
        for channel, dc in enumerate(f_dc):
            # 写回的 f_dc 系数必须还原（clamp 会让它对不上）。
            self.assertAlmostEqual(row[index["f_dc_%d" % channel]], dc, places=5)
        restored = zply.from_ply_bytes(back)
        for a, b in zip(restored.records[0].sh_dc, cloud.records[0].sh_dc):
            self.assertAlmostEqual(a, b, places=5)

    def test_gsplat_roundtrip_all_sh_degrees(self):
        for degree in sorted(zply.DEGREE_TO_REST):
            rest_count = zply.DEGREE_TO_REST[degree]
            values = [0.125 + 0.25 * i
                      for i in range(2 * rest_count)]
            sh_rest = struct.pack("<%df" % len(values), *values) if values else b""
            cloud = zpls.ZSplatCloud(
                records=[make_record(0), make_record(1)],
                sh_degree=degree, sh_rest=sh_rest)
            with self.subTest(degree=degree):
                data = zply.to_gsplat_ply_bytes(cloud)
                back = zply.from_ply_bytes(data)
                self.assertEqual(back.count, 2)
                self.assertEqual(back.sh_degree, degree)
                self.assertEqual(back.sh_rest, sh_rest)
                for original, restored in zip(cloud.records, back.records):
                    for name in ("position", "scale", "rotation", "sh_dc"):
                        for a, b in zip(getattr(original, name),
                                        getattr(restored, name)):
                            self.assertAlmostEqual(a, b, places=5)
                    self.assertAlmostEqual(original.opacity,
                                           restored.opacity, places=5)

    def test_ply_to_zpls_roundtrip(self):
        # 规格 §4.2：sh_rest 布局与官方 PLY 的 f_rest 顺序一致，
        # 所以 .ply -> ZPLS -> .ply 这一段必须是纯字节搬运。
        rest = [0.125 + 0.25 * i for i in range(9)]
        props = gsplat_properties(9)
        source = zply.from_ply_bytes(make_ply(props, [gsplat_row(rest=rest)]))
        zpls_bytes = zpls.to_zpls_bytes(source)
        self.assertEqual(len(zpls_bytes), 32 + 64 + len(source.sh_rest))
        via_zpls = zpls.from_zpls_bytes(zpls_bytes)
        self.assertEqual(via_zpls.sh_degree, 1)
        self.assertEqual(via_zpls.sh_rest, source.sh_rest)
        back = zply.from_ply_bytes(zply.to_gsplat_ply_bytes(via_zpls))
        self.assertEqual(back.sh_rest, source.sh_rest)

    def test_gsplat_ascii_roundtrip(self):
        cloud = make_cloud(2)
        data = zply.to_gsplat_ply_bytes(cloud, ascii_format=True)
        self.assertTrue(data.startswith(b"ply\nformat ascii 1.0\n"))
        back = zply.from_ply_bytes(data)
        self.assertEqual(back.count, 2)
        for original, restored in zip(cloud.records, back.records):
            self.assertEqual(restored.position, original.position)
            self.assertAlmostEqual(restored.opacity, original.opacity, places=5)

    def test_gsplat_write_header_shape(self):
        data = zply.to_gsplat_ply_bytes(make_cloud(2))
        header = data.split(b"end_header\n", 1)[0]
        self.assertIn(b"format binary_little_endian 1.0", header)
        self.assertIn(b"element vertex 2", header)
        self.assertIn(b"property float f_dc_2", header)
        self.assertIn(b"property float rot_3", header)
        self.assertNotIn(b"property float f_rest_0", header)

    def test_quaternion_wxyz_roundtrip_is_not_swapped(self):
        rec = zpls.ZSplatRecord(
            position=(0, 0, 0), scale=(0, 0, 0),
            rotation=zpls.normalize_quat((0.1, -0.2, 0.3, 0.9)),
            opacity=0.6, sh_dc=(0.2, 0.3, 0.4))
        cloud = zpls.ZSplatCloud(records=[rec])
        back = zply.from_ply_bytes(zply.to_gsplat_ply_bytes(cloud))
        for a, b in zip(back.records[0].rotation, rec.rotation):
            self.assertAlmostEqual(a, b, places=5)

    def test_f_rest_channel_major_order_is_preserved(self):
        rest = list(range(1, 10))  # R x3, G x3, B x3
        row = gsplat_row(rest=rest)
        props = (list(gsplat_properties())[:9] +
                 ["property float f_rest_%d" % i for i in range(9)] +
                 list(gsplat_properties())[9:])
        cloud = zply.from_ply_bytes(make_ply(props, [row]))
        self.assertEqual(cloud.sh_degree, 1)
        self.assertEqual(list(struct.unpack("<9f", cloud.sh_rest)),
                         [float(v) for v in rest])

    def test_binary_big_endian_and_mixed_scalar_types(self):
        props = ["property double x", "property double y", "property double z",
                 "property uchar red", "property uchar green",
                 "property uchar blue"]
        data = make_ply(props, [(1.5, 2.5, 3.5, 10, 20, 30)],
                        fmt="binary_big_endian")
        cloud = zply.from_ply_bytes(data)
        self.assertEqual(cloud.records[0].position, (1.5, 2.5, 3.5))
        for got, want in zip(cloud.records[0].sh_dc,
                             (10 / 255.0, 20 / 255.0, 30 / 255.0)):
            self.assertAlmostEqual(got, want, places=6)
        self.assertAlmostEqual(cloud.records[0].scale[0],
                               zply._DEFAULT_LOG_SCALE, places=6)

    def test_pointcloud_uchar_rgba(self):
        props = ["property float x", "property float y", "property float z",
                 "property uchar red", "property uchar green",
                 "property uchar blue", "property uchar alpha"]
        cloud = zply.from_ply_bytes(
            make_ply(props, [(1.0, 2.0, 3.0, 255, 128, 0, 200)]))
        rec = cloud.records[0]
        self.assertAlmostEqual(rec.sh_dc[0], 1.0, places=6)
        self.assertAlmostEqual(rec.sh_dc[1], 128 / 255.0, places=6)
        self.assertEqual(rec.sh_dc[2], 0.0)
        self.assertAlmostEqual(rec.opacity, 200 / 255.0, places=6)
        self.assertEqual(rec.rotation, zply._IDENTITY)
        self.assertAlmostEqual(rec.scale[0], zply._DEFAULT_LOG_SCALE, places=6)
        self.assertEqual(cloud.sh_degree, 0)

    def test_pointcloud_linear_scale_and_xyzw_rotation(self):
        props = ["property float x", "property float y", "property float z",
                 "property float r", "property float g", "property float b",
                 "property float scale_0", "property float scale_1",
                 "property float scale_2",
                 "property float rot_x", "property float rot_y",
                 "property float rot_z", "property float rot_w"]
        row = [0, 0, 0, 0.1, 0.2, 0.3, 2.0, 3.0, 1.0, 0, 0, 0, 1]
        cloud = zply.from_ply_bytes(make_ply(props, [row]))
        rec = cloud.records[0]
        self.assertAlmostEqual(rec.scale[0], math.log(2.0), places=6)
        self.assertAlmostEqual(rec.scale[1], math.log(3.0), places=6)
        self.assertAlmostEqual(rec.sh_dc[0], 0.1, places=6)
        self.assertEqual(rec.rotation, zply._IDENTITY)

    def test_pointcloud_rot_wxyz(self):
        props = ["property float x", "property float y", "property float z",
                 "property float red", "property float green",
                 "property float blue",
                 "property float rot_0", "property float rot_1",
                 "property float rot_2", "property float rot_3"]
        row = [0, 0, 0, 1, 1, 1, 0.2, 0.6, -0.3, 0.7]
        cloud = zply.from_ply_bytes(make_ply(props, [row]))
        expected = zpls.normalize_quat((0.6, -0.3, 0.7, 0.2))
        for a, b in zip(cloud.records[0].rotation, expected):
            self.assertAlmostEqual(a, b, places=6)

    def test_end_header_inside_comment_is_ignored(self):
        data = make_ply(gsplat_properties(), [gsplat_row()],
                        comments=["comment end_header is just a word here"])
        self.assertEqual(zply.from_ply_bytes(data).count, 1)

    def test_crlf_header(self):
        data = make_ply(gsplat_properties(), [gsplat_row()], fmt="ascii")
        data = data.replace(b"\n", b"\r\n")
        self.assertEqual(zply.from_ply_bytes(data).count, 1)

    def test_describe(self):
        with tempfile.TemporaryDirectory() as tmp:
            path = os.path.join(tmp, "cloud.ply")
            zply.save_gsplat_ply(make_cloud(2), path)
            info = zply.describe(path)
            self.assertEqual(info["format"], "binary_little_endian")
            self.assertEqual(info["profile"], "gsplat")
            self.assertEqual(info["vertex_count"], 2)
            self.assertEqual(info["property_count"], 17)
            self.assertEqual(info["sh_degree"], 0)
            self.assertEqual(info["bytes"], os.path.getsize(path))
        with tempfile.TemporaryDirectory() as tmp:
            path = os.path.join(tmp, "pts.ply")
            props = ["property float x", "property float y", "property float z",
                     "property uchar red", "property uchar green",
                     "property uchar blue"]
            with open(path, "wb") as handle:
                handle.write(make_ply(props, [(0, 0, 0, 1, 2, 3)]))
            info = zply.describe(path)
            self.assertEqual(info["profile"], "pointcloud")
            # 彩色点云没有 f_rest_*，sh_degree 0 = 只有 DC，无高阶 SH。
            self.assertEqual(info["sh_degree"], 0)

    def test_load_and_save_ply_by_extension(self):
        with tempfile.TemporaryDirectory() as tmp:
            path = os.path.join(tmp, "cloud.ply")
            zpls.save_splat_cloud(make_cloud(3), path)
            self.assertEqual(zpls.load_splat_cloud(path).count, 3)
            ascii_path = os.path.join(tmp, "cloud_ascii.ply")
            zpls.save_splat_cloud(make_cloud(3), ascii_path, ascii_ply=True)
            self.assertEqual(zply.describe(ascii_path)["format"], "ascii")
            self.assertEqual(zpls.load_splat_cloud(ascii_path).count, 3)

    def test_load_ply_helper(self):
        with tempfile.TemporaryDirectory() as tmp:
            path = os.path.join(tmp, "cloud.ply")
            zply.save_gsplat_ply(make_cloud(1), path)
            self.assertEqual(zply.load_ply(path).count, 1)

    def test_reject_save_unsupported_extension(self):
        with tempfile.TemporaryDirectory() as tmp:
            with self.assertRaises(zpls.ZplsFormatError):
                zpls.save_splat_cloud(make_cloud(1),
                                      os.path.join(tmp, "cloud.xyz"))

    def test_reject_missing_end_header(self):
        with self.assertRaisesRegex(zply.PlyFormatError, "end_header"):
            zply.from_ply_bytes(b"ply\nformat ascii 1.0\n")

    def test_reject_not_a_ply_file(self):
        with self.assertRaisesRegex(zply.PlyFormatError, "must start"):
            zply.from_ply_bytes(b"obj\nformat ascii 1.0\nend_header\n")

    def test_reject_unsupported_format_and_version(self):
        with self.assertRaisesRegex(zply.PlyFormatError, "unsupported PLY format"):
            zply.from_ply_bytes(b"ply\nformat binary 1.0\nend_header\n")
        with self.assertRaisesRegex(zply.PlyFormatError, "unsupported PLY version"):
            zply.from_ply_bytes(
                b"ply\nformat ascii 2.0\nelement vertex 0\nend_header\n")

    def test_reject_bad_property_type(self):
        with self.assertRaisesRegex(zply.PlyFormatError, "property type"):
            zply.from_ply_bytes(make_ply(["property vec3 x"]))

    def test_reject_negative_and_bad_element_count(self):
        with self.assertRaisesRegex(zply.PlyFormatError, "negative element count"):
            zply.from_ply_bytes(make_ply(["property float x"],
                                         vertex_count=-1))
        with self.assertRaisesRegex(zply.PlyFormatError, "bad element count"):
            zply.from_ply_bytes(
                b"ply\nformat ascii 1.0\nelement vertex many\nend_header\n")

    def test_reject_missing_required_gsplat_property(self):
        props = list(gsplat_properties())
        props.remove("property float rot_3")
        row = gsplat_row()[:-1]
        with self.assertRaisesRegex(zply.PlyFormatError, "rot_3"):
            zply.from_ply_bytes(make_ply(props, [row]))

    def test_reject_neither_gsplat_nor_coloured_pointcloud(self):
        props = ["property float x", "property float y", "property float z"]
        with self.assertRaisesRegex(zply.PlyFormatError, "neither 3DGS"):
            zply.from_ply_bytes(make_ply(props, [(1, 2, 3)]))

    def test_reject_mesh_ply_with_faces(self):
        with self.assertRaisesRegex(zply.PlyFormatError, "only `vertex`"):
            zply.from_ply_bytes(make_ply(
                ["property float x", "property float y", "property float z"],
                [(1, 2, 3)],
                tail_lines=["element face 1",
                            "property list uchar int vertex_indices"]))

    def test_reject_list_property_on_vertex(self):
        with self.assertRaisesRegex(zply.PlyFormatError, "list properties"):
            zply.from_ply_bytes(make_ply(
                ["property float x", "property float y", "property float z",
                 "property list uchar int vertex_indices"]))

    def test_reject_duplicate_property_names(self):
        props = ["property float x", "property float x",
                 "property float y", "property float z"]
        with self.assertRaisesRegex(zply.PlyFormatError, "duplicate"):
            zply.from_ply_bytes(make_ply(props, [(1, 2, 3, 4)]))

    def test_reject_noncontiguous_f_rest(self):
        base = gsplat_properties()
        props = (base[:9] +
                 ["property float f_rest_0", "property float f_rest_2"] +
                 base[9:])
        with self.assertRaisesRegex(zply.PlyFormatError, "contiguous"):
            zply.from_ply_bytes(make_ply(props, [gsplat_row(rest=(0.1, 0.2))]))

    def test_reject_sh_degree_4(self):
        # Blender 支持 72 个 f_rest（4 阶），ZPLS 明确拒绝而不是静默截断。
        props = gsplat_properties(72)
        with self.assertRaisesRegex(zply.PlyFormatError, "0/9/24/45"):
            zply.from_ply_bytes(make_ply(props, [gsplat_row(rest=[0.0] * 72)]))

    def test_reject_truncated_binary(self):
        data = make_ply(gsplat_properties(), [gsplat_row()])
        with self.assertRaisesRegex(zply.PlyFormatError, "truncated"):
            zply.from_ply_bytes(data[:-4])

    def test_reject_ascii_row_token_mismatch(self):
        header = make_ply(gsplat_properties(), fmt="ascii", vertex_count=1)
        with self.assertRaisesRegex(zply.PlyFormatError, "row has 3 values"):
            zply.from_ply_bytes(header + b"1 2 3\n")

    def test_reject_ascii_too_few_rows(self):
        header = make_ply(["property float x", "property float y",
                           "property float z"], fmt="ascii", vertex_count=2)
        with self.assertRaisesRegex(zply.PlyFormatError, "fewer rows"):
            zply.from_ply_bytes(header + b"1 2 3\n")

    def test_reject_write_unsupported_degree(self):
        cloud = zpls.ZSplatCloud(records=[make_record()], sh_degree=4)
        with self.assertRaisesRegex(zply.PlyFormatError, "sh_degree"):
            zply.to_gsplat_ply_bytes(cloud)

    def test_reject_write_sh_rest_size_mismatch(self):
        cloud = zpls.ZSplatCloud(records=[make_record()], sh_degree=1,
                                 sh_rest=b"")
        with self.assertRaisesRegex(zply.PlyFormatError, "sh_rest size mismatch"):
            zply.to_gsplat_ply_bytes(cloud)


class TestProxyMesh(unittest.TestCase):
    def test_quad_counts(self):
        p = proxy_mesh.build_proxy_mesh(make_cloud(3))
        self.assertEqual(p.splat_count, 3)
        self.assertEqual(len(p.vertices), 12)
        self.assertEqual(len(p.faces), 6)
        self.assertEqual(len(p.colors), 12)
        self.assertEqual(p.faces[0], (0, 1, 2))
        self.assertEqual(p.faces[1], (0, 2, 3))

    def test_quad_colors_are_dc_plus_opacity(self):
        p = proxy_mesh.build_proxy_mesh(make_cloud(1))
        for color in p.colors:
            self.assertAlmostEqual(color[0], 0.25)
            self.assertAlmostEqual(color[1], 0.5)
            self.assertAlmostEqual(color[2], 1.0)
            self.assertAlmostEqual(color[3], 0.75)

    def test_identity_quat_axes(self):
        rec = zpls.ZSplatRecord((0, 0, 0), (math.log(2), math.log(3), 0),
                               (0, 0, 0, 1), 1.0, (1, 1, 1))
        p = proxy_mesh.build_proxy_mesh(zpls.ZSplatCloud([rec]))
        expected = ((-2.0, -3.0, 0.0), (2.0, -3.0, 0.0),
                    (2.0, 3.0, 0.0), (-2.0, 3.0, 0.0))
        for got, want in zip(p.vertices, expected):
            for a, b in zip(got, want):
                # exp(log(x)) 不精确等于 x，按 1 ulp 容差比较。
                self.assertAlmostEqual(a, b, places=6)

    def test_rotated_quat_axes(self):
        s = math.sqrt(0.5)
        rec = zpls.ZSplatRecord((0, 0, 0), (math.log(2), math.log(3), 0),
                               (0, 0, s, s), 1.0, (1, 1, 1))
        u = proxy_mesh.quat_rotate(rec.rotation, (2.0, 0.0, 0.0))
        self.assertAlmostEqual(u[0], 0.0, places=5)
        self.assertAlmostEqual(u[1], 2.0, places=5)
        self.assertAlmostEqual(u[2], 0.0, places=5)

    def test_point_mode(self):
        p = proxy_mesh.build_proxy_mesh(make_cloud(4), mode="point")
        self.assertEqual(len(p.vertices), 4)
        self.assertEqual(len(p.colors), 4)
        self.assertEqual(p.faces, [])

    def test_size_scale(self):
        rec = zpls.ZSplatRecord((0, 0, 0), (math.log(2), math.log(3), 0),
                               (0, 0, 0, 1), 1.0, (1, 1, 1))
        p = proxy_mesh.build_proxy_mesh(zpls.ZSplatCloud([rec]), size_scale=2.0)
        for a, b in zip(p.vertices[2], (4.0, 6.0, 0.0)):
            self.assertAlmostEqual(a, b, places=6)

    def test_reject_bad_mode_and_bad_scale(self):
        with self.assertRaises(ValueError):
            proxy_mesh.build_proxy_mesh(make_cloud(), mode="triangle")
        with self.assertRaises(ValueError):
            proxy_mesh.build_proxy_mesh(make_cloud(), size_scale=0.0)

    def test_reject_proxy_cap(self):
        with mock.patch.object(proxy_mesh, "_MAX_PROXY_SPLATS", 0):
            with self.assertRaisesRegex(ValueError, "proxy cap"):
                proxy_mesh.build_proxy_mesh(make_cloud(1))

    def test_summary(self):
        self.assertIn("2 splats -> 8 verts / 4 faces (quad)",
                      proxy_mesh.build_proxy_mesh(make_cloud(2)).summary())


class TestBlenderOperator(unittest.TestCase):
    def setUp(self):
        self.bpy = fake_bpy.reset_fake_bpy()
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)

    def _make_operator(self, path, mode="QUAD"):
        op = operators.ZENGINE_OT_import_splat()
        op.filepath = path
        op.proxy_mode = mode
        op.size_scale = 1.0
        return op

    def _run_offline(self, op):
        # 强制 python-only：证明导入功能完全不依赖 native DLL。
        with mock.patch.object(
                operators, "HostSession",
                lambda: zhost_ctypes.HostSession(dll_path="definitely-missing.dll")):
            return op.execute(self.bpy.context)

    def test_import_zpls_creates_host_objects(self):
        path = os.path.join(self.tmp.name, "cloud.zpls")
        zpls.save_zpls(make_cloud(2), path)
        op = self._make_operator(path)
        self.assertEqual(self._run_offline(op), {"FINISHED"})

        mesh = self.bpy.data.meshes.items[0]
        self.assertTrue(mesh.updated)
        self.assertEqual(len(mesh.vertices), 8)
        self.assertEqual(len(mesh.polygons), 4)
        self.assertEqual(len(mesh.materials), 1)

        attr = mesh.color_attributes.items[0]
        self.assertEqual(attr.name, "ZEngineColor")
        self.assertEqual(attr.type, "FLOAT_COLOR")
        self.assertEqual(attr.domain, "POINT")
        self.assertEqual(len(attr.data), 8)
        self.assertEqual(attr.data[0].color, (0.25, 0.5, 1.0, 0.75))

        material = self.bpy.data.materials.items[0]
        self.assertTrue(material.use_nodes)
        node = material.node_tree.nodes.created[0]
        self.assertEqual(node.bl_idname, "ShaderNodeAttribute")
        self.assertEqual(node.attribute_name, "ZEngineColor")
        self.assertEqual(len(material.node_tree.links.links), 2)

        obj = self.bpy.data.objects.items[0]
        self.assertIs(obj.data, mesh)
        self.assertIs(self.bpy.context.collection.objects.linked[0], obj)
        self.assertIn("INFO", op.last_report[0])
        self.assertIn("python-only", op.last_report[1])

    def test_import_community_splat(self):
        path = os.path.join(self.tmp.name, "cloud.splat")
        with open(path, "wb") as handle:
            handle.write(zpls.to_community_splat_bytes(make_cloud(1)))
        op = self._make_operator(path)
        self.assertEqual(self._run_offline(op), {"FINISHED"})
        self.assertEqual(len(self.bpy.data.meshes.items[0].vertices), 4)

    def test_import_gsplat_ply(self):
        path = os.path.join(self.tmp.name, "cloud.ply")
        zply.save_gsplat_ply(make_cloud(2), path)
        op = self._make_operator(path)
        self.assertEqual(self._run_offline(op), {"FINISHED"})
        mesh = self.bpy.data.meshes.items[0]
        self.assertEqual(len(mesh.vertices), 8)
        self.assertEqual(len(mesh.polygons), 4)
        self.assertEqual(len(mesh.color_attributes.items[0].data), 8)

    def test_import_pointcloud_ply(self):
        path = os.path.join(self.tmp.name, "points.ply")
        props = ["property float x", "property float y", "property float z",
                 "property uchar red", "property uchar green",
                 "property uchar blue"]
        with open(path, "wb") as handle:
            handle.write(make_ply(props, [(0, 0, 0, 255, 0, 0),
                                          (1, 1, 1, 0, 0, 255)]))
        op = self._make_operator(path)
        self.assertEqual(self._run_offline(op), {"FINISHED"})
        attr = self.bpy.data.meshes.items[0].color_attributes.items[0]
        self.assertEqual(attr.data[0].color[0], 1.0)
        self.assertEqual(attr.data[4].color[2], 1.0)

    def test_bad_ply_cancels(self):
        path = os.path.join(self.tmp.name, "broken.ply")
        with open(path, "wb") as handle:
            handle.write(b"ply\nformat ascii 1.0\nend_header\n")
        op = self._make_operator(path)
        self.assertEqual(self._run_offline(op), {"CANCELLED"})
        self.assertIn("ERROR", op.last_report[0])
        self.assertEqual(len(self.bpy.data.meshes.items), 0)

    def test_point_mode_operator(self):
        path = os.path.join(self.tmp.name, "cloud.zpls")
        zpls.save_zpls(make_cloud(3), path)
        op = self._make_operator(path, mode="POINT")
        self.assertEqual(self._run_offline(op), {"FINISHED"})
        mesh = self.bpy.data.meshes.items[0]
        self.assertEqual(len(mesh.vertices), 3)
        self.assertEqual(mesh.polygons, [])
        self.assertEqual(len(mesh.color_attributes.items[0].data), 3)

    def test_bad_file_cancels(self):
        path = os.path.join(self.tmp.name, "broken.zpls")
        with open(path, "wb") as handle:
            handle.write(b"not a splat file")
        op = self._make_operator(path)
        self.assertEqual(self._run_offline(op), {"CANCELLED"})
        self.assertIn("ERROR", op.last_report[0])
        self.assertEqual(len(self.bpy.data.meshes.items), 0)

    def test_unsupported_extension_cancels(self):
        path = os.path.join(self.tmp.name, "cloud.xyz")
        with open(path, "wb") as handle:
            handle.write(b"garbage")
        op = self._make_operator(path)
        self.assertEqual(self._run_offline(op), {"CANCELLED"})

    def test_register_unregister(self):
        zengine_host.register()
        self.assertEqual(len(self.bpy.utils.registered), 1)
        self.assertEqual(len(self.bpy.types.TOPBAR_MT_file_import.items), 1)
        zengine_host.unregister()
        self.assertEqual(len(self.bpy.utils.registered), 0)
        self.assertEqual(len(self.bpy.types.TOPBAR_MT_file_import.items), 0)


class TestHostSession(unittest.TestCase):
    def test_forced_offline(self):
        with zhost_ctypes.HostSession(dll_path="definitely-missing.dll") as session:
            d = session.diagnostics()
            self.assertEqual(d["mode"], "python-only")
            self.assertIsNone(d["dll_path"])
            self.assertNotIn("selected_tier", d)
            self.assertIn("python-only", session.describe())

    def test_native_session_if_available(self):
        dll = zhost_ctypes.find_host_dll()
        if dll is None:
            self.skipTest("no ZEngine host DLL on this machine; python-only path covered")
        with zhost_ctypes.HostSession(dll_path=dll) as session:
            d = session.diagnostics()
            self.assertEqual(d["mode"], "native", d)
            self.assertEqual(d["abi_version"], 0x100)
            self.assertEqual(d["selected_tier"], zhost_ctypes.ZTIER_C)
            self.assertEqual(d["startup_audit_bits"], 0)
            self.assertEqual(d["live_instance_count"], 1)
            self.assertIn("Tier C", session.describe())

        probe = ctypes.CDLL(dll)
        probe.ZHost_GetDiagnostics.argtypes = [
            zhost_ctypes.c_ptr, ctypes.POINTER(zhost_ctypes.ZHostDiag)]
        probe.ZHost_GetDiagnostics.restype = zhost_ctypes.c_i32
        slot = zhost_ctypes.ZHostDiag()
        slot.struct_size = ctypes.sizeof(zhost_ctypes.ZHostDiag)
        self.assertEqual(probe.ZHost_GetDiagnostics(None, ctypes.byref(slot)), 0)
        self.assertEqual(slot.live_instance_count, 0)


if __name__ == "__main__":
    unittest.main(verbosity=2)
