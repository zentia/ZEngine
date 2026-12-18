#!/usr/bin/env python3
"""Generate the 3D level for Wandering Blade and sync it to the runtime asset root.

The ZEngine player resolves content URLs against the executable's root folder
(<repo>/bin/Debug), not against the .zproject directory. The authored level
therefore lives in engine/asset/level and is mirrored into bin/Debug/asset/level
by this script (setup.bat calls it). Prefabs/meshes are the engine's own tree.

Run: python tools/build_scene.py
"""
from __future__ import annotations

import pathlib

REPO = pathlib.Path(__file__).resolve().parents[3]
LEVEL = "wandering_blade.scene"
GUID = "e293ddedcbc55575afe9aecd08192e44"  # DeterministicGuidFromPath("scripts/bladedirector.ts")

PREFAB = {
    "floor": "asset/objects/environment/floor/floor.prefab",
    "wall": "asset/objects/environment/wall/wall.prefab",
    "door": "asset/objects/environment/wall/wall_with_door.prefab",
    "window": "asset/objects/environment/wall/wall_with_window.prefab",
    "block": "asset/objects/environment/wall/wall_block.prefab",
    "fence": "asset/objects/environment/fence/fence.prefab",
    "stairs": "asset/objects/environment/stairs/stairs.prefab",
    "particle": "asset/objects/environment/particle/particle.prefab",
    "nav": "asset/objects/environment/navvolume/nav_volume.prefab",
    "player": "asset/objects/character/player/player.prefab",
}

# (name, prefab key, x, y, z, rotation about Z in degrees)
LAYOUT: list[tuple[str, str, float, float, float, float]] = []


def add(name: str, kind: str, x: float, y: float, z: float = 0.0, rz: float = 0.0) -> None:
    LAYOUT.append((name, kind, x, y, z, rz))


# Courtyard - a 4x4 stone floor, 8 units apart.
for ix, x in enumerate((-12.0, -4.0, 4.0, 12.0)):
    for iy, y in enumerate((-12.0, -4.0, 4.0, 12.0)):
        add(f"Courtyard_Floor_{ix + 1}_{iy + 1}", "floor", x, y)

# Outer walls, with gates on the south and north faces.
for i, x in enumerate((-16.0, -8.0, 0.0, 8.0, 16.0)):
    add(f"South_Wall_{i + 1}", "door" if x == 0.0 else "wall", x, -18.0, 0.0, 0.0)
    add(f"North_Wall_{i + 1}", "wall", x, 18.0, 0.0, 0.0)
for i, y in enumerate((-12.0, -4.0, 4.0, 12.0)):
    add(f"West_Wall_{i + 1}", "window" if i == 2 else "wall", -18.0, y, 0.0, 90.0)
    add(f"East_Wall_{i + 1}", "wall", 18.0, y, 0.0, 90.0)

# Bamboo fence formation and the stone stair to the inner terrace.
for i, (x, y) in enumerate((( -8.0, 8.0), (0.0, 8.0), (8.0, 8.0))):
    add(f"Bamboo_Fence_{i + 1}", "fence", x, y)
add("Stone_Stairs", "stairs", 0.0, 12.0)

# Six stone wardens: the duel targets driven by BladeDirector.
WARDENS = (( -8.0, -4.0), (8.0, -4.0), (-8.0, 4.0), (8.0, 4.0), (0.0, -10.0), (0.0, 10.0))
for i, (x, y) in enumerate(WARDENS):
    add(f"Blade_Dummy_{i + 1}", "block", x, y, 0.6)

add("Torch_Embers", "particle", 32.0, 11.0, 3.0)
add("Nav_Volume", "nav", 0.0, 0.0)
add("Player", "player", 3.0, 3.0, 0.0, 90.0)


def quat_z(deg: float) -> tuple[str, str]:
    import math
    r = math.radians(deg) / 2.0
    return f"{math.cos(r):.17f}", f"{math.sin(r):.17f}"


def transform_block(fid: int, x: float, y: float, z: float, rz: float) -> str:
    w, qz = quat_z(rz)
    return f"""  - fileID: {fid}
    type: Transform
    data:
      Transform:
        enabled: true
        m_LocalRotation:
          w: {w}
          x: 0
          y: 0
          z: {qz}
        m_LocalPositionD:
          x: {x}
          y: {y}
          z: {z}
        m_LocalPosition:
          x: {x}
          y: {y}
          z: {z}
        m_LocalScale:
          x: 1
          y: 1
          z: 1
        m_Father:
          m_FileID: 0
          m_PathID: 0
        m_Children: []
"""


def build() -> str:
    out = ["externals: []\n", "objects:\n", """  - fileID: 1
    type: LevelRes
    data:
      LevelRes:
        gravity:
          x: 0
          y: 0
          z: -9.8000001907348633
        character_name: Player
"""]
    fid = 2
    for name, kind, x, y, z, rz in LAYOUT:
        out.append(f"""  - fileID: {fid}
    type: GameObject
    data:
      GameObject:
        m_Name: {name}
        m_DefinitionUrl: {PREFAB[kind]}
        m_Component:
          - component:
              m_FileID: 0
              m_PathID: {fid + 1}
""")
        out.append(transform_block(fid + 1, x, y, z, rz))
        fid += 2

    # Empty host for the game rules component.
    out.append(f"""  - fileID: {fid}
    type: GameObject
    data:
      GameObject:
        m_Name: GameDirector
        m_DefinitionUrl: ""
        m_Component:
          - component:
              m_FileID: 0
              m_PathID: {fid + 1}
          - component:
              m_FileID: 0
              m_PathID: {fid + 2}
""")
    out.append(transform_block(fid + 1, 0.0, 0.0, 0.0, 0.0))
    out.append(f"""  - fileID: {fid + 2}
    type: TypeScriptComponent
    data:
      TypeScriptComponent:
        enabled: true
        m_script_guid: {GUID}
        m_class_name: BladeDirector
        m_serialized_fields: []
""")
    return "".join(out)


def main() -> int:
    text = build()
    targets = [
        REPO / "engine/asset/level" / LEVEL,                 # authored source (tracked)
        REPO / "bin/Debug/asset/level" / LEVEL,             # runtime root used by ZGame
        REPO / "projects/WanderingBlade/asset/level" / LEVEL,  # project copy for packaging
    ]
    for p in targets:
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_bytes(text.encode("utf-8"))
        print(f"wrote {p}")

    # The global camera pose decides what the player can see: the original
    # (-5,0,3)->(-4,0,3) looks along a horizontal corridor at z=3 and culls the
    # whole Z-up courtyard. The game config looks down over the court instead.
    # ZEditor.ini points GlobalRenderingRes at asset/global/rendering.global.json,
    # resolved against bin/Debug, so both the authored and runtime trees need it.
    config_src = REPO / "projects/WanderingBlade/Config/rendering.global.json"
    if config_src.is_file():
        for p in (REPO / "engine/asset/global/rendering.global.json",
                  REPO / "bin/Debug/asset/global/rendering.global.json"):
            p.write_bytes(config_src.read_bytes())
            print(f"wrote {p} (camera config)")
    print(f"objects={len(LAYOUT) + 1} (with director), fileIDs={len(LAYOUT) * 2 + 4}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
