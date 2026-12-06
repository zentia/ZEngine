#!/usr/bin/env python3
"""Import a COMPLETE glTF character pack into ZEngine's asset formats.

One glTF/GLB supplies the mesh, its skin/skeleton and its animations, so the
rig and the clips are guaranteed to match. Emits:
  * <out>/mesh_bind.json          -- vertices, indices, per-vertex bone bind
  * <out>/skeleton.json           -- bones_map (binding_pose + tpose_matrix)
  * <out>/skeleton_map.json       -- channel index -> bone index
  * <out>/<Anim>.animation_clip.json -- ZEngine delta clips
  * <out>/diffuse.jpg             -- embedded base-colour texture

ZEngine clip convention:
  local_rotation(t) = delta(t) * bind_rotation      (delta is a left multiply)
  position is additive, scale multiplicative.
"""
import json, math, os, struct, sys
import numpy as np

def qnorm(q):
    q=np.array(q,dtype=float); n=np.linalg.norm(q)
    return q/n if n>1e-9 else np.array([0,0,0,1.0])
def qmul(a,b):
    x1,y1,z1,w1=a; x2,y2,z2,w2=b
    return np.array([w1*x2+x1*w2+y1*z2-z1*y2, w1*y2-x1*z2+y1*w2+z1*x2,
                     w1*z2+x1*y2-y1*x2+z1*w2, w1*w2-x1*x2-y1*y2-z1*z2])
def qinv(q): return np.array([-q[0],-q[1],-q[2],q[3]])
def q2m(q):
    x,y,z,w=qnorm(q)
    return np.array([[1-2*(y*y+z*z),2*(x*y-z*w),2*(x*z+y*w),0],
                     [2*(x*y+z*w),1-2*(x*x+z*z),2*(y*z-x*w),0],
                     [2*(x*z-y*w),2*(y*z+x*w),1-2*(x*x+y*y),0],[0,0,0,1]])
def trs(rot,trans,scale):
    m=q2m(rot); m[:3,3]=trans
    for i in range(3): m[:3,i]*=scale[i]
    return m

def load_glb(path):
    b=open(path,"rb").read(); ln=struct.unpack_from("<I",b,8)[0]
    off=12; g=None; bins=None
    while off<ln:
        cl,ct=struct.unpack_from("<II",b,off); off+=8
        if ct==0x4E4F534A: g=json.loads(b[off:off+cl])
        elif ct==0x004E4942: bins=b[off:off+cl]
        off+=cl
    return g,bins

def acc(g,bins,idx):
    a=g["accessors"][idx]; bv=g["bufferViews"][a["bufferView"]]
    n={"SCALAR":1,"VEC2":2,"VEC3":3,"VEC4":4,"MAT4":16}[a["type"]]
    fmt={5126:"f",5123:"H",5125:"I",5121:"B",5122:"h"}[a["componentType"]]
    sz=struct.calcsize(fmt)*n; stride=bv.get("byteStride",sz)
    base=bv.get("byteOffset",0)+a.get("byteOffset",0)
    return [struct.unpack_from("<"+fmt*n,bins,base+i*stride) for i in range(a["count"])]

def sample(vals,times,t):
    if t<=times[0]: return vals[0]
    if t>=times[-1]: return vals[-1]
    lo,hi=0,len(times)-1
    while hi-lo>1:
        m=(lo+hi)//2
        if times[m]<=t: lo=m
        else: hi=m
    f=(t-times[lo])/(times[hi]-times[lo])
    return tuple(a+(b-a)*f for a,b in zip(vals[lo],vals[hi]))

def mat_to_v(m):
    r=m[:3,:3]; t=m[:3,3]
    d={"v0":r[0,0],"v1":r[0,1],"v2":r[0,2],"v3":t[0],
       "v4":r[1,0],"v5":r[1,1],"v6":r[1,2],"v7":t[1],
       "v8":r[2,0],"v9":r[2,1],"v10":r[2,2],"v11":t[2],"v12":0.0,"v13":0.0,"v14":0.0,"v15":1.0}
    return {k:round(float(v),6) for k,v in d.items()}


