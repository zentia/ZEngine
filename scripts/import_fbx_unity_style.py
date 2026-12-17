#!/usr/bin/env python3
"""Unity-style FBX importer: FBX -> ZEngine character assets.

Input is the JSON produced by scripts/fbx_export.c (ufbx, 30 fps resampled like
Unity's ModelImporter with resampleCurves=1 / sampleRate=30):

  fbx_export model <char.FBX>       -> model json
  fbx_export anim  <idle.FBX>       -> anim json (absolute local TRS curves)
  fbx_export anim  <run.FBX>        -> anim json

Unity semantics copied here:
  * Mesh.bindposes[i] = skin cluster's geometry_to_bone (mesh local -> bone local)
  * skeleton = Transform hierarchy reconstructed from bindposes:
      B_i = inverse(bindpose_i); L_i = inverse(B_parent) * B_i
  * AnimationClip curves are absolute local TRS of each bone's Transform;
    ZEngine's ComposeDelta expects delta = L_rot * inverse(bind_rot),
    delta_pos = L_pos - bind_pos, delta_scale = L_scale / bind_scale.
  * SkinnedMeshRenderer: outPose[i] = pose[skeletonIndices[i]] * bindposes[i]
    (already implemented engine-side).
"""
import json
import os
import sys
import numpy as np

DATA = "/root/workspace/.build-deps/ZGameSmoke-project/asset/objects/character/player/components/animation/data"
# FBX (3ds Max / Unity) exports in centimeters; ZEngine works in meters.
# Unity's ModelImporter applies an equivalent globalScale / unit conversion.
SCALE = 0.01


def qmul(a, b):
    x1, y1, z1, w1 = a
    x2, y2, z2, w2 = b
    return np.array([
        w1*x2 + x1*w2 + y1*z2 - z1*y2,
        w1*y2 - x1*z2 + y1*w2 + z1*x2,
        w1*z2 + x1*y2 - y1*x2 + z1*w2,
        w1*w2 - x1*x2 - y1*y2 - z1*z2,
    ], dtype=float)


def qinv(q):
    return np.r_[-q[:3], q[3]]


def qnorm(q):
    q = np.asarray(q, dtype=float)
    n = np.linalg.norm(q)
    return q / n if n > 1e-9 else np.array([0., 0., 0., 1.])


def qmat(q):
    x, y, z, w = qnorm(q)
    return np.array([
        [1-2*(y*y+z*z), 2*(x*y-z*w), 2*(x*z+y*w)],
        [2*(x*y+z*w), 1-2*(x*x+z*z), 2*(y*z-x*w)],
        [2*(x*z-y*w), 2*(y*z+x*w), 1-2*(x*x+y*y)],
    ])


def qfrommat(R):
    """Quaternion (xyzw) from a rotation matrix, row-major / column-vector."""
    tr = np.trace(R)
    if tr > 0:
        s = (tr + 1.0) ** 0.5 * 2
        w = 0.25 * s
        x = (R[2, 1] - R[1, 2]) / s
        y = (R[0, 2] - R[2, 0]) / s
        z = (R[1, 0] - R[0, 1]) / s
    else:
        i = int(np.argmax(np.diag(R)))
        if i == 0:
            s = (1 + R[0, 0] - R[1, 1] - R[2, 2]) ** 0.5 * 2
            x, y, z, w = 0.25*s, (R[0,1]+R[1,0])/s, (R[0,2]+R[2,0])/s, (R[2,1]-R[1,2])/s
        elif i == 1:
            s = (1 + R[1, 1] - R[0, 0] - R[2, 2]) ** 0.5 * 2
            x, y, z, w = (R[0,1]+R[1,0])/s, 0.25*s, (R[1,2]+R[2,1])/s, (R[0,2]-R[2,0])/s
        else:
            s = (1 + R[2, 2] - R[0, 0] - R[1, 1]) ** 0.5 * 2
            x, y, z, w = (R[0,2]+R[2,0])/s, (R[1,2]+R[2,1])/s, 0.25*s, (R[1,0]-R[0,1])/s
    return qnorm([x, y, z, w])


def decompose(M):
    t = M[:3, 3].copy()
    A = M[:3, :3]
    s = np.linalg.norm(A, axis=0)
    s[s < 1e-9] = 1.0
    R = A / s
    # remove shear (should not exist for FBX bind poses)
    U, _, Vt = np.linalg.svd(R)
    R = U @ Vt
    return t, qfrommat(R), s


def mat4x4_(M):
    return {"v%d" % (r*4+c): round(float(M[r, c]), 7) for r in range(4) for c in range(4)}


def mat4x4_scaled(M):
    Ms = np.array(M, dtype=float).copy()
    Ms[:3, 3] *= SCALE
    return mat4x4_(Ms)


def xyz(v):
    return {"x": round(float(v[0]), 7), "y": round(float(v[1]), 7), "z": round(float(v[2]), 7)}


def xyzw(q):
    return {"x": round(float(q[0]), 7), "y": round(float(q[1]), 7),
            "z": round(float(q[2]), 7), "w": round(float(q[3]), 7)}


