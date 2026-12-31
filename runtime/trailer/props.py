# /// script
# dependencies = ["numpy","pillow","lz4"]
# ///
"""Reduce the two trailer vehicles from the local retail archive."""
import ctypes
import struct
import sys
from pathlib import Path
import numpy as np

root=Path(__file__).resolve().parents[2]
sys.path[:0]=[str(root/".deps/DragonFF"),str(root/"runtime")]
from gtaLib.dff import dff
from bike import export_bike
from retail_path import retail_dir

archive=retail_dir(root)/"models"
index={n.split(b"\0")[0].decode().lower():(s,c) for s,c,n in struct.iter_unpack("<II24s",(archive/"gta3.dir").read_bytes())}
simplify=ctypes.CDLL(str(root/"build/disc/meshopt.dylib")).meshopt_simplify
p=ctypes.c_void_p
z=ctypes.c_size_t
simplify.argtypes=[p,p,z,p,z,z,z,ctypes.c_float,ctypes.c_uint,p]
simplify.restype=z
with (archive/"gta3.img").open("rb") as bank, (root/"build/trailer/props.h").open("w") as out:
    for name in ("rio","pcj600"):
        offset,count=index[name+".dff"];bank.seek(offset*2048)
        model=dff();model.load_memory(bank.read(count*2048));m=model.clumps[0]
        matrices=[]
        for frame in m.frame_list:
            mat=np.eye(4);mat[:3,:3]=np.asarray(frame.rotation_matrix).T;mat[:3,3]=frame.position
            matrices.append(matrices[frame.parent]@mat if frame.parent>=0 else mat)
        if name=="pcj600":
            offset,count=index["pcj600.txd"];bank.seek(offset*2048)
            ide=(archive.parent/"data/default.ide")
            if not ide.exists():ide=retail_dir(root,"vehicle-source")/"data/default.ide"
            rows=(line.split(",") for line in ide.read_text(encoding="latin1").splitlines())
            diameter=float(next(r[-1] for r in rows if len(r)>2 and r[1].strip()=="pcj600"))
            export_bike(out,m,matrices,bank.read(count*2048),root/"build/trailer",diameter)
            continue
        points={};faces=[]
        for atom in m.atomic_list:
            panel=m.frame_list[atom.frame].name.lower()
            if any(tag in panel for tag in ("_dam","_vlo","extra","windscreen")):continue
            g=m.geometry_list[atom.geometry]
            xyz=np.array(g.vertices)@matrices[atom.frame][:3,:3].T+matrices[atom.frame][:3,3]
            pts,remap=np.unique(np.rint(xyz*64),axis=0,return_inverse=True)
            pts=np.ascontiguousarray(pts,dtype=np.float32)
            for j,material in enumerate(g.materials):
                tris=[(t.a,t.b,t.c) for t in g.triangles if t.material==j]
                if not tris:continue
                ids=np.ascontiguousarray(remap.ravel()[tris],dtype=np.uint32)
                buf=np.empty_like(ids)
                n=simplify(buf.ctypes.data,ids.ctypes.data,ids.size,pts.ctypes.data,len(pts),12,min(ids.size,max(12,ids.size//6)),.15,0,None)
                color=np.array(material.color[:3],dtype=float)
                if tuple(color)==(60,255,0) or tuple(color)==(255,0,175):color=np.array([165,43,54])
                if 'wheel' in panel:color=np.array([53,55,57])
                for tri in buf.ravel()[:n].reshape(-1,3):
                    v=pts[tri];normal=np.cross(v[1]-v[0],v[2]-v[0])
                    light=.61+.37*abs(normal@np.array([.35,.2,.91]))/max(1,np.linalg.norm(normal))
                    shade=tuple(np.clip(color*light,12,245).astype(int))
                    keys=[points.setdefault(tuple(vv.astype(int)),len(points)) for vv in v]
                    faces.append((keys,shade))
        def row(items):return '{'+','.join(map(str,items))+'}'
        print('static const struct Point '+name+'_v[]={'+','.join(row((*v,0)) for v in points)+'};',file=out)
        print('static const struct Face '+name+'_f[]={'+','.join('{'+row(ids)+','+row(rgb)+',253,0}' for ids,rgb in faces)+'};',file=out)
        print('static const struct Mesh '+name+'_mesh={'+f'{name}_v,{name}_f,{len(points)},{len(faces)}'+'};',file=out)
        print(name,len(points),len(faces))

# Pack the end card as a four-color bitmap, expanded only during the title shot.
from PIL import Image,ImageDraw,ImageFont
image=Image.new("L",(256,160))
draw=ImageDraw.Draw(image)
fonts=Path("/System/Library/Fonts/Supplemental")
for y,word,size,font,ink in [(0,"grand theft auto",30,"Impact.ttf",1),(26,"Vice City",56,"Brush Script.ttf",2),(94,"P L A Y S T A T I O N",11,"Arial Black.ttf",3),(108,"F A N   R E C R E A T I O N",8,"Arial Black.ttf",1),(124,"OUT NOW",17,"Arial Black.ttf",2),(146,"github.com/mindingulove/vc-ps1",13,"Arial Bold.ttf",1)]:
    face=ImageFont.truetype(str(fonts/font),size)
    draw.fontmode="1"
    draw.text((128,y),word,font=face,fill=ink,anchor="mt")
from itertools import groupby
import lz4.block
runs=[]
for ink,pixels in groupby(image.tobytes()):
    count=sum(1 for _ in pixels)
    while count:
        length=min(64,count)
        runs.append(((length-1)<<2)|ink)
        count-=length
with (root/"build/trailer/props.h").open("a") as out:
    print(f"enum {{ TITLE_RUN_BYTES={len(runs)} }};",file=out)
    packed=lz4.block.compress(bytes(runs),store_size=False)
    print("static const unsigned char title_packed[]={"+",".join(map(str,packed))+"};",file=out)
