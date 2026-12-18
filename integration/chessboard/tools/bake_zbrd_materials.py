"""补齐 style-pack 装饰物的 zboard_*.mat 材质（复用模板，只改颜色 + guid）。

unity_scene.py --assets 要求每个 zbrd part 的 mesh AND material 资产都已在 trunk。
装饰物材质 `zboard_<style_id>.mat` 是独立一类（每个装饰物一个），用现网
OSG_Default shader（guid a3ef84c358036d141bdf65720453885b），只覆盖 `_Color`
（对应 style-pack decorations[].color）。

3 个 asset_ready 装饰物（maple/cart/table）的材质已由之前会话生成；
本脚本补齐其余 reference_ready 装饰物的材质。guid 用 `sha256("mat:" + name)`
确定性生成（与 mesh 同口径，只要 .meta 与场景引用一致即可）。

用法：
    python tools/bake_zbrd_materials.py \
        --style style-pack-autumn.json \
        --template G:/OSGame/.../ZEngineChessboard/Materials/zboard_deco_maple.mat \
        --out G:/OSGame/.../ZEngineChessboard
"""

from __future__ import annotations

import argparse
import hashlib
import json
import os
import re


def bake(pack: dict, template_path: str, out_root: str) -> list[str]:
    with open(template_path, "r", encoding="utf-8") as handle:
        template = handle.read().replace("\r\n", "\n")

    mat_dir = os.path.join(out_root, "Materials")
    os.makedirs(mat_dir, exist_ok=True)

    written: list[str] = []
    for deco in pack.get("decorations", []):
        style_id = deco["id"]
        name = "zboard_" + style_id
        mat_path = os.path.join(mat_dir, name + ".mat")
        if os.path.isfile(mat_path):
            continue  # 已存在（asset_ready 的 3 个）
        r, g, b = [float(v) for v in deco["color"][:3]]
        text = template.replace("zboard_deco_maple", name, 1)
        # 覆盖 _AlbedoColor 与 _Color 两个颜色属性
        text = re.sub(
            r"(_AlbedoColor: \{r: )[\d.]+(, g: )[\d.]+(, b: )[\d.]+(, a: )[\d.]+(\})",
            r"\g<1>1\g<2>1\g<3>1\g<4>1\g<5>", text, count=1)
        text = re.sub(
            r"(_Color: \{r: )[\d.]+(, g: )[\d.]+(, b: )[\d.]+(, a: )[\d.]+(\})",
            r"\g<1>%.6f\g<2>%.6f\g<3>%.6f\g<4>1\g<5>" % (r, g, b),
            text, count=1)
        with open(mat_path, "w", encoding="utf-8", newline="\n") as handle:
            handle.write(text)

        guid = hashlib.sha256(("mat:" + name).encode("utf-8")).hexdigest()[:32]
        meta = (
            "fileFormatVersion: 2\n"
            "guid: %s\n"
            "NativeFormatImporter:\n"
            "  externalObjects: {}\n"
            "  mainObjectFileID: 2100000\n"
            "  userData: \n"
            "  assetBundleName: \n"
            "  assetBundleVariant: \n" % guid)
        with open(mat_path + ".meta", "w", encoding="utf-8", newline="\n") as handle:
            handle.write(meta)
        written.append(name)
    return written


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description="补齐装饰物 zboard_*.mat 材质")
    parser.add_argument("--style", required=True, help="style-pack JSON")
    parser.add_argument("--template", required=True, help="现成 zboard_*.mat 模板")
    parser.add_argument("--out", required=True,
                        help="trunk Assets/ZEngineChessboard 目录")
    args = parser.parse_args(argv)

    with open(args.style, "r", encoding="utf-8") as handle:
        pack = json.load(handle)
    written = bake(pack, args.template, args.out)
    print("baked %d materials -> %s/Materials/" % (len(written), args.out))
    for name in written:
        print("  " + name)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
