#!/usr/bin/env python3
"""Unity 1:1 FBX import: full Transform hierarchy, path-bound Legacy clip.

Unity equivalence (verified against osg-game/unity-engine-source):
  * Transform hierarchy: model FBX has 50 nodes; the root Bip001 carries the
    137-degree axis-conversion rotation. Unity keeps the FULL hierarchy, even
    nodes that are not skin bones. ZEngine must do the same.
  * Mesh.bindposes = bone.worldToLocalMatrix * mesh.localToWorldMatrix at bind
    pose (ufbx geometry_to_bone). We verified W_i @ bindpose_i is one common
    matrix for all 43 skin clusters -- that IS mesh.localToWorld.
  * AnimationClip (Legacy, animationType:1): absolute localRotation curves,
    bound by Transform path, NO translation DoF (hasTranslationDoF:0),
    bakeAxisConversion:0, useFileScale:1 (cm -> m via ufbx unit_meters=0.01).

Everything stays in the FBX's original frame; the only conversion is the
uniform 0.01 unit scale, matching Unity's useFileScale.
"""
import json
import os
import numpy as np

D = "/root/workspace/.build-deps/ZGameSmoke-project/asset/objects/character/player/components/animation/data"
SCALE = 0.01


def qa(q):
    return np.array(q if not isinstance(q, dict) else [q[k] for k in "xyzw"], float)


def qnorm(q):
    q = np.asarray(q, float)
    n = np.linalg.norm(q)
    return q / n if n > 1e-9 else np.array([0., 0., 0., 1.])


def qm(q):
    x, y, z, w = q
    return np.array([[1-2*(y*y+z*z), 2*(x*y-z*w), 2*(x*z+y*w)],
                     [2*(x*y+z*w), 1-2*(x*x+z*z), 2*(y*z-x*w)],
                     [2*(x*z-y*w), 2*(y*z+x*w), 1-2*(x*x+y*y)]])


def qfrommat(R):
    tr = np.trace(R)
    if tr > 0:
        s = (tr + 1.0) ** 0.5 * 2
        w, x, y, z = 0.25*s, (R[2,1]-R[1,2])/s, (R[0,2]-R[2,0])/s, (R[1,0]-R[0,1])/s
    else:
        i = int(np.argmax(np.diag(R)))
        if i == 0:
            s = (1+R[0,0]-R[1,1]-R[2,2])**0.5*2
            x, y, z, w = 0.25*s, (R[0,1]+R[1,0])/s, (R[0,2]+R[2,0])/s, (R[2,1]-R[1,2])/s
        elif i == 1:
            s = (1+R[1,1]-R[0,0]-R[2,2])**0.5*2
            x, y, z, w = (R[0,1]+R[1,0])/s, 0.25*s, (R[1,2]+R[2,1])/s, (R[0,2]-R[2,0])/s
        else:
            s = (1+R[2,2]-R[0,0]-R[1,1])**0.5*2
            x, y, z, w = (R[0,2]+R[2,0])/s, (R[1,2]+R[2,1])/s, 0.25*s, (R[1,0]-R[0,1])/s
    return qnorm([x, y, z, w])


def decompose(M):
    t = M[:3, 3].copy()
    A = M[:3, :3]
    s = np.linalg.norm(A, axis=0)
    s[s < 1e-9] = 1.0
    U, _, Vt = np.linalg.svd(A / s)
    return t, qfrommat(U @ Vt), s


def mat4x4_(M):
    return {"v%d" % (r * 4 + c): round(float(M[r, c]), 7) for r in range(4) for c in range(4)}


def xyz(v):
    return {"x": round(float(v[0]), 7), "y": round(float(v[1]), 7), "z": round(float(v[2]), 7)}


def xyzw(q):
    return {"x": round(float(q[0]), 7), "y": round(float(q[1]), 7),
            "z": round(float(q[2]), 7), "w": round(float(q[3]), 7)}


def scaled(M):
    X = np.array(M, float).copy()
    X[:3, 3] *= SCALE
    return X


def paths(names, parents):
    out = []
    for i in range(len(names)):
        parts = []
        j = i
        while j >= 0:
            parts.append(names[j])
            j = parents[j]
        out.append("/".join(reversed(parts)))
    return out


