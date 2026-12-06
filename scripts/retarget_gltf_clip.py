#!/usr/bin/env python3
"""Retarget a Mixamo glTF animation into ZEngine's AnimationClip JSON.

ZEngine channels are DELTAS on its own bind pose:
    local_rotation(t) = delta(t) * bind_rotation
glTF animation channels replace each node's local TRS. Retargeting formula:

    Z_i(t)   = G_j(t) * inverse(G_j_bind) * Z_i_bind
    delta_i  = rot(inverse(Z_parent(t)) * Z_i(t)) * inverse(bind_rot_Z_i)

where G_j is the glTF joint's global bind/animation matrix and Z_i is the
ZEngine bone's global matrix. Bind time yields delta = identity, so the result
is exactly in ZEngine's delta convention. Root translation is dropped: the
engine drives locomotion itself, clips are in-place loops.
"""
import json, math, os, struct, sys
import numpy as np

MIXAMO_TO_BIPED = {
    "Hips": "biped Pelvis",
    "Spine": "biped Spine", "Spine1": "biped Spine1", "Spine2": "biped Spine2",
    "Neck": "biped Neck", "Head": "biped Head",
    "LeftShoulder": "biped L Clavicle", "LeftArm": "biped L UpperArm",
    "LeftForeArm": "biped L Forearm", "LeftHand": "biped L Hand",
    "RightShoulder": "biped R Clavicle", "RightArm": "biped R UpperArm",
    "RightForeArm": "biped R Forearm", "RightHand": "biped R Hand",
    "LeftUpLeg": "biped L Thigh", "LeftLeg": "biped L Calf",
    "LeftFoot": "biped L Foot", "LeftToeBase": "biped L Toe0",
    "RightUpLeg": "biped R Thigh", "RightLeg": "biped R Calf",
    "RightFoot": "biped R Foot", "RightToeBase": "biped R Toe0",
}
FINGERS = {"Thumb": "Finger0", "Index": "Finger1", "Middle": "Finger2",
           "Ring": "Finger3", "Pinky": "Finger4"}
for side in ("Left", "Right"):
    s = "L" if side == "Left" else "R"
    for finger, bip in FINGERS.items():
        for n, suffix in enumerate(("1", "2", "3")):
            MIXAMO_TO_BIPED[f"{side}Hand{finger}{suffix}"] = f"biped {s} {bip}{'0'*(n)}"


def q2m(q):
    x, y, z, w = [float(v) for v in q]
    n = math.sqrt(x*x+y*y+z*z+w*w)
    if n < 1e-9: return np.eye(4)
    x, y, z, w = x/n, y/n, z/n, w/n
    return np.array([
        [1-2*(y*y+z*z), 2*(x*y-z*w),   2*(x*z+y*w),   0],
        [2*(x*y+z*w),   1-2*(x*x+z*z), 2*(y*z-x*w),   0],
        [2*(x*z-y*w),   2*(y*z+x*w),   1-2*(x*x+y*y), 0],
        [0,0,0,1]], dtype=float)


def m2q(m):
    r = m[:3,:3]
    t = r[0,0]+r[1,1]+r[2,2]
    if t > 0:
        s = math.sqrt(t+1)*2; w=0.25*s; x=(r[2,1]-r[1,2])/s
        y=(r[0,2]-r[2,0])/s; z=(r[1,0]-r[0,1])/s
    elif r[0,0] > r[1,1] and r[0,0] > r[2,2]:
        s=math.sqrt(1+r[0,0]-r[1,1]-r[2,2])*2; w=(r[2,1]-r[1,2])/s
        x=0.25*s; y=(r[0,1]+r[1,0])/s; z=(r[0,2]+r[2,0])/s
    elif r[1,1] > r[2,2]:
        s=math.sqrt(1+r[1,1]-r[0,0]-r[2,2])*2; w=(r[0,2]-r[2,0])/s
        x=(r[0,1]+r[1,0])/s; y=0.25*s; z=(r[1,2]+r[2,1])/s
    else:
        s=math.sqrt(1+r[2,2]-r[0,0]-r[1,1])*2; w=(r[1,0]-r[0,1])/s
        x=(r[0,2]+r[2,0])/s; y=(r[1,2]+r[2,1])/s; z=0.25*s
    q=np.array([x,y,z,w]); return q/np.linalg.norm(q)