def main(model_path, anims):
    model = json.load(open(model_path))
    skel = model["skeleton"]
    clusters = model["clusters"]
    names = [c["name"] for c in clusters]
    n = len(names)
    idx_of_node = {}
    for i, c in enumerate(clusters):
        idx_of_node[c["bone"]] = i
    # parent within the bone set: walk the FBX node parent chain
    parents = []
    for c in clusters:
        p = skel[c["bone"]]["parent"]
        while p >= 0 and p not in idx_of_node:
            p = skel[p]["parent"]
        parents.append(idx_of_node.get(p, -1) if p >= 0 else -1)

    B = [np.linalg.inv(np.array(c["bindpose"], dtype=float).reshape(4, 4)) for c in clusters]
    bind_local = []
    for i in range(n):
        p = parents[i]
        L = np.linalg.inv(B[p]) @ B[i] if p >= 0 else B[i]
        bind_local.append(decompose(L))
    bind_t = [x[0] for x in bind_local]
    bind_r = [x[1] for x in bind_local]
    bind_s = [x[2] for x in bind_local]

    # ---- skeleton_data_root.skeleton.json (Unity avatar/skeleton) ----
    bones_map = []
    for i, c in enumerate(clusters):
        bones_map.append({
            "index": i,
            "name": names[i],
            "parent_index": parents[i],
            "binding_pose": {"position": xyz(bind_t[i] * SCALE), "rotation": xyzw(bind_r[i]),
                             "scale": xyz(bind_s[i])},
            "tpose_matrix": mat4x4_scaled(np.array(c["bindpose"], dtype=float).reshape(4, 4)),
        })
    # FBX deformer cluster order is not topological; ZEngine's
    # EnsureTopologicalOrder renumbers it and exposes skeletonIndices.
    skeleton = {"bones_map": bones_map, "is_flat": True, "in_topological_order": False}
    json.dump(skeleton, open(os.path.join(DATA, "anqila_skeleton.json"), "w"), indent=2)

    # ---- mesh_bind.json (Unity Mesh: vertices, indices, bone weights, bindposes) ----
    vertex_buffer = []
    for v in model["vertices"]:
        vertex_buffer.append({"px": v[0]*SCALE, "py": v[1]*SCALE, "pz": v[2]*SCALE,
                              "nx": v[3], "ny": v[4], "nz": v[5],
                              "tx": v[6], "ty": v[7], "tz": v[8],
                              "u": v[9], "v": 1.0 - v[10]})
    bind = []
    for w in model["weights"]:
        rec = {}
        for k, (ci, wt) in enumerate(w):
            rec["index%d" % k] = int(ci)
            rec["weight%d" % k] = round(float(wt), 7)
        bind.append(rec)
    mesh = {"name": "anqila", "vertex_buffer": vertex_buffer,
            "index_buffer": [int(x) for x in model["indices"]],
            "bind": bind,
            "bindposes": [mat4x4_scaled(np.array(c["bindpose"], dtype=float).reshape(4, 4)) for c in clusters]}
    json.dump(mesh, open(os.path.join(DATA, "anqila.mesh_bind.json"), "w"), indent=2)

    # ---- anim.skeleton_map.json: clip channel order == bone order (Unity
    #      SkinnedMeshRenderer skeletonIndices is identity here) ----
    json.dump({"convert": list(range(n)),
               "skeleton_file_path": "asset/objects/character/player/components/animation/data/anqila_skeleton.json"},
              open(os.path.join(DATA, "anqila.skeleton_map.json"), "w"), indent=2)

    # ---- animation clips: FBX local TRS -> ZEngine delta channels ----
    for path, out_name in anims:
        a = json.load(open(path))
        node_names = a["nodes"]
        tracks = {node_names[t["node"]]: t for t in a["tracks"]}
        # Unity AnimationClip curves are relative to the clip's own rest pose.
        # The animation FBX (LOD1 skeleton) and the model FBX (LOD3 skeleton)
        # have different rest rotations (up to 170 degrees), so deltas must be
        # measured against the animation rest, not the model bind pose;
        # ComposeDelta then applies them on top of the model's bind pose.
        rests = {}
        for i, nm in enumerate(node_names):
            r = a["rests"][i]
            rests[nm] = (np.array(r["t"], float), qnorm(r["r"]), np.array(r["s"], float))
        frames = int(a["frames"])
        channels = []
        for i, name in enumerate(names):
            tr = tracks.get(name)
            rest_t, rest_r, rest_s = rests.get(name, (np.zeros(3), np.array([0., 0., 0., 1.]), np.ones(3)))
            rk, pk, sk = [], [], []
            for f in range(frames):
                if tr is None:
                    r, p, s = np.array([0., 0., 0., 1.]), np.zeros(3), np.ones(3)
                else:
                    r = qnorm(tr["r"][f]); p = np.array(tr["t"][f], float); s = np.array(tr["s"][f], float)
                d = qmul(r, qinv(rest_r))
                # hemisphere continuity for SampleChannel's NLerp
                if rk and float(np.dot(d, np.array([rk[-1][k] for k in "xyzw"]))) < 0:
                    d = -d
                rk.append(xyzw(d)); pk.append(xyz((p - rest_t) * SCALE))
                sk.append(xyz(s / rest_s))
            channels.append({"name": name, "rotation_keys": rk,
                             "position_keys": pk, "scaling_keys": sk})
        clip = {"skeleton_file_path": "asset/objects/character/player/components/animation/data/anqila_skeleton.json",
                "node_map": {"convert": names},
                "clip_data": {"node_count": n, "total_frame": frames,
                              "node_channels": channels}}
        json.dump(clip, open(os.path.join(DATA, out_name + ".animation_clip.json"), "w"), indent=2)
        print("%s: bones %d frames %d duration %.3f" % (out_name, n, frames, a["duration"]))

    print("skeleton bones", n, "verts", len(vertex_buffer), "indices", len(model["indices"]))


if __name__ == "__main__":
    # args: model.json idle.json run.json
    if len(sys.argv) < 4:
        print("usage: import_fbx_unity_style.py <model.json> <clip.json:name> ...")
        sys.exit(2)
    anims = []
    for arg in sys.argv[2:]:
        p, _, name = arg.partition(":")
        anims.append((p, name or os.path.basename(p).replace(".json", "")))
    main(sys.argv[1], anims)
