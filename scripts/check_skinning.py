#!/usr/bin/env python3
"""Numerically compare ZEngine's skinning against glTF's ground truth."""
import json,struct,sys,numpy as np
GLB="/root/workspace/.build-deps/anim-src/Soldier.glb"
OUT="/tmp/zchar"
def q2m(q):
    x,y,z,w=q; return np.array([[1-2*(y*y+z*z),2*(x*y-z*w),2*(x*z+y*w),0],[2*(x*y+z*w),1-2*(x*x+z*z),2*(y*z-x*w),0],[2*(x*z-y*w),2*(y*z+x*w),1-2*(x*x+y*y),0],[0,0,0,1]])
def load():
    b=open(GLB,"rb").read(); ln=struct.unpack_from("<I",b,8)[0]; off=12; g=None; bins=None
    while off<ln:
        cl,ct=struct.unpack_from("<II",b,off); off+=8
        if ct==0x4E4F534A: g=json.loads(b[off:off+cl])
        elif ct==0x004E4942: bins=b[off:off+cl]
        off+=cl
    return g,bins
def acc(g,bins,idx):
    a=g["accessors"][idx]; bv=g["bufferViews"][a["bufferView"]]
    n={"SCALAR":1,"VEC2":2,"VEC3":3,"VEC4":4,"MAT4":16}[a["type"]]
    fmt={5126:"f",5123:"H",5125:"I",5121:"B"}[a["componentType"]]; sz=struct.calcsize(fmt)*n
    st=bv.get("byteStride",sz); base=bv.get("byteOffset",0)+a.get("byteOffset",0)
    return [struct.unpack_from("<"+fmt*n,bins,base+i*st) for i in range(a["count"])]
g,bins=load(); nodes=g["nodes"]; skin=max(g["skins"],key=lambda s:len(s["joints"])); joints=skin["joints"]
parent={}
for i,n in enumerate(nodes):
    for c in n.get("children",[]): parent[c]=i
def gb(i):
    n=nodes[i]; m=q2m(n.get("rotation",[0,0,0,1])); m[:3,3]=n.get("translation",[0,0,0])
    return gb(parent[i])@m if i in parent else m
ibm=[np.array(v).reshape(4,4).T for v in acc(g,bins,skin["inverseBindMatrices"])]
# --- ZEngine side from generated assets ---
sk=json.load(open(OUT+"/skeleton.json"))["bones_map"]
clip=json.load(open(OUT+"/Z_Idle.animation_clip.json"))["clip_data"]["node_channels"]
mesh=json.load(open(OUT+"/mesh_bind.json"))
def local_from(bp,delta=None,dpos=(0,0,0)):
    r=bp["rotation"]; q=np.array([r["x"],r["y"],r["z"],r["w"]])
    if delta is not None:
        d=np.array([delta["x"],delta["y"],delta["z"],delta["w"]])
        # ZEngine: local = delta * bind (quaternion multiply)
        x1,y1,z1,w1=d; x2,y2,z2,w2=q
        q=np.array([w1*x2+x1*w2+y1*z2-z1*y2,w1*y2-x1*z2+y1*w2+z1*x2,w1*z2+x1*y2-y1*x2+z1*w2,w1*w2-x1*x2-y1*y2-z1*z2])
        q=q/np.linalg.norm(q)
    m=q2m(q); m[:3,3]=[bp["position"]["x"]+dpos[0],bp["position"]["y"]+dpos[1],bp["position"]["z"]+dpos[2]]
    return m
def derive(deltas):
    G=[]
    for i,b in enumerate(sk):
        pi=b.get("parent_index",-1)
        m=local_from(b["binding_pose"],deltas[i] if deltas else None)
        G.append(G[pi]@m if pi>=0 else m)
    return G
Zb=derive(None)
Ib=[np.linalg.inv(m) for m in Zb]
fr=0
deltas=[c["rotation_keys"][fr] for c in clip]
Gz=derive(deltas)
SK=[Gz[i]@Ib[i] for i in range(len(sk))]
print("bind global root",np.round(Zb[0][:3,3],4))
print("bind skinning[0] max offdiag",np.round(np.max(np.abs(SK[0]-np.eye(4))) if fr==0 else "n/a",4))
# glTF ground truth at t=0 (animation sample)
anim=next(a for a in g["animations"] if a.get("name")=="Idle")
ch={}
for c in anim["channels"]:
    s=anim["samplers"][c["sampler"]]
    ch.setdefault(c["target"]["node"],{})[c["target"]["path"]]=([v[0] for v in acc(g,bins,s["input"])],acc(g,bins,s["output"]))
def ganim(j,t=0.0):
    n=nodes[j]
    ar=ch[j]["rotation"][1][0] if j in ch and "rotation" in ch[j] else n.get("rotation",[0,0,0,1])
    at=ch[j]["translation"][1][0] if j in ch and "translation" in ch[j] else n.get("translation",[0,0,0])
    m=q2m(ar); m[:3,3]=at
    return ganim(parent[j],t)@m if j in parent else m
GT=[ganim(j)@ibm[i] for i,j in enumerate(joints)]
# compare a few skinned vertices
for vi in [0,100,1000]:
    v=np.array([mesh["vertex_buffer"][vi][k] for k in ("px","py","pz")]+[1.0])
    b=mesh["bind"][vi]
    zr=np.zeros(4)
    for k in range(4):
        w=b.get(f"weight{k}",0.0); idx=b.get(f"index{k}",0)
        if w>0: zr+=w*(SK[idx-1]@v if idx>0 else v)
    gr=np.zeros(4)
    for k in range(4):
        w=b.get(f"weight{k}",0.0); idx=b.get(f"index{k}",0)
        if w>0: gr+=w*(GT[idx-1]@v)
    print("vertex",vi,"ZEngine",np.round(zr[:3],4),"glTF",np.round(gr[:3],4),"diff",np.round(np.abs(zr[:3]-gr[:3]),4))