def trs(rot, trans, scale):
    m=q2m(rot); m[:3,3]=trans
    for i in range(3): m[:3,i]*=scale[i]
    return m


def norm_q(q):
    q=np.array(q,dtype=float); return q/np.linalg.norm(q)


def qmul(a,b):
    x1,y1,z1,w1=a; x2,y2,z2,w2=b
    return np.array([w1*x2+x1*w2+y1*z2-z1*y2, w1*y2-x1*z2+y1*w2+z1*x2,
                     w1*z2+x1*y2-y1*x2+z1*w2, w1*w2-x1*x2-y1*y2-z1*z2])


def qinv(q): return np.array([-q[0],-q[1],-q[2],q[3]])


def load_glb(path):
    b=open(path,"rb").read(); ln=struct.unpack_from("<I",b,8)[0]
    off=12; g=None; bins=None
    while off<ln:
        cl,ct=struct.unpack_from("<II",b,off); off+=8
        if ct==0x4E4F534A: g=json.loads(b[off:off+cl])
        elif ct==0x004E4942: bins=b[off:off+cl]
        off+=cl
    return g,bins


def read_accessor(g,bins,idx):
    a=g["accessors"][idx]; bv=g["bufferViews"][a["bufferView"]]
    ct=a["componentType"]; ncomp={"SCALAR":1,"VEC2":2,"VEC3":3,"VEC4":4,"MAT4":16}[a["type"]]
    fmt={5126:"f",5123:"H",5125:"I",5121:"B",5122:"h"}[ct]
    size=struct.calcsize(fmt)*ncomp
    stride=bv.get("byteStride",size)
    base=bv.get("byteOffset",0)+a.get("byteOffset",0)
    out=[]
    for i in range(a["count"]):
        out.append(struct.unpack_from("<"+fmt*ncomp,bins,base+i*stride))
    return out


def sample(values,times,t):
    if t<=times[0]: return values[0]
    if t>=times[-1]: return values[-1]
    lo=0; hi=len(times)-1
    while hi-lo>1:
        mid=(lo+hi)//2
        if times[mid]<=t: lo=mid
        else: hi=mid
    f=(t-times[lo])/(times[hi]-times[lo])
    return tuple(a+(b-a)*f for a,b in zip(values[lo],values[hi]))


