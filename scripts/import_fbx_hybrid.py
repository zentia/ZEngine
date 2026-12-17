#!/usr/bin/env python3
"""Unity 1:1 hybrid FBX import: Autodesk FBX SDK hierarchy + ufbx geometry.

Why hybrid (verified 2026-12-07):
  * Autodesk FBX SDK 2020.3.3 with UnityFBX.cpp normalize_scene gives the
    authoritative Transform hierarchy (49 nodes, implicit FBX root stripped,
    preserveHierarchy=0) and Mesh.bindposes.  The SDK's matrix output needed a
    transpose fix (m[c][r] instead of m[r][c]); after that
        C = W_sdk_i @ inv(W_ufbx_i) == I       (49/49 nodes)
        W_i @ bindpose_i == common G^-1        (SDK and ufbx identical)
    so both sources are in the SAME space and no coordinate remap is needed.
  * That SDK cannot read the main mesh's control points (cp=0, poly=0) nor
    the Idle clip curves (FbxAnimCurve keys=0), so geometry / skin weights /
    animation curves come from ufbx.  SDK Run curves are numerically identical
    to ufbx's (quaternion sign aside), so ufbx curves are a faithful stand-in
    for the Unity ModelImporter output.
  * Unity semantics kept: full Transform hierarchy, path-bound Legacy clip
    (animationType:1), absolute local TRS curves, hasTranslationDoF:0,
    bakeAxisConversion:0, useFileScale:1 (cm -> m, SCALE=0.01).
"""
import json
import os
import numpy as np

D = "/root/workspace/.build-deps/ZGameSmoke-project/asset/objects/character/player/components/animation/data"
SCALE = 0.01
SDK_MODEL = "/tmp/sdk_model.json"
UFBX_MODEL = "/tmp/anqila_model5.json"
ANIMS = [("/tmp/anqila_idle5.json", "AnQiLa_Idle"),
         ("/tmp/anqila_run5.json", "AnQiLa_Run")]
SKEL_FILE = "asset/objects/character/player/components/animation/data/anqila_skeleton.json"


def qnorm(q):
    q = np.asarray(q, float)
    n = np.linalg.norm(q)
    return q / n if n > 1e-9 else np.array([0., 0., 0., 1.])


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


def qmat(q):
    x, y, z, w = qnorm(q)
    return np.array([[1-2*(y*y+z*z), 2*(x*y-z*w), 2*(x*z+y*w)],
                     [2*(x*y+z*w), 1-2*(x*x+z*z), 2*(y*z-x*w)],
                     [2*(x*z-y*w), 2*(y*z+x*w), 1-2*(x*x+y*y)]])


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


