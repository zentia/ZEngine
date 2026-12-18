#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""three.js 工程 -> ZEngine 原生项目：可重跑转换流水线（CLI 前端）。

    three.js --[export hook: scene.toJSON()]--> project.json
             --[本脚本 + threejs_port_core.py]--> port.ir.json + geometry/*.gltf + Scripts/*.ts
             --[ThreeJsBaker: 引擎自己的 writer]--> *.zasset / *.mat / *.scene
             --[baker 内建读回断言]--> baker_report.json

不手写 .scene/.mat YAML：PPtr/ImmediatePtr 的 (m_FileID,m_PathID) 引用与
GetInstanceIDFromPathAndFileID 身份必须由引擎 resolver 生成
(YamlObjectGraph.h:30-34,69-74; AssetMigrator.cpp:11-13)。

「以后改项目」：产物是文本可 diff；port_manifest.json 记录每个产物 sha256；
产物被人工改过就加入 IR 的 protect 列表让 baker 跳过写出（不冲掉修改），
只报 warning；--overwrite 才强制覆盖。

退出码 0 成功 / 1 转换或校验失败 / 2 环境前置失败。
"""
from __future__ import annotations

import argparse
import hashlib
import json
import subprocess
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from threejs_port_core import convert, guid  # noqa: E402

SCHEMA_MANIFEST = "zengine.threejs-port.manifest/v1"

EXPORT_HOOK = """// three.js 侧导出钩子：把场景序列化成转换器吃的 project.json。
//
// 为什么需要 normalizeSceneForExport：
//   three.js r179 的 BoxGeometry / SphereGeometry / ... 带 .parameters，其
//   toJSON() 只写构造参数（width/height/...），不写 data.attributes 顶点数组。
//   ExtrudeGeometry / ShapeGeometry 更麻烦：它们覆盖了 toJSON() 并无条件访问
//   this.parameters.shapes —— 无论 delete parameters 还是换成不带 parameters
//   的浅视图，都会抛 "Cannot read properties of undefined (reading 'shapes')"。
//   故直接给这些实例装一个 toJSON，显式输出 attributes / index，绕开 three.js
//   的全部参数化分支。不改顶点数据，只换一种等价的序列化形式。
export function normalizeSceneForExport(scene) {
  scene.traverse((o) => {
    const g = o.geometry;
    if (!g || g.parameters === undefined || !g.attributes ||
        !g.attributes.position) return;
    const attrs = {};
    for (const [k, a] of Object.entries(g.attributes)) {
      const arr = a.array || (a.data && a.data.array);
      if (!arr) continue;
      attrs[k] = { itemSize: a.itemSize, type: arr.constructor.name,
                   array: Array.from(arr), normalized: !!a.normalized };
    }
    const geoData = { uuid: g.uuid, type: 'BufferGeometry',
                      name: g.name || '', data: { attributes: attrs } };
    if (g.index) {
      const ia = g.index.array || (g.index.data && g.index.data.array);
      if (ia) geoData.data.index = { type: ia.constructor.name,
                                     array: Array.from(ia) };
    }
    g.toJSON = function () {
      return { metadata: { version: 4.7, type: 'BufferGeometry',
                           generator: 'normalizeSceneForExport' },
               ...geoData };
    };
  });
  return scene;
}

// three.js 的 camera / renderer 是应用级对象，不属于 scene，所以
// scene.toJSON() 里根本没有相机。ZEngine 的相机是场景内组件，故这里把
// camera 参数单独放进 meta.three_camera 一起导出。
export function toProjectJSON(scene, camera = null) {
  const doc = normalizeSceneForExport(scene).toJSON();
  doc.meta = doc.meta || {};
  if (camera) {
    doc.meta.three_camera = {
      type: camera.type || 'PerspectiveCamera',
      fov: camera.fov ?? 50, near: camera.near ?? 0.1, far: camera.far ?? 2000,
      aspect: camera.aspect ?? 1, zoom: camera.zoom ?? 1,
      position: camera.position ? camera.position.toArray() : [0, 0, 5],
      quaternion: camera.quaternion ? camera.quaternion.toArray() : [0, 0, 0, 1],
    };
  }
  if (scene.background && scene.background.isColor) {
    doc.meta.three_background = { color: scene.background.getHex() };
  }
  return doc;
}

export function downloadProjectJSON(scene, camera = null,
                                    filename = 'project.json') {
  const blob = new Blob([JSON.stringify(toProjectJSON(scene, camera))],
                        {type: 'application/json'});
  const a = document.createElement('a');
  a.href = URL.createObjectURL(blob); a.download = filename; a.click();
  setTimeout(() => URL.revokeObjectURL(a.href), 1000);
}

// Node / 浏览器:
//   import fs from 'node:fs';
//   import { toProjectJSON } from './threejs_export_scene.js';
//   fs.writeFileSync('project.json',
//     JSON.stringify(toProjectJSON(scene, camera)));
"""

SPIN_TS = """// Generated skeleton -- edit freely, it is protected from being overwritten
// on the next conversion run (see port_manifest.json / --overwrite).
//
// three.js `function animate() {{ obj.rotation.y += 0.01; }}` has no automatic
// equivalent; per-frame logic must be rewritten into OnUpdate(dt).
// ZEngine is Z-up (doc/VECTOR_QUATERNION_SCRIPT_API.md:42): +Z up, -Y forward,
// -X right, so three.js rotating about Y maps to rotating about +Z here.
//
// Vector3 is a `declare interface` marshalled as a plain JS object -- use an
// object literal, NOT `new Vector3(...)` (see Bootstrap.ts:119-121, Mover.ts:634).
export class {cls} extends Behaviour {{
    speed: number = 2.0;

    OnUpdate(delta_time: number): void {{
        const p = this.transform.GetLocalPosition();
        this.transform.SetLocalPosition({{
            x: p.x + this.speed * delta_time, y: p.y, z: p.z
        }});
    }}
}}
"""


def sha(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def fixture():
    """最小 three.js scene.toJSON()：Group(1,2,3) > 立方体 Mesh。"""
    v, n, uv, idx = [], [], [], []
    faces = [
        ((1, 0, 0), [(1, -1, -1), (1, -1, 1), (1, 1, 1), (1, 1, -1)]),
        ((-1, 0, 0), [(-1, -1, 1), (-1, -1, -1), (-1, 1, -1), (-1, 1, 1)]),
        ((0, 1, 0), [(-1, 1, -1), (1, 1, -1), (1, 1, 1), (-1, 1, 1)]),
        ((0, -1, 0), [(-1, -1, 1), (1, -1, 1), (1, -1, -1), (-1, -1, -1)]),
        ((0, 0, 1), [(-1, -1, 1), (1, -1, 1), (1, 1, 1), (-1, 1, 1)]),
        ((0, 0, -1), [(1, -1, -1), (-1, -1, -1), (-1, 1, -1), (1, 1, -1)]),
    ]
    for f, (nrm, corners) in enumerate(faces):
        for i, c in enumerate(corners):
            v += list(c)
            n += list(nrm)
            uv += [[0, 0], [1, 0], [1, 1], [0, 1]][i]
        b = f * 4
        idx += [b, b + 1, b + 2, b, b + 2, b + 3]
    ident = [1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1]
    return {
        "metadata": {"version": 4.6, "type": "Object", "generator": "Object3D.toJSON"},
        "meta": {"three_camera": {"type": "PerspectiveCamera", "fov": 55.0,
                                  "near": 0.1, "far": 1000.0,
                                  "position": [0, 0, 8],
                                  "quaternion": [0, 0, 0, 1]}},
        "geometries": [{"uuid": "geo-cube", "type": "BufferGeometry", "name": "Cube",
                        "data": {"attributes": {
                            "position": {"itemSize": 3, "type": "Float32Array", "array": v},
                            "normal": {"itemSize": 3, "type": "Float32Array", "array": n},
                            "uv": {"itemSize": 2, "type": "Float32Array", "array": uv}},
                            "index": {"type": "Uint16Array", "array": idx}}}],
        "materials": [{"uuid": "mat-cube", "type": "MeshStandardMaterial",
                       "name": "CubeMat", "color": 0x3366cc, "metalness": 0.35,
                       "roughness": 0.6, "opacity": 1.0, "transparent": False, "side": 0}],
        "object": {"uuid": "scene", "type": "Scene", "name": "Scene", "matrix": ident,
                   "background": 0x2c3e50,
                   "children": [
                       {"uuid": "grp", "type": "Group", "name": "Root",
                        "matrix": [1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 1, 2, 3, 1],
                        "children": [{
                            "uuid": "mesh", "type": "Mesh", "name": "ThreeJsCube",
                            "geometry": "geo-cube", "material": "mat-cube",
                            "matrix": ident}]},
                       {"uuid": "amb", "type": "AmbientLight", "name": "Ambient",
                        "color": 0xffffff, "intensity": 0.2, "matrix": ident},
                       {"uuid": "key", "type": "PointLight", "name": "KeyPoint",
                        "color": 0xffddaa, "intensity": 1.0, "distance": 0,
                        "decay": 2, "matrix": [1, 0, 0, 0, 0, 1, 0, 0,
                                               0, 0, 1, 0, 3, 4, 5, 1]},
                       {"uuid": "sun", "type": "DirectionalLight", "name": "Sun",
                        "color": 0xffffff, "intensity": 1.0,
                        "matrix": [1, 0, 0, 0, 0, 1, 0, 0,
                                   0, 0, 1, 0, 0, 15, 15, 1],
                        "target": "target-not-in-scene"},
                   ]},
    }


LIGHTING_FILE = "lighting.recommended.json"


def lighting_recommendation(ir):
    """全局光建议值：GlobalRenderingRes 的 URL 由 ZEditor.ini:9 硬编码，
    转换器不能也不该改全局配置，只产出可 diff 的建议文件供人工合并。"""
    gl = ir.get("global_lighting") or {}

    def rgb(v):
        return {"r": round(float(v[0]), 6), "g": round(float(v[1]), 6),
                "b": round(float(v[2]), 6)}

    out = {
        "_why": ("LightComponent only has Point/Spot (LightComponent.h:23-24). "
                 "AmbientLight / HemisphereLight have no per-object component, "
                 "and DirectionalLight was downgraded to a Point light in "
                 "main.scene. Merge these values into "
                 "engine/asset/global/rendering.global.json by hand: "
                 "ZEditor.ini:9 hard-codes that URL, so the converter never "
                 "edits global config."),
        "_format": "field names match engine/asset/global/rendering.global.json",
        "ambient_light": rgb(gl.get("ambient") or [0, 0, 0]),
    }
    if gl.get("sky"):
        out["sky_color"] = rgb(gl["sky"])
    d = gl.get("directional")
    if d:
        out["directional_light"] = {
            "direction": {"x": round(float(d["direction"][0]), 6),
                          "y": round(float(d["direction"][1]), 6),
                          "z": round(float(d["direction"][2]), 6)},
            "color": rgb(d["color"]),
        }
        out["_direction_sign"] = ("three.js (target - position) mapped by "
                                  "p=(-x,z,y). The sign convention of "
                                  "GlobalRenderingRes.m_Direction is disputed "
                                  "(AppleSceneBlitSmokeTest.cpp:904); verify "
                                  "visually before trusting it.")
    return (json.dumps(out, indent=2, ensure_ascii=False) + "\n").encode("utf-8")


def find_baker(explicit):
    if explicit:
        return Path(explicit) if Path(explicit).is_file() else None
    here = Path(__file__).resolve().parent.parent
    candidates = [here / "bin" / "Debug", here / "bin" / "Release",
                  here / "build" / "engine" / "Source" / "Editor" /
                  "AssetPipeline" / "MeshImporter" / "Test" / "Debug"]
    for base in candidates:
        for name in ("ThreeJsBaker.exe", "ThreeJsBaker"):
            p = base / name
            if p.is_file():
                return p
    return None


def apply_protection(ir, out_dir, overwrite, warn, skip):
    man = out_dir / "port_manifest.json"
    prev = {}
    if man.is_file():
        try:
            prev = json.loads(man.read_text(encoding="utf-8")).get("artifacts", {})
        except Exception:
            prev = {}
    expected = []
    for g in ir["geometries"]:
        expected += [g["gltf"], g["gltf"].replace(".gltf", ".bin"), g["file"]]
    expected += [m["file"] for m in ir["materials"]]
    expected += [s["file"] for s in ir["scripts"]]
    expected.append("main.scene")
    expected.append(LIGHTING_FILE)
    for rel in expected:
        p = out_dir / rel
        if rel in skip or not p.is_file() or overwrite:
            continue
        cur = sha(p.read_bytes())
        recorded = prev.get(rel, {}).get("sha256")
        if recorded is None or cur != recorded:
            ir["protect"].append(rel)
            warn.append("HAND-EDITED, will NOT overwrite: %s (--overwrite to force)" % rel)
    return prev


def write_guarded(path, data, protect, rel):
    if rel in protect:
        return "protected"
    if path.is_file() and path.read_bytes() == data:
        return "unchanged"
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(data)
    return "written"


def expected_artifacts(ir):
    out = []
    for g in ir["geometries"]:
        out += [g["gltf"], g["gltf"].replace(".gltf", ".bin"), g["file"]]
    out += [m["file"] for m in ir["materials"]]
    out += [s["file"] for s in ir["scripts"]]
    out.append("main.scene")
    out.append(LIGHTING_FILE)
    return out


def main():
    ap = argparse.ArgumentParser(
        description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--input", help="project.json (three.js scene.toJSON())")
    ap.add_argument("--out", help="ZEngine project output dir")
    ap.add_argument("--asset-prefix", default=None,
                    help="path prefix written INTO .scene (relative to engine/asset)")
    ap.add_argument("--script-map", help="JSON {object_name:{file,class_name,fields}}")
    ap.add_argument("--scale", type=float, default=1.0)
    ap.add_argument("--baker", help="explicit ThreeJsBaker[.exe]")
    ap.add_argument("--skip-baker", action="store_true", help="only emit IR + sources")
    ap.add_argument("--dry-run", action="store_true")
    ap.add_argument("--overwrite", action="store_true")
    ap.add_argument("--emit-fixture", help="write sample project.json + script_map.json")
    ap.add_argument("--emit-export-hook", help="write threejs_export_scene.js")
    ap.add_argument("--json", help="machine-readable result JSON")
    a = ap.parse_args()

    if a.emit_export_hook:
        Path(a.emit_export_hook).parent.mkdir(parents=True, exist_ok=True)
        Path(a.emit_export_hook).write_text(EXPORT_HOOK, encoding="utf-8")
        print("wrote", a.emit_export_hook)
        return 0

    if a.emit_fixture:
        d = Path(a.emit_fixture)
        d.mkdir(parents=True, exist_ok=True)
        (d / "project.json").write_text(json.dumps(fixture(), indent=2), encoding="utf-8")
        (d / "script_map.json").write_text(json.dumps({
            "ThreeJsCube": {"file": "Scripts/Spin.ts", "class_name": "Spin",
                            "fields": {"speed": "2.0"}}}, indent=2), encoding="utf-8")
        print("wrote", d / "project.json", "and script_map.json")
        print("next: python scripts/threejs_to_zengine.py --input %s --out %s "
              "--script-map %s" % (d / "project.json", d / "zengine",
                                   d / "script_map.json"))
        return 0

    if not a.input or not a.out:
        ap.error("--input and --out required (or --emit-fixture / --emit-export-hook)")

    src = Path(a.input)
    out = Path(a.out)
    if not src.is_file():
        print("error: input not found:", src, file=sys.stderr)
        return 1
    try:
        doc = json.loads(src.read_text(encoding="utf-8"))
        smap = json.loads(Path(a.script_map).read_text(encoding="utf-8")) \
            if a.script_map else {}
    except Exception as exc:
        print("error: cannot parse input:", exc, file=sys.stderr)
        return 1

    prefix = a.asset_prefix or ("asset/threejs_port/" + out.name)
    warn = []
    try:
        if not a.dry_run:
            out.mkdir(parents=True, exist_ok=True)
        ir = convert(doc, out, prefix, a.scale, smap, warn, a.dry_run)
    except Exception as exc:
        print("error: conversion failed:", exc, file=sys.stderr)
        return 1

    ir["meta"]["source_sha256"] = sha(src.read_bytes())
    ir["scene_file"] = "main.scene"

    # .ts 骨架单独存放，不混进 IR（IR 只描述结构，源码是另一个产物）。
    ts_sources = {s["file"]: SPIN_TS.format(cls=s["class_name"]).encode("utf-8")
                  for s in ir["scripts"]}

    generated_now = set(ir.pop("generated_now", []))
    if not a.dry_run:
        apply_protection(ir, out, a.overwrite, warn, generated_now)
    ir["warnings"] = warn

    print("=== three.js -> ZEngine converter ===")
    print("input       :", src)
    print("output      :", out)
    print("asset prefix:", prefix)
    n_cam = sum(1 for o in ir["objects"] if "camera" in o)
    n_light = sum(1 for o in ir["objects"] if "light" in o)
    print("geometries  :", len(ir["geometries"]), " materials:", len(ir["materials"]),
          " objects:", len(ir["objects"]), " scripts:", len(ir["scripts"]),
          " cameras:", n_cam, " lights:", n_light)
    print("protect     :", len(ir["protect"]), "hand-edited artifact(s)")
    for w in warn:
        print("  WARN:", w)

    if a.dry_run:
        print("--dry-run: nothing written")
        return 0

    protect = set(ir["protect"])
    actions = {}
    ir_bytes = (json.dumps(ir, indent=2, ensure_ascii=False) + "\n").encode("utf-8")
    actions["port.ir.json"] = write_guarded(out / "port.ir.json", ir_bytes, protect,
                                            "port.ir.json")
    for rel, body in ts_sources.items():
        actions[rel] = write_guarded(out / rel, body, protect, rel)
    actions[LIGHTING_FILE] = write_guarded(
        out / LIGHTING_FILE, lighting_recommendation(ir), protect, LIGHTING_FILE)

    result = {"schema": SCHEMA_MANIFEST, "input_sha256": ir["meta"]["source_sha256"],
              "actions": actions, "warnings": warn, "baker_report": None}

    if not a.skip_baker:
        baker = find_baker(a.baker)
        if baker is None:
            print("error: ThreeJsBaker not found. Build it or pass --baker <path>.",
                  file=sys.stderr)
            return 2
        cmd = [str(baker), str(out / "port.ir.json")]
        print("baker       :", " ".join(cmd))
        proc = subprocess.run(cmd, capture_output=True, text=True)
        if proc.stdout:
            print(proc.stdout.rstrip())
        if proc.stderr:
            print(proc.stderr.rstrip(), file=sys.stderr)
        result["baker_report"] = str(out / "baker_report.json")
        if proc.returncode != 0:
            print("error: baker failed with exit", proc.returncode, file=sys.stderr)
            return 1

    artifacts = {}
    for rel in expected_artifacts(ir):
        p = out / rel
        if p.is_file():
            artifacts[rel] = {"sha256": sha(p.read_bytes()), "bytes": p.stat().st_size}
    artifacts["port.ir.json"] = {"sha256": sha((out / "port.ir.json").read_bytes()),
                                 "bytes": (out / "port.ir.json").stat().st_size}
    (out / "port_manifest.json").write_text(
        json.dumps({"schema": SCHEMA_MANIFEST,
                    "input_sha256": ir["meta"]["source_sha256"],
                    "artifacts": artifacts, "warnings": warn,
                    "baker_report": result["baker_report"]}, indent=2) + "\n",
        encoding="utf-8")

    if a.json:
        Path(a.json).write_text(json.dumps(result, indent=2), encoding="utf-8")
    written = sum(1 for v in actions.values() if v == "written")
    print("\nCLI: %d file(s) written, %d protected (IR + .ts + geometry sources)."
          % (written, len(protect)))
    print("baker: .zasset/.mat/.scene + readback assertions -> baker_report.json")
    print("manifest:", out / "port_manifest.json")
    return 0


if __name__ == "__main__":
    sys.exit(main())