def main(model_path, anims):
    m = json.load(open(model_path))
    skel = m["skeleton"]
    clusters = m["clusters"]
    names = [s["name"] for s in skel]
    parents = [s["parent"] for s in skel]
    n = len(names)
    model_paths = paths(names, parents)

    # ---- Unity Transform hierarchy: local TRS derived from node_to_world ----
    W = [scaled(np.array(s["world"], float).reshape(4, 4)) for s in skel]
    L = [None] * n
    for i in range(n):
        p = parents[i]
        L[i] = np.linalg.inv(W[p]) @ W[i] if p >= 0 else W[i]
    rest = [decompose(L[i]) for i in range(n)]

    # ---- Unity Mesh.bindposes, indexed by node (50 entries) ----
    bindposes = [np.eye(4) for _ in range(n)]
    for c in clusters:
        bindposes[c["bone"]] = scaled(np.array(c["bindpose"], float).reshape(4, 4))

    bones_map = []
    for i in range(n):
        t, q, s = rest[i]
        bones_map.append({"index": i, "name": names[i], "parent_index": parents[i],
                          "binding_pose": {"position": xyz(t), "rotation": xyzw(q), "scale": xyz(s)},
                          "tpose_matrix": mat4x4_(bindposes[i])})
    json.dump({"bones_map": bones_map, "is_flat": True, "in_topological_order": False},
              open(os.path.join(D, "anqila_skeleton.json"), "w"), indent=2)

    # ---- Unity Mesh: vertices / indices / boneWeights (boneIndex = node index) ----
    vertex_buffer = []
    for v in m["vertices"]:
        vertex_buffer.append({"px": v[0]*SCALE, "py": v[1]*SCALE, "pz": v[2]*SCALE,
                              "nx": v[3], "ny": v[4], "nz": v[5],
                              "tx": v[6], "ty": v[7], "tz": v[8],
                              "u": v[9], "v": 1.0 - v[10]})
    bind = []
    for w in m["weights"]:
        rec = {}
        for k, (ci, wt) in enumerate(w):
            rec["index%d" % k] = int(clusters[int(ci)]["bone"])
            rec["weight%d" % k] = round(float(wt), 7)
        bind.append(rec)
    mesh = {"name": "anqila", "vertex_buffer": vertex_buffer,
            "index_buffer": [int(x) for x in m["indices"]], "bind": bind,
            "bindposes": [mat4x4_(bp) for bp in bindposes]}
    json.dump(mesh, open(os.path.join(D, "anqila.mesh_bind.json"), "w"), indent=2)

    # clip channel i -> skeleton bone i (identity; EnsureTopologicalOrder remaps)
    json.dump({"convert": list(range(n)),
               "skeleton_file_path": "asset/objects/character/player/components/animation/data/anqila_skeleton.json"},
              open(os.path.join(D, "anqila.skeleton_map.json"), "w"), indent=2)

    # ---- Unity Legacy AnimationClip: path-bound absolute local TRS curves ----
    for path, out_name in anims:
        a = json.load(open(path))
        anim_names = a["nodes"]
        anim_paths = paths(anim_names, a["parents"])
        anim_path_to_idx = {p: i for i, p in enumerate(anim_paths)}
        tracks = {t["node"]: t for t in a["tracks"]}
        frames = int(a["frames"])
        channels = []
        for i, nm in enumerate(names):
            j = anim_path_to_idx.get(model_paths[i])
            trj = tracks.get(j) if j is not None else None
            # Unity ModelImporter preserveHierarchy:0 strips the FBX axis
            # conversion root (Bip001, 120/137 degrees) from the imported
            # hierarchy; the Legacy clip has no curve for that Transform.
            # Keep it at the model's rest rotation instead of applying the
            # animation FBX's axis-conversion root curve.
            if model_paths[i] == "/Bip001":
                trj = None
            rk, pk, sk = [], [], []
            prev = None
            t0, q0, s0 = rest[i]
            for f in range(frames):
                if trj is None:
                    r, s = q0, s0
                else:
                    r = qnorm(trj["r"][f % len(trj["r"])])
                    s = np.array(trj["s"][f % len(trj["s"])], float)
                if prev is not None and float(np.dot(r, prev)) < 0:
                    r = -r
                prev = r
                rk.append(xyzw(r))
                pk.append(xyz(t0))   # hasTranslationDoF: 0
                sk.append(xyz(s))
            channels.append({"name": nm, "rotation_keys": rk,
                             "position_keys": pk, "scaling_keys": sk})
        clip = {"skeleton_file_path": "asset/objects/character/player/components/animation/data/anqila_skeleton.json",
                "node_map": {"convert": names},
                "clip_data": {"node_count": n, "total_frame": frames,
                              "node_channels": channels}}
        json.dump(clip, open(os.path.join(D, out_name + ".animation_clip.json"), "w"), indent=2)
        bound = sum(1 for p in model_paths if p in anim_path_to_idx)
        print("wrote", out_name, "frames", frames, "channels", n, "path-bound", bound)

    print("skeleton", n, "clusters", len(clusters), "verts", len(vertex_buffer))


if __name__ == "__main__":
    import sys
    if len(sys.argv) < 3:
        print("usage: import_unity_fbx.py <model.json> <clip.json:name> ...")
        sys.exit(2)
    pairs = []
    for arg in sys.argv[2:]:
        p, _, name = arg.partition(":")
        pairs.append((p, name or os.path.basename(p).replace(".json", "")))
    main(sys.argv[1], pairs)
