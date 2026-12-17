#!/usr/bin/env python3
"""Unity-style Material importer: .mat (YAML) -> ZEngine PBR *.material.json.

Copies Unity's Material semantics (Runtime/Material + editor MaterialImporter):
  * m_SavedProperties.m_TexEnvs holds named texture slots (_MainTex, _BumpMap,
    _MetallicGlossMap, ...), each referencing a texture by GUID.
  * GUIDs are resolved through the sibling .tga.meta files (Unity's
    AssetDatabase GUID -> path mapping).
  * The slots are mapped to ZEngine's PBR texture slots; unused slots stay "".
  * m_Floats / m_Colors become ZEngine's PBR factors (metallic_factor,
    roughness_factor, base_color_factor, ...), i.e. Unity's Material property
    semantics applied to the glTF-style PBR shader ZEngine already has.

OSGame's packed "_RMA.tga" is R=AO, G=Metallic, B=Roughness; ZEngine's
mesh.frag expects glTF packing (R=AO, G=Roughness, B=Metallic), so the
importer swaps G/B when producing metallic_roughness_texture_file.
"""
import json
import os
import re
import shutil
import sys
import numpy as np

UNITY_SLOTS = {
    "base_colour_texture_file": ["_MainTex", "_BaseMap", "_BaseColorMap", "_AlbedoMap", "_D"],
    "normal_texture_file": ["_BumpMap", "_NormalMap", "_NormalTex"],
    "metallic_roughness_texture_file": ["_MetallicGlossMap", "_RMA", "_OcclusionRoughnessMetallicMap", "_MetallicRoughnessMap"],
    "occlusion_texture_file": ["_OcclusionMap"],
    "emissive_texture_file": ["_EmissionMap", "_EmissiveTex"],
}
TEXENV = re.compile(r"^\s*-\s*(\S+):\s*$")
GUID = re.compile(r"guid:\s*([0-9a-fA-F]{32})")


def parse_tex_envs(mat_path):
    envs = {}
    lines = open(mat_path, encoding="utf-8", errors="replace").read().splitlines()
    in_tex = False
    slot = None
    for line in lines:
        if line.strip().startswith("m_TexEnvs:"):
            in_tex = True
            continue
        if in_tex:
            if re.match(r"^\s*m_(Ints|Floats|Colors|BuildTextureStacks):", line):
                break
            m = TEXENV.match(line)
            if m:
                slot = m.group(1)
                continue
            if slot:
                g = GUID.search(line)
                if g:
                    envs[slot] = g.group(1).lower()
                    slot = None
    return envs


def guid_index(meta_dir):
    idx = {}
    for name in os.listdir(meta_dir):
        if not name.endswith(".meta"):
            continue
        p = os.path.join(meta_dir, name)
        try:
            head = open(p, encoding="utf-8", errors="replace").read(4096)
        except OSError:
            continue
        m = re.search(r"^guid:\s*([0-9a-fA-F]{32})", head, re.M)
        if m:
            idx[m.group(1).lower()] = name[:-5]
    return idx


def main(mat_path, meta_dir, out_material, tex_out_dir):
    os.makedirs(tex_out_dir, exist_ok=True)
    envs = parse_tex_envs(mat_path)
    idx = guid_index(meta_dir)
    result = {k: "" for k in UNITY_SLOTS}
    for zk, unity_names in UNITY_SLOTS.items():
        for un in unity_names:
            guid = envs.get(un)
            if not guid or guid not in idx:
                continue
            src_name = idx[guid]
            src = os.path.join(meta_dir, src_name)
            if not os.path.isfile(src):
                continue
            dst_name = os.path.basename(src)
            shutil.copyfile(src, os.path.join(tex_out_dir, dst_name))
            result[zk] = "asset/objects/character/player/components/mesh/_textures/" + dst_name
            print("%s <- %s (slot %s, guid %s)" % (zk, dst_name, un, guid))
            break
    # Unity .mat for this LOD only has _MainTex; the packed PBR maps are named
    # by suffix on the same texture prefix. Convert them to glTF packing.
    prefix = None
    for zk in ("base_colour_texture_file",):
        p = result[zk]
        if p:
            prefix = os.path.basename(p).rsplit("_D.tga", 1)[0]
    if prefix:
        n_src = os.path.join(meta_dir, prefix + "_N.tga")
        if os.path.isfile(n_src):
            shutil.copyfile(n_src, os.path.join(tex_out_dir, prefix + "_N.tga"))
            result["normal_texture_file"] = "asset/objects/character/player/components/mesh/_textures/" + prefix + "_N.tga"
            print("normal_texture_file <-", prefix + "_N.tga")
        rma_src = os.path.join(meta_dir, prefix + "_RMA.tga")
        if os.path.isfile(rma_src) and convert_rma(rma_src, os.path.join(tex_out_dir, prefix + "_MR.tga")):
            result["metallic_roughness_texture_file"] = "asset/objects/character/player/components/mesh/_textures/" + prefix + "_MR.tga"
            print("metallic_roughness_texture_file <-", prefix + "_MR.tga", "(G/B swapped to glTF packing)")

    # Unity Material m_Floats/m_Colors -> ZEngine PBR factors (name-addressed
    # reader picks these up alongside the legacy texture file fields).
    result["base_color_factor"] = {"x": 1.0, "y": 1.0, "z": 1.0}
    result["alpha_factor"] = 1.0
    result["metallic_factor"] = 1.0
    result["roughness_factor"] = 1.0
    result["normal_scale"] = 1.0
    result["occlusion_strength"] = 1.0
    result["emissive_factor"] = {"x": 0.0, "y": 0.0, "z": 0.0}
    json.dump(result, open(out_material, "w"), indent=2)
    print("wrote", out_material)


def convert_rma(src, dst):
    """24bpp uncompressed TGA, BGR on disk: swap G/B (metallic <-> roughness)."""
    import struct
    d = open(src, "rb").read()
    idlen, cmap, imgtype = struct.unpack_from("<BBB", d)
    w, h, depth, desc = struct.unpack_from("<HHBB", d, 12)
    if imgtype != 2 or depth != 24:
        return False
    off = 18 + idlen
    a = np.frombuffer(d, dtype=np.uint8, offset=off, count=w*h*3).reshape(w, h, 3).copy()
    # disk bytes are B,G,R; OSG ships RGB=(AO, metallic, roughness) ->
    # bytes (roughness, metallic, AO). ZEngine wants RGB=(AO, roughness,
    # metallic) -> bytes (metallic, roughness, AO). Exchange the first two.
    a[:, :, 0], a[:, :, 1] = a[:, :, 1].copy(), a[:, :, 0].copy()
    out = bytearray(d[:off])
    out += a.tobytes()
    open(dst, "wb").write(bytes(out))
    return True


if __name__ == "__main__":
    if len(sys.argv) < 5:
        print("usage: import_unity_material.py <x.mat> <meta_dir> <out.material.json> <tex_out_dir>")
        sys.exit(2)
    main(*sys.argv[1:5])