def main():
    glb=sys.argv[1] if len(sys.argv)>1 else "Soldier.glb"
    out=sys.argv[2] if len(sys.argv)>2 else "/tmp/zchar"
    frames=int(sys.argv[3]) if len(sys.argv)>3 else 24
    SCALE=float(sys.argv[4]) if len(sys.argv)>4 else 0.01
    os.makedirs(out,exist_ok=True)
    g,bins=load_glb(glb); nodes=g["nodes"]
    # use the skin with the most joints and its matching primitive
    skin=max(g["skins"],key=lambda s:len(s["joints"]))
    joints=skin["joints"]
    jidx={j:i for i,j in enumerate(joints)}
    prim=max((p for m in g["meshes"] for p in m["primitives"]),key=lambda p:g["accessors"][p["attributes"]["POSITION"]]["count"])
    # ---- hierarchy ----
    parent={}
    for i,n in enumerate(nodes):
        for c in n.get("children",[]): parent[c]=i
    def gb(i):
        n=nodes[i]; m=trs(n.get("rotation",[0,0,0,1]),n.get("translation",[0,0,0]),n.get("scale",[1,1,1]))
        return gb(parent[i])@m if i in parent else m
    G0={i:gb(i) for i in range(len(nodes))}
    # ZEngine's EnsureTopologicalOrder() Kahn-reorders and renumbers bones.
    # Reproduce that exact order so every emitted index matches runtime slots.
    pslot=[jidx.get(parent.get(j,-1),-1) for j in joints]
    order=[s for s in range(len(joints)) if pslot[s]<0]
    cur=0
    while cur<len(order):
        p=order[cur]
        order.extend(s for s in range(len(joints)) if pslot[s]==p)
        cur+=1
    old_joints=list(joints)
    remap={old:new for new,old in enumerate([old_joints[s] for s in order])}
    joints[:]=[old_joints[s] for s in order]
    jidx={j:i for i,j in enumerate(joints)}
    pslot=[jidx.get(parent.get(j,-1),-1) for j in joints]
    # glTF JOINTS_0 values index old_joints; map them to the new bone slots.
    slot_remap={s:new for new,s in enumerate(order)}
    # ---- skeleton ----
    # glTF's skin inverseBindMatrices are expressed relative to the skin's
    # skeleton root, which can differ from the node hierarchy by a constant
    # transform. ZEngine recomputes inverse-bind from binding_pose, so derive
    # binding_pose from IBM itself; otherwise skinning matrices disagree and
    # the mesh explodes.
    ibm=[np.array(v).reshape(4,4).T for v in acc(g,bins,skin["inverseBindMatrices"])] if skin.get("inverseBindMatrices") is not None else None
    # Work in a uniformly scaled (metre) skin space: scale the translation of
    # both the bind matrices and the animation global matrices. The skin-root
    # constant C maps node-hierarchy space to skin space, so it must be applied
    # BEFORE scaling.
    ibm0=[np.array(v).reshape(4,4).T for v in acc(g,bins,skin["inverseBindMatrices"])] if skin.get("inverseBindMatrices") is not None else None
    C=np.linalg.inv(ibm0[0])@np.linalg.inv(G0[old_joints[0]]) if ibm0 is not None else np.eye(4)
    def st(m):
        m=m.copy(); m[:3,3]*=SCALE; return m
    Z={j:st(C@G0[j]) for j in joints}
    def m2q(m):
        r=m[:3,:3]
        t=r[0,0]+r[1,1]+r[2,2]
        if t>0:
            s=math.sqrt(t+1)*2; w=.25*s; x=(r[2,1]-r[1,2])/s; y=(r[0,2]-r[2,0])/s; z=(r[1,0]-r[0,1])/s
        elif r[0,0]>r[1,1] and r[0,0]>r[2,2]:
            s=math.sqrt(1+r[0,0]-r[1,1]-r[2,2])*2; w=(r[2,1]-r[1,2])/s; x=.25*s; y=(r[0,1]+r[1,0])/s; z=(r[0,2]+r[2,0])/s
        elif r[1,1]>r[2,2]:
            s=math.sqrt(1+r[1,1]-r[0,0]-r[2,2])*2; w=(r[0,2]-r[2,0])/s; x=(r[0,1]+r[1,0])/s; y=.25*s; z=(r[1,2]+r[2,1])/s
        else:
            s=math.sqrt(1+r[2,2]-r[0,0]-r[1,1])*2; w=(r[1,0]-r[0,1])/s; x=(r[0,2]+r[2,0])/s; y=(r[1,2]+r[2,1])/s; z=.25*s
        return qnorm([x,y,z,w])
    bones=[]
    for i,j in enumerate(joints):
        n=nodes[j]; pi=jidx.get(parent.get(j,-1),-1)
        L=np.linalg.inv(Z[joints[pi]])@Z[j] if pi>=0 else Z[j]
        sc=[float(np.linalg.norm(L[:3,k])) for k in range(3)]
        R=np.array(L[:3,:3]);
        for k in range(3):
            if sc[k]>1e-9: R[:,k]/=sc[k]
        bp=m2q(R); ps=L[:3,3]
        b={"name":n.get("name",f"bone_{i}"),"index":i,
           "binding_pose":{"scale":{"x":sc[0],"y":sc[1],"z":sc[2]},
                           "rotation":{"x":float(bp[0]),"y":float(bp[1]),"z":float(bp[2]),"w":float(bp[3])},
                           "position":{"x":float(ps[0]),"y":float(ps[1]),"z":float(ps[2])}},
           "tpose_matrix":mat_to_v(Z[j])}
        if pi>=0: b["parent_index"]=pi
        bones.append(b)
    json.dump({"bones_map":bones,"is_flat":True,"in_topological_order":True},
              open(os.path.join(out,"skeleton.json"),"w"),ensure_ascii=False,indent=2)
    json.dump({"convert":list(range(len(joints)))},open(os.path.join(out,"skeleton_map.json"),"w"))
    names=[b["name"] for b in bones]
    # ---- mesh ----
    P=acc(g,bins,prim["attributes"]["POSITION"]); N=acc(g,bins,prim["attributes"]["NORMAL"])
    UV=acc(g,bins,prim["attributes"]["TEXCOORD_0"])
    J=acc(g,bins,prim["attributes"]["JOINTS_0"]); W=acc(g,bins,prim["attributes"]["WEIGHTS_0"])
    IDX=[v[0] for v in acc(g,bins,prim["indices"])]
    vb=[]; bind=[]
    for i in range(len(P)):
        vb.append({"px":round(P[i][0]*SCALE,6),"py":round(P[i][1]*SCALE,6),"pz":round(P[i][2]*SCALE,6),
                   "nx":round(N[i][0],6),"ny":round(N[i][1],6),"nz":round(N[i][2],6),
                   "tx":0.0,"ty":0.0,"tz":0.0,
                   "u":round(UV[i][0],6),"v":round(UV[i][1],6)})
        # SkeletonBinding has no default member initialisers; every slot must
        # be present or the loader copies uninitialised garbage into the GPU
        # buffer and the mesh explodes.
        b={}
        for k in range(4):
            # m_Transforms[0] is a leading identity, so joint j's matrix is
            # at index j+1 (the original asset's bind indices run 3..58 for
            # bones 0..57).
            b[f"index{k}"]=slot_remap[int(J[i][k])] if W[i][k]>0 else 0
            b[f"weight{k}"]=round(W[i][k],6) if W[i][k]>0 else 0.0
        bind.append(b)
    # Unity-style: bindposes[i] is bone i's worldToLocalMatrix at bind time;
    # BoneWeights4 indices address this array directly (no palette offset).
    bps=[]
    for j in joints:
        bps.append(mat_to_v(np.linalg.inv(Z[j])))
    json.dump({"vertex_buffer":vb,"index_buffer":IDX,"bind":bind,"bindposes":bps},
              open(os.path.join(out,"mesh_bind.json"),"w"),ensure_ascii=False)
    # ---- texture ----
    try:
        mat=g["materials"][prim.get("material",0)]
        ti=mat["pbrMetallicRoughness"]["baseColorTexture"]["index"]
        bv=g["bufferViews"][g["images"][g["textures"][ti]["source"]]["bufferView"]]
        open(os.path.join(out,"diffuse.jpg"),"wb").write(bins[bv.get("byteOffset",0):bv.get("byteOffset",0)+bv["byteLength"]])
    except Exception as e: print("texture skipped:",e)
    # ---- animations ----
    for anim in g.get("animations",[]):
        ch={}
        for c in anim["channels"]:
            s=anim["samplers"][c["sampler"]]
            ch.setdefault(c["target"]["node"],{})[c["target"]["path"]]=(
                [v[0] for v in acc(g,bins,s["input"])],acc(g,bins,s["output"]))
        if not ch: continue
        t0=min(v["rotation"][0][0] for v in ch.values() if "rotation" in v)
        t1=max(v["rotation"][0][-1] for v in ch.values() if "rotation" in v)
        # glTF skinning = G(t) * IBM. ZEngine's inverse_bind = inverse(Z_bind)
        # = IBM, so the bone's derived global must be the NODE-HIERARCHY global
        # G(t), not the skin-root-relative one. No R_skin multiply here.
        bind_rot=[qnorm([b["binding_pose"]["rotation"][k] for k in ("x","y","z","w")]) for b in bones]
        bind_pos=[np.array([b["binding_pose"]["position"][k] for k in ("x","y","z")]) for b in bones]
        def ganim(j,t):
            n=nodes[j]
            ar=sample(ch[j]["rotation"][1],ch[j]["rotation"][0],t) if j in ch and "rotation" in ch[j] else n.get("rotation",[0,0,0,1])
            at=sample(ch[j]["translation"][1],ch[j]["translation"][0],t) if j in ch and "translation" in ch[j] else n.get("translation",[0,0,0])
            m=trs(ar,at,n.get("scale",[1,1,1]))
            return ganim(parent[j],t)@m if j in parent else m
        outs=[{"name":nm,"position_keys":[],"rotation_keys":[],"scaling_keys":[]} for nm in names]
        for f in range(frames):
            t=t0+(t1-t0)*f/frames
            Zt={j:st(C@ganim(j,t)) for j in joints}
            for i,j in enumerate(joints):
                pi=jidx.get(parent.get(j,-1),-1)
                base=Zt[joints[pi]] if pi>=0 else np.eye(4)
                L=np.linalg.inv(base)@Zt[j]
                d=qmul(m2q(L),qinv(bind_rot[i])); d=d/np.linalg.norm(d)
                # Drop root translation: locomotion is driven by MotorComponent,
                # clips must be in-place loops.
                dp=np.zeros(3)
                outs[i]["rotation_keys"].append({"x":round(d[0],6),"y":round(d[1],6),"z":round(d[2],6),"w":round(d[3],6)})
                outs[i]["position_keys"].append({"x":round(dp[0],6),"y":round(dp[1],6),"z":round(dp[2],6)})
                outs[i]["scaling_keys"].append({"x":1.0,"y":1.0,"z":1.0})
        nm=anim.get("name","Anim")
        json.dump({"node_map":{"convert":names},
                   "clip_data":{"total_frame":frames,"node_count":len(outs),"node_channels":outs},
                   "skeleton_file_path":""},
                  open(os.path.join(out,f"Z_{nm}.animation_clip.json"),"w"),ensure_ascii=False,indent=2)
        print("clip",nm,"duration",round(t1-t0,3))
    print("bones",len(bones),"verts",len(vb),"indices",len(IDX),"->",out)

if __name__=="__main__": main()
