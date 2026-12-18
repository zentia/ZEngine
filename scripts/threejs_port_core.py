#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""three.js -> ZEngine 转换器的**唯一公式层**（坐标 / 材质 / GUID / 几何）。

被 threejs_to_zengine.py 调用。所有跨端语义只在这里写一次；别处不得重复
实现坐标换算、材质字段映射或 GUID 派生——见 GPU_SPINE_INTERCHANGE_FORMAT.md
「两端各写一遍是漂移的温床」。

参考:
  doc/VECTOR_QUATERNION_SCRIPT_API.md:42-55   ZEngine Z-up / forward=-Y / right=-X
  doc/TRANSFORM_SCRIPT_API.md:11-27           两套基都是右手系
  ContentBrowserAssetActions.cpp:155-216      属性名兼容表
  ScriptRegistry.cpp:979-989                  DeterministicGuidFromPath
  GltfMeshReader.cpp:339-389                  索引化几何展开成三角形列表
"""
from __future__ import annotations

import json
import math
import os
import struct
from pathlib import Path

# v2 = v1 + 相机 / 灯光组件（新增字段都是可选的，baker 同时接受 v1）。
SCHEMA_IR = "zengine.threejs-port.ir/v2"

# ---------------------------------------------------------------------------
# (1) 坐标 / 轴向
# three.js: Y-up RHS, up=+Y, forward=-Z, right=+X
# ZEngine : Z-up RHS, up=+Z, forward=-Y, right=-X
# 语义轴对齐 => p_z = (-x, z, y), R = [[-1,0,0],[0,0,1],[0,1,0]]
# det(R) = +1 => 纯旋转（绕 (0,1,1)/sqrt2 转 180°），不镜像，
# 三角形绕序 / 法线手性都不用翻。q_R = (0,s,s,0) [x,y,z,w]，
# 局部旋转按 q_z = q_R * q_t * conj(q_R) 共轭。
# ---------------------------------------------------------------------------
_S = math.sqrt(0.5)
COORD_Q = (0.0, _S, _S, 0.0)
COORD_DESC = ("three.js Y-up RHS -> ZEngine Z-up RHS; R=180deg about "
              "(0,1,1)/sqrt2; p=(-x,z,y); det(R)=+1 so winding needs no flip")


def pos3(p, scale=1.0):
    x, y, z = (float(v) for v in p)
    return [-x * scale, z * scale, y * scale]


def scale3(s):
    a, b, c = (float(v) for v in s)
    return [a, c, b]


def _qmul(a, b):
    ax, ay, az, aw = a
    bx, by, bz, bw = b
    return (aw * bx + ax * bw + ay * bz - az * by,
            aw * by - ax * bz + ay * bw + az * bx,
            aw * bz + ax * by - ay * bx + az * bw,
            aw * bw - ax * bx - ay * by - az * bz)


def quat4(q):
    """three.js (x,y,z,w) -> ZEngine (x,y,z,w)。"""
    v = tuple(float(x) for x in q)
    r = _qmul(_qmul(COORD_Q, v),
              (-COORD_Q[0], -COORD_Q[1], -COORD_Q[2], COORD_Q[3]))
    n = math.sqrt(sum(x * x for x in r)) or 1.0
    return [x / n for x in r]


def matrix_trs(m):
    """three.js toJSON() column-major 16 元矩阵 -> (pos, quat_xyzw, scale)。"""
    m = [float(v) for v in m]
    if len(m) != 16:
        return [0.0] * 3, [0.0, 0.0, 0.0, 1.0], [1.0] * 3
    c0, c1, c2 = (m[0], m[1], m[2]), (m[4], m[5], m[6]), (m[8], m[9], m[10])
    sx = math.sqrt(sum(v * v for v in c0)) or 1.0
    sy = math.sqrt(sum(v * v for v in c1)) or 1.0
    sz = math.sqrt(sum(v * v for v in c2)) or 1.0
    det = (c0[0] * (c1[1] * c2[2] - c1[2] * c2[1])
           - c1[0] * (c0[1] * c2[2] - c0[2] * c2[1])
           + c2[0] * (c0[1] * c1[2] - c0[2] * c1[1]))
    if det < 0:
        sx = -sx
    r = [[c0[0] / sx, c1[0] / sy, c2[0] / sz],
         [c0[1] / sx, c1[1] / sy, c2[1] / sz],
         [c0[2] / sx, c1[2] / sy, c2[2] / sz]]
    t = r[0][0] + r[1][1] + r[2][2]
    if t > 0:
        s = 0.5 / math.sqrt(t + 1.0)
        q = [(r[2][1] - r[1][2]) * s, (r[0][2] - r[2][0]) * s,
             (r[1][0] - r[0][1]) * s, 0.25 / s]
    elif r[0][0] > r[1][1] and r[0][0] > r[2][2]:
        s = 2 * math.sqrt(1 + r[0][0] - r[1][1] - r[2][2])
        q = [0.25 * s, (r[0][1] + r[1][0]) / s, (r[0][2] + r[2][0]) / s,
             (r[2][1] - r[1][2]) / s]
    elif r[1][1] > r[2][2]:
        s = 2 * math.sqrt(1 + r[1][1] - r[0][0] - r[2][2])
        q = [(r[0][1] + r[1][0]) / s, 0.25 * s, (r[1][2] + r[2][1]) / s,
             (r[0][2] - r[2][0]) / s]
    else:
        s = 2 * math.sqrt(1 + r[2][2] - r[0][0] - r[1][1])
        q = [(r[0][2] + r[2][0]) / s, (r[1][2] + r[2][1]) / s, 0.25 * s,
             (r[1][0] - r[0][1]) / s]
    n = math.sqrt(sum(x * x for x in q)) or 1.0
    return [m[12], m[13], m[14]], [x / n for x in q], [sx, sy, sz]


# ---------------------------------------------------------------------------
# (2) 材质字段映射（同向于 ContentBrowserAssetActions.cpp:155-216）
# ---------------------------------------------------------------------------
MATERIAL_OK = {"MeshStandardMaterial", "MeshPhysicalMaterial", "MeshLambertMaterial",
               "MeshPhongMaterial", "MeshBasicMaterial"}
MATERIAL_HARD = {"ShaderMaterial", "RawShaderMaterial", "NodeMaterial",
                 "MeshMatcapMaterial", "MeshToonMaterial"}
TEXTURE_KEYS = ("map", "normalMap", "roughnessMap", "metalnessMap", "aoMap",
                "emissiveMap", "alphaMap", "bumpMap", "displacementMap", "envMap")


def hex_rgb(v):
    if not isinstance(v, int):
        return [1.0, 1.0, 1.0]
    return [((v >> 16) & 255) / 255.0, ((v >> 8) & 255) / 255.0,
            (v & 255) / 255.0]


def safe(name):
    return ("".join(c if (c.isalnum() or c in "-_") else "_"
                    for c in str(name))[:48] or "asset")


def convert_material(raw, index, warn):
    kind = raw.get("type", "MeshStandardMaterial")
    name = raw.get("name") or "Material_%d" % index
    out = {
        "id": "mat_%d" % index,
        "name": name,
        "file": "materials/%s_%d.mat" % (safe(name), index),
        "shader": "StandardLit",
        "base_color": hex_rgb(raw.get("color", 0xffffff)),
        "alpha": float(raw.get("opacity", 1.0)),
        "metallic": float(raw.get("metalness", 0.0)),
        "roughness": float(raw.get("roughness", 0.5)),
        "emissive": hex_rgb(raw.get("emissive", 0)),
        "is_blend": bool(raw.get("transparent", False)),
        "is_double_sided": int(raw.get("side", 0)) == 2,
    }
    if kind in MATERIAL_HARD:
        warn.append("material '%s': %s has no automatic mapping; rewrite as "
                    "ShaderLab HLSL by hand (placeholder StandardLit emitted)."
                    % (name, kind))
    elif kind not in MATERIAL_OK:
        warn.append("material '%s': unknown %s -> StandardLit defaults." % (name, kind))
    elif kind != "MeshStandardMaterial":
        warn.append("material '%s': %s approximated by StandardLit "
                    "(clearcoat/specular lost)." % (name, kind))
    if kind == "MeshBasicMaterial":
        out.update(metallic=0.0, roughness=1.0, emissive=list(out["base_color"]))
    for key in TEXTURE_KEYS:
        if raw.get(key) is not None:
            warn.append("material '%s': texture '%s' not imported in IR v1." % (name, key))
    if raw.get("vertexColors"):
        warn.append("material '%s': vertexColors not supported by GltfMeshReader." % name)
    return out


# ---------------------------------------------------------------------------
# (2b) 灯光 / 相机：three.js -> ZEngine 组件语义
#
#   LightComponent.h:23-24   只有 Point(0) / Spot(1)，没有 Directional / Ambient
#   LightComponent.h:132-141 spotAngle 是全角度，m_OuterConeAngle 是半角弧度；
#                            three.js SpotLight.angle 恰好也是半角弧度 => 直传
#   LightComponent.h:62-67   flux = color.rgb * intensity
#   CameraComponent.h:114-119 near/far 刻意不序列化，只有 fov 存得下
#   Camera.h:14-15           CameraParameter.m_Fov
# ---------------------------------------------------------------------------
# three.js intensity 是无量纲标量，ZEngine m_Flux 默认 100。物理量无法严格
# 对齐，这里用经验标定让 intensity=1 ≈ 引擎默认亮度；原始值保留在 IR 的
# source_intensity / source_color 里，方便人工重标定。
LIGHT_FLUX_SCALE = 100.0
LIGHT_DEFAULT_RADIUS = 100.0

SUPPORTED_LIGHTS = ("PointLight", "SpotLight", "DirectionalLight")
GLOBAL_LIGHTS = ("AmbientLight", "HemisphereLight")
# three.js 的 Helper 全是 Line/LineSegments 编辑器可视化，转进场景只会污染
# 画面；Line/Points/Sprite 在 IR v2 里也没有对应组件。这些静默跳过，不再
# 归到 unsupported（那类 warning 现在只留给真正不认识的节点类型）。
QUIET_SKIP = {
    "Line", "LineSegments", "LineLoop", "Points", "Sprite", "Bone", "LOD",
    "GridHelper", "AxesHelper", "CameraHelper", "DirectionalLightHelper",
    "PointLightHelper", "SpotLightHelper", "HemisphereLightHelper",
    "BoxHelper", "Box3Helper", "PlaneHelper", "ArrowHelper",
    "PolarGridHelper", "SkeletonHelper", "RectAreaLightHelper",
}


def dir3(v):
    """方向向量（不含平移、不含 scale）的 three.js -> ZEngine 轴向映射。"""
    return [-float(v[0]), float(v[2]), float(v[1])]


def _qrot(q, v):
    """用 (x,y,z,w) 四元数旋转向量，返回 three.js 坐标系下的结果。"""
    vx, vy, vz = (float(t) for t in v)
    x, y, z, w = (float(t) for t in q)
    n = math.sqrt(x * x + y * y + z * z + w * w) or 1.0
    x, y, z, w = x / n, y / n, z / n, w / n
    uv = (y * vz - z * vy, z * vx - x * vz, x * vy - y * vx)
    uuv = (y * uv[2] - z * uv[1], z * uv[0] - x * uv[2],
           x * uv[1] - y * uv[0])
    return [vx + 2 * (w * uv[0] + uuv[0]),
            vy + 2 * (w * uv[1] + uuv[1]),
            vz + 2 * (w * uv[2] + uuv[2])]


def convert_light(node, warn):
    """返回 IR 的 light 字段；DirectionalLight 是显式标注的降级近似。"""
    kind = node.get("type")
    intensity = float(node.get("intensity", 1.0) or 0.0)
    rgb = hex_rgb(node.get("color", 0xffffff))
    flux = [c * intensity * LIGHT_FLUX_SCALE for c in rgb]
    distance = float(node.get("distance", 0.0) or 0.0)
    radius = distance if distance > 0 else LIGHT_DEFAULT_RADIUS
    if distance <= 0:
        warn.append("light '%s': three.js distance=0 means infinite range; "
                    "clamped to ZEngine radius=%g."
                    % (node.get("name", kind), LIGHT_DEFAULT_RADIUS))
    out = {"kind": "point", "flux": flux, "radius": radius,
           "source_color": rgb, "source_intensity": intensity,
           "approx": kind == "DirectionalLight"}
    if kind == "SpotLight":
        angle = min(float(node.get("angle", math.pi / 6) or 0.0), 1.5707)
        penumbra = min(max(float(node.get("penumbra", 0.0) or 0.0), 0.0), 1.0)
        # three.js toJSON() 对灯只写 matrix，没有 position/quaternion 字段
        # （实测 lighting-directional.json）。旋转必须从 matrix 里取。
        _, lq, _ = matrix_trs(node.get("matrix") or
                              [1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1])
        local = _qrot(lq, (0, 0, -1))
        out.update({"kind": "spot", "outer_cone": angle,
                    "inner_cone": angle * (1.0 - penumbra),
                    "direction": dir3(local)})
        warn.append("SpotLight '%s': direction derived from local -Z rotated by "
                    "the node quaternion; three.js target world position is not "
                    "resolved. Verify visually." % node.get("name", "?"))
    if kind == "DirectionalLight":
        warn.append("DirectionalLight '%s' downgraded to a POINT light: "
                    "LightComponent only has Point/Spot (LightComponent.h:23-24). "
                    "For a true directional light, set "
                    "GlobalRenderingRes.m_DirectionalLight by hand -- see "
                    "lighting.recommended.json." % node.get("name", "?"))
    return out


def make_camera(meta_cam, scale, warn):
    """three.js 的 camera 不属于 scene.toJSON()，由导出钩子单独放在 meta 里。"""
    if not meta_cam:
        warn.append("no camera in project.json (three.js camera is NOT part of "
                    "scene.toJSON()); synthesized a default ZEngine camera at "
                    "(0,5,0) looking -Y, fov=50. Call "
                    "toProjectJSON(scene, window.camera) for a faithful port.")
        return {"name": "Main Camera", "position": [0.0, 5.0, 0.0],
                "quaternion": [0.0, 0.0, 0.0, 1.0], "scale": [1.0, 1.0, 1.0],
                "camera": {"fov": 50.0, "near": 0.3, "far": 1000.0,
                           "mode": "free", "main": True,
                           "source": "synthesized"}}
    fov = float(meta_cam.get("fov", 50.0) or 50.0)
    if meta_cam.get("type") == "OrthographicCamera":
        warn.append("OrthographicCamera has no serializable ZEngine equivalent "
                    "(CameraComponent stores fov only); used perspective fov=50.")
        fov = 50.0
    return {
        "name": "Main Camera",
        "position": pos3(meta_cam.get("position") or [0, 0, 5], scale),
        "quaternion": quat4(meta_cam.get("quaternion") or [0, 0, 0, 1]),
        "scale": [1.0, 1.0, 1.0],
        "camera": {"fov": fov,
                   "near": float(meta_cam.get("near", 0.3) or 0.3),
                   "far": float(meta_cam.get("far", 1000.0) or 1000.0),
                   "mode": "free", "main": True, "source": "three_camera"},
    }


# ---------------------------------------------------------------------------
# (3) 脚本 GUID：复现 ScriptRegistry.cpp:979-989
# ---------------------------------------------------------------------------
_FNV_OFF, _FNV_PRIME, _M64 = 0xcbf29ce484222325, 0x100000001b3, (1 << 64) - 1


def _fnv(data, seed):
    h = seed & _M64
    for b in data:
        h = ((h ^ b) * _FNV_PRIME) & _M64
    return h


def guid(rel_path):
    """DeterministicGuidFromPath：Windows 上 toPathKey 小写化(:133-145)。"""
    stored = rel_path.replace("\\", "/")
    key = stored.lower() if os.name == "nt" else stored
    raw = key.encode("utf-8")
    hi = _fnv(raw, _FNV_OFF)
    lo = _fnv(raw, (hi ^ 0x9e3779b97f4a7c15) & _M64)
    return "%016x%016x" % (hi, lo)


# ---------------------------------------------------------------------------
# (4) 几何: BufferGeometry -> glTF 2.0 (.gltf + .bin)
# ---------------------------------------------------------------------------
def _values(attr, size, count):
    a = list((attr or {}).get("array") or [])
    a += [0.0] * max(0, count * size - len(a))
    return [float(v) for v in a[:count * size]]


def emit_gltf(geo, index, out_dir, warn, dry_run=False):
    data = geo.get("data") or {}
    attrs = data.get("attributes") or {}
    pa = attrs.get("position")
    if not pa:
        warn.append(
            "geometry[%d] type=%s: no POSITION attributes; SKIPPED. If this is a "
            "built-in three.js geometry (Box/Sphere/Cone/...), its toJSON() only "
            "serializes constructor parameters -- export via "
            "normalizeSceneForExport(scene) from --emit-export-hook."
            % (index, geo.get("type", "?")))
        return None
    count = int(pa.get("count") or len(pa.get("array") or []) // 3)
    if count <= 0:
        warn.append("geometry[%d]: empty positions; skipped." % index)
        return None
    pos = _values(pa, 3, count)
    na = attrs.get("normal")
    ua = attrs.get("uv") or attrs.get("texcoord")
    normal = _values(na, 3, count) if na else None
    uv = _values(ua, 2, count) if ua else None
    if normal is None:
        warn.append("geometry[%d]: no NORMAL; reader substitutes (0,1,0)." % index)
    if uv is None:
        warn.append("geometry[%d]: no UV; reader substitutes zeros." % index)
    idx = [int(v) for v in (data.get("index") or {}).get("array") or []] \
        or list(range(count))
    # 截断索引会静默产出错误网格（glTF reader 甚至会报 no triangle geometry）。
    # 非三角形拓扑 / 越界索引一律跳过整个几何，并给出明确 warning。
    if not idx or len(idx) % 3:
        warn.append("geometry[%d]: %d indices is not a positive multiple of 3 "
                    "(Line/Points topology or non-triangle mesh); SKIPPED."
                    % (index, len(idx)))
        return None
    if min(idx) < 0 or max(idx) >= count:
        warn.append("geometry[%d]: index out of range [0,%d); SKIPPED."
                    % (index, count))
        return None

    blob = bytearray()
    views, accessors = [], []

    def segment(payload, target):
        while len(blob) % 4:
            blob.append(0)
        off = len(blob)
        blob.extend(payload)
        views.append({"buffer": 0, "byteOffset": off,
                      "byteLength": len(payload), "target": target})
        return len(views) - 1

    def accessor(vals, size, bounds=False):
        view = segment(b"".join(struct.pack("<f", v) for v in vals), 34962)
        acc = {"bufferView": view, "componentType": 5126,
               "count": len(vals) // size,
               "type": "VEC3" if size == 3 else "VEC2"}
        if bounds:
            for axis in range(size):
                col = vals[axis::size]
                acc.setdefault("min", []).append(min(col))
                acc.setdefault("max", []).append(max(col))
        accessors.append(acc)
        return len(accessors) - 1

    amap = {"POSITION": accessor(pos, 3, True)}
    if normal is not None:
        amap["NORMAL"] = accessor(normal, 3)
    if uv is not None:
        amap["TEXCOORD_0"] = accessor(uv, 2)
    iview = segment(b"".join(struct.pack("<I", v) for v in idx), 34963)
    accessors.append({"bufferView": iview, "componentType": 5125,
                      "count": len(idx), "type": "SCALAR"})
    doc = {
        "asset": {"version": "2.0", "generator": "threejs_to_zengine.py"},
        "buffers": [{"byteLength": len(blob), "uri": "g%d.bin" % index}],
        "bufferViews": views, "accessors": accessors,
        "meshes": [{"primitives": [{"attributes": amap,
                                    "indices": len(accessors) - 1, "mode": 4}]}],
        "nodes": [{"mesh": 0}], "scenes": [{"nodes": [0]}], "scene": 0,
    }
    name = "g%d" % index
    if not dry_run:
        gdir = out_dir / "geometry"
        gdir.mkdir(parents=True, exist_ok=True)
        (gdir / (name + ".bin")).write_bytes(bytes(blob))
        (gdir / (name + ".gltf")).write_text(
            json.dumps(doc, separators=(",", ":")), encoding="utf-8")
    return {"id": "geo_%d" % index, "name": geo.get("name") or name,
            "gltf": "geometry/%s.gltf" % name,
            "file": "geometry/%s.mesh.zasset" % name,
            "source_vertices": count, "source_indices": len(idx)}


# ---------------------------------------------------------------------------
# (5) project.json -> IR
# ---------------------------------------------------------------------------
def convert(doc, out_dir, asset_prefix, scale, script_map, warn, dry_run=False):
    geos, mats, scripts, objects = [], [], [], []
    geo_by_uuid, mat_by_uuid = {}, {}
    generated_now = []

    root = doc.get("object")
    if not root:
        raise ValueError("project.json has no 'object' root (not scene.toJSON())")

    # scene.toJSON() 把 Line / LineSegments / Points / Sprite 的几何也放进
    # geometries[]，但它们不是三角形拓扑。只转换真正被 Mesh 引用的几何，
    # 从源头避免生成无意义的 .zasset（IR v1 本就不转换这些节点类型）。
    mesh_geoms = set()

    def collect(n):
        if n.get("type") == "Mesh" and isinstance(n.get("geometry"), str):
            mesh_geoms.add(n["geometry"])
        for c in n.get("children") or []:
            collect(c)

    collect(root)

    for i, g in enumerate(doc.get("geometries") or []):
        if g.get("uuid") not in mesh_geoms:
            warn.append("geometry[%d] type=%s: not referenced by any Mesh "
                        "(Line/Points/unused); skipped."
                        % (i, g.get("type", "?")))
            continue
        item = emit_gltf(g, i, out_dir, warn, dry_run)
        if item:
            # 本次运行刚写出的源资产不能被下一行的 protect 检查误判为
            # 「人工改过」（manifest 里还没有它们的记录）。
            if not dry_run:
                generated_now += [item["gltf"], item["gltf"].replace(".gltf", ".bin")]
            item["asset"] = "%s/%s" % (asset_prefix, item["file"])
            geos.append(item)
            if g.get("uuid"):
                geo_by_uuid[g["uuid"]] = item["id"]
    for i, m in enumerate(doc.get("materials") or []):
        item = convert_material(m, i, warn)
        item["asset"] = "%s/%s" % (asset_prefix, item["file"])
        mats.append(item)
        if m.get("uuid"):
            mat_by_uuid[m["uuid"]] = item["id"]

    smap = script_map or {}
    script_ids = {}
    for name, spec in sorted(smap.items()):
        rel = spec.get("file") or "Scripts/%s.ts" % safe(name)
        sid = "scr_%d" % len(scripts)
        scripts.append({"id": sid, "name": name, "file": rel,
                        "guid": guid(rel),
                        "class_name": spec.get("class_name") or safe(name)})
        script_ids[name] = sid

    unsupported = set()
    identity = [1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1]
    global_lighting = {"ambient": [0.0, 0.0, 0.0],
                       "directional": None, "sky": None}

    by_uuid = {}

    def index(n):
        if n.get("uuid"):
            by_uuid[n["uuid"]] = n
        for c in n.get("children") or []:
            index(c)

    index(root)

    def make_object(node, kind, parent_id):
        oid = "obj_%d" % len(objects)
        p, q, s = matrix_trs(node.get("matrix") or identity)
        if node.get("position"):
            p = list(node["position"])
        if node.get("quaternion"):
            q = list(node["quaternion"])
        if node.get("scale"):
            s = list(node["scale"])
        muuid = node.get("material")
        if isinstance(muuid, list):
            if len(muuid) > 1:
                warn.append("object '%s': %d materials; only first used."
                            % (node.get("name", "?"), len(muuid)))
            muuid = muuid[0] if muuid else None
        name = node.get("name") or kind
        obj = {"id": oid, "name": name, "parent": parent_id,
               "position": pos3(p, scale), "quaternion": quat4(q),
               "scale": scale3(s),
               "geometry": geo_by_uuid.get(node.get("geometry")),
               "material": mat_by_uuid.get(muuid)}
        if name in smap:
            obj["script"] = {"id": script_ids[name],
                             "fields": smap[name].get("fields") or {}}
        objects.append(obj)
        return oid

    def directional_advice(node):
        """给 lighting.recommended.json 的方向光建议值（非场景组件）。"""
        intensity = float(node.get("intensity", 1.0) or 0.0)
        rgb = hex_rgb(node.get("color", 0xffffff))
        pos, _, _ = matrix_trs(node.get("matrix") or
                               [1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1])
        if not any(pos):
            pos = [0.0, 1.0, 0.0]
        # three.js 的 DirectionalLight.target 默认不 add 到 scene，所以
        # scene.toJSON() 里通常找不到它；找不到就按原点当目标。
        tgt = by_uuid.get(node.get("target")) if isinstance(
            node.get("target"), str) else None
        tpos = (matrix_trs(tgt.get("matrix") or
                           [1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1])[0]
                if tgt else [0, 0, 0])
        d = [float(tpos[i]) - float(pos[i]) for i in range(3)]
        n = math.sqrt(sum(x * x for x in d)) or 1.0
        return {"color": [c * intensity for c in rgb],
                "direction": [x / n for x in dir3(d)]}

    def collect_global(node, kind):
        intensity = float(node.get("intensity", 1.0) or 0.0)
        rgb = hex_rgb(node.get("color", 0xffffff))
        if kind == "HemisphereLight":
            warn.append("HemisphereLight: sky color folded into ambient; "
                        "groundColor has no ZEngine equivalent.")
        for i in range(3):
            global_lighting["ambient"][i] += rgb[i] * intensity
        warn.append("%s has no per-object ZEngine component (LightComponent "
                    "is Point/Spot only); recorded in lighting.recommended.json "
                    "for GlobalRenderingRes." % kind)

    def walk(node, parent_id):
        kind = node.get("type", "Object3D")
        oid = None
        if kind in ("SkinnedMesh", "InstancedMesh"):
            unsupported.add(kind)
        elif kind in ("Group", "Object3D", "Scene", "Mesh"):
            oid = make_object(node, kind, parent_id)
        elif kind in SUPPORTED_LIGHTS:
            oid = make_object(node, kind, parent_id)
            objects[-1]["light"] = convert_light(node, warn)
            if kind == "DirectionalLight" and not global_lighting["directional"]:
                global_lighting["directional"] = directional_advice(node)
        elif kind in ("PerspectiveCamera", "OrthographicCamera"):
            oid = make_object(node, kind, parent_id)
            meta = {"type": kind, "fov": node.get("fov", 50.0),
                    "near": node.get("near", 0.3), "far": node.get("far", 1000.0),
                    "position": node.get("position") or [0, 0, 5],
                    "quaternion": node.get("quaternion") or [0, 0, 0, 1]}
            objects[-1]["camera"] = make_camera(meta, scale, warn)["camera"]
            objects[-1]["camera"]["main"] = False
            objects[-1]["camera"]["source"] = "scene_graph"
        elif kind in GLOBAL_LIGHTS:
            collect_global(node, kind)
        elif kind in QUIET_SKIP:
            pass
        else:
            unsupported.add(kind)
        nxt = oid if oid else parent_id
        for child in node.get("children") or []:
            walk(child, nxt)

    walk(root, None)

    doc_meta = doc.get("meta") or {}
    bg = doc_meta.get("three_background")
    raw_bg = root.get("background")
    # scene.background 在 scene.toJSON() 里是 object.background（int hex）；
    # 导出钩子的 meta.three_background 只是给非标准导出路径的兜底。
    if isinstance(raw_bg, int):
        global_lighting["sky"] = hex_rgb(raw_bg)
    elif isinstance(bg, dict) and isinstance(bg.get("color"), int):
        global_lighting["sky"] = hex_rgb(bg["color"])

    meta_cam = doc_meta.get("three_camera")
    if meta_cam:
        cam = make_camera(meta_cam, scale, warn)
        cam.update({"id": "obj_%d" % len(objects), "parent": None})
        objects.append(cam)
    cams = [o for o in objects if "camera" in o]
    if not cams:
        cam = make_camera(None, scale, warn)
        cam.update({"id": "obj_%d" % len(objects), "parent": None})
        objects.append(cam)
    elif not any(o["camera"]["main"] for o in cams):
        cams[0]["camera"]["main"] = True
        warn.append("camera came from the scene graph; promoted to main camera.")
    if meta_cam:
        warn.append("camera near/far are NOT serialized by CameraComponent "
                    "(CameraComponent.h:114-119); kept in IR only, set them at "
                    "runtime via SetNearClipPlane/SetFarClipPlane.")

    for kind in sorted(unsupported):
        warn.append("node type '%s' not converted in IR v2 (manual port needed)." % kind)
    if not scripts:
        warn.append("no script_map: animate() must be rewritten as "
                    "Behaviour.OnUpdate(dt) by hand.")
    return {
        "schema": SCHEMA_IR,
        "meta": {"coordinate_transform": COORD_DESC,
                 "coordinate_quat_xyzw": list(COORD_Q), "scale": scale,
                 "asset_prefix": asset_prefix, "color_mode": "identity"},
        "root": str(Path(out_dir).resolve()).replace("\\", "/"),
        "geometries": geos, "materials": mats, "scripts": scripts,
        "objects": objects, "global_lighting": global_lighting,
        "warnings": warn, "protect": [],
        "generated_now": generated_now,
    }