def main():
    S = json.load(open(SDK_MODEL))
    U = json.load(open(UFBX_MODEL))
    skel = S["skeleton"]
    names = [s["name"] for s in skel]
    parents = [s["parent"] for s in skel]
    n = len(names)
    model_paths = paths(names, parents)

    # ---- Unity Transform hierarchy: local TRS from node_to_world ----
    W = [scaled(np.array(s["world"], float).reshape(4, 4)) for s in skel]
    L = [np.linalg.inv(W[parents[i]]) @ W[i] if parents[i] >= 0 else W[i]
         for i in range(n)]
    rest = [decompose(L[i]) for i in range(n)]

    # ---- Unity Mesh.bindposes, indexed by SDK node index ----
    bindposes = [np.eye(4) for _ in range(n)]
    for c in S["clusters"]:
        bindposes[c["bone"]] = scaled(np.array(c["bindpose"], float).reshape(4, 4))
    P = [W[i] @ bindposes[i] for i in range(n) if any(c["bone"] == i for c in S["clusters"])]
    print("bindpose check: W@bindpose variation %.3e over %d bones"
          % (max(np.linalg.norm(p - P[0]) for p in P), len(P)))

    bones_map = []
    for i in range(n):
        t, q, s = rest[i]
        bones_map.append({"index": i, "name": names[i], "parent_index": parents[i],
                          "binding_pose": {"position": xyz(t), "rotation": xyzw(q), "scale": xyz(s)},
                          "tpose_matrix": mat4x4_(bindposes[i])})
    json.dump({"bones_map": bones_map, "is_flat": True, "in_topological_order": False},
              open(os.path.join(D, "anqila_skeleton.json"), "w"), indent=2)

    # ---- ufbx cluster index -> SDK node index (by bone name) ----
    uname_to_sdk = {nm: i for i, nm in enumerate(names)}
    ci_to_sdk = []
    for c in U["clusters"]:
        nm = c.get("name") or U["skeleton"][c["bone"]]["name"]
        ci_to_sdk.append(uname_to_sdk.get(nm, -1))
    print("ufbx clusters", len(U["clusters"]), "unmapped", sum(b < 0 for b in ci_to_sdk))

    # ---- Unity Mesh: ufbx vertices / indices / boneWeights ----
    vertex_buffer = []
    for v in U["vertices"]:
        vertex_buffer.append({"px": v[0]*SCALE, "py": v[1]*SCALE, "pz": v[2]*SCALE,
                              "nx": v[3], "ny": v[4], "nz": v[5],
                              "tx": v[6], "ty": v[7], "tz": v[8],
                              "u": v[9], "v": 1.0 - v[10]})
    bind = []
    for w in U["weights"]:
        rec = {}
        for k, (ci, wt) in enumerate(w):
            rec["index%d" % k] = int(ci_to_sdk[int(ci)])
            rec["weight%d" % k] = round(float(wt), 7)
        bind.append(rec)
    mesh = {"name": "anqila", "vertex_buffer": vertex_buffer,
            "index_buffer": [int(x) for x in U["indices"]], "bind": bind,
            "bindposes": [mat4x4_(bp) for bp in bindposes]}
    json.dump(mesh, open(os.path.join(D, "anqila.mesh_bind.json"), "w"), indent=2)

    # clip channel i -> skeleton bone i (identity; EnsureTopologicalOrder remaps)
    json.dump({"convert": list(range(n)), "skeleton_file_path": SKEL_FILE},
              open(os.path.join(D, "anqila.skeleton_map.json"), "w"), indent=2)

    # ---- Unity Legacy AnimationClip: path-bound absolute local TRS curves ----
    for path, out_name in ANIMS:
        a = json.load(open(path))
        anim_paths = paths(a["nodes"], a["parents"])
        anim_path_to_idx = {p: i for i, p in enumerate(anim_paths)}
        tracks = {t["node"]: t for t in a["tracks"]}
        frames = int(a["frames"])
        channels = []
        bound = 0
        for i, nm in enumerate(names):
            # ufbx keeps the implicit FBX root as node '' -> its children's
            # paths start with '/'; SDK stripped that root (preserveHierarchy=0).
            p = "/" + model_paths[i]
            j = anim_path_to_idx.get(p)
            trj = tracks.get(j) if j is not None else None
            if j is not None:
                bound += 1
            # Unity strips the FBX axis-conversion root curve from Legacy clips;
            # keep the model's rest rotation for that Transform.
            if nm == "Bip001":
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
        clip = {"skeleton_file_path": SKEL_FILE,
                "node_map": {"convert": names},
                "clip_data": {"node_count": n, "total_frame": frames,
                              "node_channels": channels}}
        json.dump(clip, open(os.path.join(D, out_name + ".animation_clip.json"), "w"), indent=2)

        # frame0 sanity: rebuild globals from absolute local TRS curves
        G = [None] * n
        for i in range(n):
            R = np.eye(4); R[:3, :3] = qmat([channels[i]["rotation_keys"][0][k] for k in "xyzw"])
            T = np.eye(4); T[:3, 3] = [channels[i]["position_keys"][0][k] for k in "xyz"]
            SM = np.diag([*[channels[i]["scaling_keys"][0][k] for k in "xyz"], 1.0])
            G[i] = (T @ R @ SM) if parents[i] < 0 else G[parents[i]] @ (T @ R @ SM)
        diffs = [np.linalg.norm(W[i] - G[i]) for i in range(n)]
        print("wrote", out_name, "frames", frames, "channels", n,
              "path-bound", bound, "frame0 diff med %.3f max %.3f"
              % (np.median(diffs), max(diffs)))

    print("skeleton", n, "clusters", len(S["clusters"]), "verts", len(vertex_buffer))


if __name__ == "__main__":
    main()
