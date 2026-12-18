"""把 zbrd 的装饰物 part 烘焙成 Unity .asset Mesh + .meta（离线，零 Editor）。

补齐「zbrd -> .asset」这一环：`unity_scene.py --assets` 会从 trunk 的
`Assets/ZEngineChessboard/Meshes/<part>.asset.meta` 读每个 part 的 guid，所以
每个 zbrd part（含装饰物 box 代理）都需要一个 .asset。

核心几何（core_slab / frame_* / anchor_* / sky@*）由 board-spec.json 冻结、
跨 style-pack 不变，直接复用 trunk 里已有的 .asset（星海那批），不重新烘焙。
本脚本只烘焙 style-pack 的装饰物（decoration_* / interactable_*，zbrd 里是
box 代理几何，顶点已是世界坐标，等混元图生 3D 的真实 glb 就绪后由
ExternalMeshRoot 运行时 binder 替换）。

坐标约定：不做翻转。zbrd 是 glTF Y-up 右手系，翻转由 Unity 运行时
`Project8ArtField.ShowAndSetFieldTransform` 绕 Y 转 180 度完成，烘焙 .asset
时顶点原样写入（与星海那批 .asset 同口径）。

guid：`sha256("mesh:" + part.name)[:32]` 确定性生成（同一 part 名永远同一 guid）。
星海那批历史 guid 不是这个规则，但不影响——`unity_scene.py --assets` 读的是
.meta 的实际值，只要 .meta 与场景引用一致即可。

用法：
    python tools/bake_zbrd_decorations.py \
        --zbrd build/board-autumn.zbrd \
        --out G:/OSGame/.../Assets/ZEngineChessboard
"""

from __future__ import annotations

import argparse
import hashlib
import os
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, ROOT)

import restore_scene  # noqa: E402
import zboard  # noqa: E402

# 复用已有 .asset 的核心几何（跨 style-pack 不变），不重新烘焙
CORE_PARTS = {
    "core_slab", "frame_0", "frame_1", "frame_2", "frame_3",
    "anchor_seat_home", "anchor_seat_guest",
    "sky@HD", "sky@High", "sky@Mid", "sky@Low",
}


def bake(parts: list[zboard.Part], out_root: str) -> dict[str, str]:
    mesh_dir = os.path.join(out_root, "Meshes")
    os.makedirs(mesh_dir, exist_ok=True)

    guids: dict[str, str] = {}
    for part in parts:
        if part.name in CORE_PARTS:
            continue  # 复用 trunk 已有资产
        guid = hashlib.sha256(("mesh:" + part.name).encode("utf-8")).hexdigest()[:32]
        m = part.mesh
        asset_path = os.path.join(mesh_dir, part.name + ".asset")
        restore_scene.write_mesh_asset(
            asset_path, part.name,
            m.positions, m.normals, m.uvs, m.indices)
        restore_scene.write_mesh_meta(asset_path + ".meta", guid)
        guids[part.name] = guid
    return guids


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description="zbrd 装饰物 -> .asset（离线烘焙）")
    parser.add_argument("--zbrd", required=True, help="board.zbrd 路径")
    parser.add_argument("--out", required=True,
                        help="trunk Assets/ZEngineChessboard 目录")
    args = parser.parse_args(argv)

    with open(args.zbrd, "rb") as handle:
        parts = zboard.decode_zbrd(handle.read())
    guids = bake(parts, args.out)
    print("baked %d decoration parts -> %s/Meshes/" % (len(guids), args.out))
    for name, guid in guids.items():
        print("  %-30s %s" % (name, guid))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
