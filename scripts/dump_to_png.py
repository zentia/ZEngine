#!/usr/bin/env python3
"""Convert BloomPass DumpChain RGBA16F files to viewable PNGs (stdlib only)."""
import glob, os, struct, sys, zlib, math

def half(h):
    s=(h&0x8000)<<16; e=(h>>10)&0x1F; f=h&0x3FF
    if e==0: return struct.unpack("<f",struct.pack("<I",s))[0]
    if e==31: return float("nan") if f else float("inf")
    return (-1 if s else 1)*(2.0**(e-15))*(1.0+f/1024.0)

def png(path,w,h,rgb):
    def chunk(t,d):
        c=struct.pack(">I",len(d))+t+d
        return c+struct.pack(">I",zlib.crc32(t+d)&0xffffffff)
    raw=b"".join(b"\0"+rgb[y*w*3:(y+1)*w*3] for y in range(h))
    with open(path,"wb") as f:
        f.write(b"\x89PNG\r\n\x1a\n")
        f.write(chunk(b"IHDR",struct.pack(">IIBBBBB",w,h,8,2,0,0,0)))
        f.write(chunk(b"IDAT",zlib.compress(raw,6)))
        f.write(chunk(b"IEND",b""))

d=sys.argv[1] if len(sys.argv)>1 else "/sdcard/Download/DSH-Go/zengine-dump"
o=sys.argv[2] if len(sys.argv)>2 else "/tmp/zdump_png"
os.makedirs(o,exist_ok=True)
for p in sorted(glob.glob(os.path.join(d,"*.rgba16f"))):
    st=os.path.basename(p)[:-8].split("_"); w,h=map(int,st[-1].split("x"))
    vals=struct.unpack_from("<%dH"%(w*h*4),open(p,"rb").read(),0)
    out=bytearray(w*h*3)
    for i in range(w*h):
        r,g,b=(half(vals[i*4+k]) for k in range(3))
        # simple Reinhard tonemap so HDR values are visible
        for k,v in enumerate((r,g,b)):
            if math.isnan(v) or math.isinf(v): v=1.0 if math.isinf(v) else 0.0
            out[i*3+k]=max(0,min(255,int(255*(v/(1.0+v)))))
    q=os.path.join(o,os.path.basename(p)[:-8]+".png")
    png(q,w,h,bytes(out)); print(q)