def main():
    glb=sys.argv[1] if len(sys.argv)>1 else "Soldier.glb"
    anim_name=sys.argv[2] if len(sys.argv)>2 else "Idle"
    dst=sys.argv[3] if len(sys.argv)>3 else "/tmp/out.animation_clip.json"
    frames=int(sys.argv[4]) if len(sys.argv)>4 else 24
    zsk=sys.argv[5] if len(sys.argv)>5 else os.path.join(os.path.dirname(__file__),"..","engine","asset","objects","character","player","components","animation","data","skeleton_data_root.skeleton.json")
    g,bins=load_glb(glb)
    anim=next(a for a in g["animations"] if a.get("name")==anim_name)
    nodes=g["nodes"]; joints=g["skins"][0]["joints"]
    # channel data per node
    ch={}
    for c in anim["channels"]:
        s=anim["samplers"][c["sampler"]]
        times=[v[0] for v in read_accessor(g,bins,s["input"])]
        vals=read_accessor(g,bins,s["output"])
        ch.setdefault(c["target"]["node"],{})[c["target"]["path"]]=(times,vals)
    t0=min(v["rotation"][0][0] for v in ch.values() if "rotation" in v)
    t1=max(v["rotation"][0][-1] for v in ch.values() if "rotation" in v)
    # glTF global bind matrices
    parent={}
    for i,n in enumerate(nodes):
        for c in n.get("children",[]): parent[c]=i
    def global_bind(i):
        n=nodes[i]; m=trs(n.get("rotation",[0,0,0,1]),n.get("translation",[0,0,0]),n.get("scale",[1,1,1]))
        return global_bind(parent[i])@m if i in parent else m
    G0={i:global_bind(i) for i in range(len(nodes))}
    # animation global matrices at t
    def global_anim(i,t):
        n=nodes[i]
        rot=sample(ch[i]["rotation"][1],ch[i]["rotation"][0],t) if i in ch and "rotation" in ch[i] else n.get("rotation",[0,0,0,1])
        tr=n.get("translation",[0,0,0])
        m=trs(rot,tr,n.get("scale",[1,1,1]))
        return global_anim(parent[i],t)@m if i in parent else m
    # ZEngine skeleton
    sk=json.load(open(zsk,encoding="utf-8"))["bones_map"]
    zbyname={x["name"]:i for i,x in enumerate(sk)}
    Z0=[]
    for x in sk:
        bp=x["binding_pose"]; r=bp["rotation"]; p=bp["position"]
        rot=[r.get("x",0),r.get("y",0),r.get("z",0),r.get("w",1)]
        pos=[p.get("x",0),p.get("y",0),p.get("z",0)]
        m=trs(rot,pos,[1,1,1])
        pi=x.get("parent_index",-1)
        Z0.append(Z0[pi]@m if 0<=pi<len(Z0) else m)
    # Mixamo joint -> ZEngine bone index
    mapping={}
    for j in joints:
        nm=nodes[j].get("name","")
        short=nm.replace("mixamorig:","")
        if short in MIXAMO_TO_BIPED and MIXAMO_TO_BIPED[short] in zbyname:
            mapping[j]=zbyname[MIXAMO_TO_BIPED[short]]
    print("mapped",len(mapping),"of",len(joints),"joints")
    # node_map order from an existing clip
    ref=json.load(open(os.path.join(os.path.dirname(zsk),"W2_CrouchWalk_Aim_F_Loop_IP.animation_clip.json"),encoding="utf-8"))
    order=ref["node_map"]["convert"]
    # retarget each frame
    out_ch=[{"name":nm,"position_keys":[],"rotation_keys":[],"scaling_keys":[]} for nm in order]
    for f in range(frames):
        t=t0+(t1-t0)*f/frames
        Zt={}
        for j in joints:
            if j in mapping:
                Zt[mapping[j]]=global_anim(j,t)@np.linalg.inv(G0[j])@Z0[mapping[j]]
        local={}
        for i in range(len(sk)):
            if i in Zt:
                pi=sk[i].get("parent_index",-1)
                base = Zt[pi] if (0<=pi and pi in Zt) else Z0[pi]
                local[i]=np.linalg.inv(base)@Zt[i]
        for ch_i,nm in enumerate(order):
            bi=zbyname.get(nm)
            q=[0.0,0.0,0.0,1.0]
            if bi in local:
                r=sk[bi]["binding_pose"]["rotation"]
                bq=norm_q([r.get("x",0),r.get("y",0),r.get("z",0),r.get("w",1)])
                d=qmul(m2q(local[bi]),qinv(bq))
                q=d/np.linalg.norm(d)
            out_ch[ch_i]["rotation_keys"].append({"x":round(q[0],6),"y":round(q[1],6),"z":round(q[2],6),"w":round(q[3],6)})
            out_ch[ch_i]["position_keys"].append({"x":0.0,"y":0.0,"z":0.0})
            out_ch[ch_i]["scaling_keys"].append({"x":1.0,"y":1.0,"z":1.0})
    res={"node_map":ref["node_map"],
         "clip_data":{"total_frame":frames,"node_count":len(out_ch),"node_channels":out_ch},
         "skeleton_file_path":ref["skeleton_file_path"]}
    json.dump(res,open(dst,"w",encoding="utf-8"),ensure_ascii=False,indent=2)
    print("wrote",dst,"frames",frames,"anim",anim_name)
    # sanity: bind frame delta should be near identity for mapped bones
    bad=sum(1 for c in out_ch if abs(c["rotation_keys"][0]["w"])<0.999 and c["name"] in zbyname)
    print("non-identity first frame channels",bad)


if __name__=="__main__": main()
