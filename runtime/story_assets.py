# /// script
# dependencies = ["numpy", "scipy", "numba", "pillow", "lz4"]
# ///
"""Bake the opening retail cutscenes to small, independently decodable PS1 frames."""
import functools
from pathlib import Path
import math
import re
import sqlite3
import struct
import subprocess
import sys

import numpy as np
from numba import njit
from PIL import Image
from scipy.spatial.transform import Rotation
from scipy.spatial import cKDTree

ROOT = Path(__file__).resolve().parents[1]
OUT = ROOT / "build/disc"
sys.path.insert(0, str(ROOT / ".deps/DragonFF"))
from gtaLib.dff import dff
from gtaLib.txd import txd
from import_animations import chunks

from movie_mdec import encode

W,H,FPS = 256,160,8
# Camera and object paths use scene-local coordinates.
SCENES = [
    ("int_a",(231.411,-1277.707,19.069),1),
    ("int_m",(-1601.536,-548.298,13.679),0),
    ("int_d",(-690,-1568,11.44),0),
    ("int_b",(231.411,-1277.707,19.069),1),
    ("law_1a",(141.441,-1366.722,12.163),6),
    ("law_1b",None,0),
    ("law_2a",(141.441,-1366.722,12.163),6),
    ("law_2b",(476.972,-65.503,8.943),17),
    ("law_2c",(440.16,-567.62,10.03),0),
    ("law_3",(141.441,-1366.722,12.163),6),
    ("law_4",(141.441,-1366.722,12.163),6),
]


class Archive:
    def __init__(self,path):
        self.entries={name.split(b"\0")[0].decode("cp1252").lower():(pos,count)
                      for pos,count,name in struct.iter_unpack("<II24s",path.read_bytes())}
        self.stream=path.with_suffix(".img").open("rb")

    def read(self,name):
        pos,count=self.entries[name]
        self.stream.seek(pos*2048)
        return self.stream.read(count*2048)


def object_model(name):
    obj=dff()
    obj.load_memory(models.read(name+".dff"))
    return obj.clumps[0]


@functools.lru_cache(maxsize=64)
def textures(name,size=64):
    if name+".txd" not in models.entries:
        return {}
    obj=txd()
    obj.load_memory(models.read(name+".txd"))
    result={}
    for t in obj.native_textures:
        rgba=np.frombuffer(t.to_rgba(0),np.uint8).reshape(t.height,t.width,4)
        result[t.name.lower()]=np.asarray(Image.fromarray(rgba).resize((size,size)))
    return result


def pose_matrices(clump,clip,times):
    frames=clump.frame_list
    transforms=np.zeros((len(times),len(frames),4,4),np.float32)
    transforms[:,: ,3,3]=1
    channels={}
    for kind,p,n in chunks(clip,0,len(clip)):
        if kind!=b"CPAN":continue
        parts=list(chunks(clip,p,p+n))
        if len(parts)<2:continue
        _,info,_=parts[0]
        name=clip[info:info+24].split(b"\0")[0].decode("cp1252").lower()
        typ,start,size=parts[1]
        data=np.frombuffer(clip[start:start+size],"<f4").reshape(-1,{b"KR00":5,b"KRT0":8,b"KRTS":11}[typ])
        channels[name]=data
    for i,f in enumerate(frames):
        local=transforms[:,i]
        local[:,:3,3]=f.position
        local[:,:3,:3]=np.asarray(f.rotation_matrix).T
        keys=channels.get(f.name.lower())
        if keys is not None and not (f.parent<0 and any(fr.name.lower()==f.name.lower() for fr in frames[1:])):
            kt=keys[:,-1]
            j=np.searchsorted(kt,times,side="right").clip(1,len(kt))-1
            k=np.minimum(j+1,len(kt)-1)
            blend=np.clip((times-kt[j])/np.maximum(kt[k]-kt[j],1e-8),0,1)[:,None]
            q0=keys[j,:4];q1=keys[k,:4]
            q=q0*(1-blend)+q1*blend*np.where((q0*q1).sum(1,keepdims=True)<0,-1,1)
            local[:,:3,:3]=Rotation.from_quat(q).as_matrix().transpose(0,2,1)
            if keys.shape[1]>=8:local[:,:3,3]=keys[j,4:7]*(1-blend)+keys[k,4:7]*blend
        if f.parent>=0:local[:]=transforms[:,f.parent]@local
    return transforms


@njit(cache=True)
def skin_points(pos,mats,ids,weights):
    out=np.zeros((len(pos),3),np.float32)
    for i in range(len(pos)):
        for k in range(4):
            w=weights[i,k]
            if w==0:continue
            m=mats[ids[i,k]]
            for a in range(3):
                out[i,a]+=w*(m[a,0]*pos[i,0]+m[a,1]*pos[i,1]+m[a,2]*pos[i,2]+m[a,3])
    return out


@njit(cache=True)
def raster(image,depth,points,faces,uv,materials,tiles,eye,basis,focal):
    vp=(points-eye)@basis
    poly=np.empty((4,5),np.float32)
    near=.035
    for i in range(len(faces)):
        size=0
        prev=faces[i,2]
        for cur in faces[i]:
            before=vp[prev,2]>=near
            after=vp[cur,2]>=near
            if before!=after:
                f=(near-vp[prev,2])/(vp[cur,2]-vp[prev,2])
                for dim in range(2):
                    poly[size,dim]=vp[prev,dim]+f*(vp[cur,dim]-vp[prev,dim])
                    poly[size,3+dim]=uv[prev,dim]+f*(uv[cur,dim]-uv[prev,dim])
                poly[size,2]=near
                size+=1
            if after:
                for dim in range(3):poly[size,dim]=vp[cur,dim]
                for dim in range(2):poly[size,3+dim]=uv[cur,dim]
                size+=1
            prev=cur
        for b in range(1,size-1):
            a,c=0,b+1
            z0,z1,z2=poly[a,2],poly[b,2],poly[c,2]
            ax=W/2+poly[a,0]*focal/z0;ay=H/2-poly[a,1]*focal/z0
            bx=W/2+poly[b,0]*focal/z1;by=H/2-poly[b,1]*focal/z1
            cx=W/2+poly[c,0]*focal/z2;cy=H/2-poly[c,1]*focal/z2
            den=(by-cy)*(ax-cx)+(cx-bx)*(ay-cy)
            if abs(den)<0.02:continue
            mat=materials[i]
            for y in range(max(0,int(min(ay,by,cy))),min(H,math.ceil(max(ay,by,cy)))):
                for x in range(max(0,int(min(ax,bx,cx))),min(W,math.ceil(max(ax,bx,cx)))):
                    u=((by-cy)*(x+.5-cx)+(cx-bx)*(y+.5-cy))/den
                    v=((cy-ay)*(x+.5-cx)+(ax-cx)*(y+.5-cy))/den
                    w=1-u-v
                    if min(u,v,w)<0:continue
                    u/=z0;v/=z1;w/=z2
                    inv=u+v+w
                    if inv<=depth[y,x]:continue
                    tx=int(math.floor((poly[a,3]*u+poly[b,3]*v+poly[c,3]*w)*tiles.shape[1]/inv))%tiles.shape[1]
                    ty=int(math.floor((poly[a,4]*u+poly[b,4]*v+poly[c,4]*w)*tiles.shape[1]/inv))%tiles.shape[1]
                    color=tiles[mat,ty,tx]
                    if color[3]<96:continue
                    image[y,x]=color[:3];depth[y,x]=inv

class Geometry:
    def __init__(self,g,dictionary,size=64):
        self.points=np.array(g.vertices,np.float32)
        self.faces=np.array([(t.a,t.b,t.c) for t in g.triangles],np.int32)
        self.materials=np.array([t.material for t in g.triangles],np.int32)
        self.uv=np.array(g.uv_layers[0],np.float32) if g.uv_layers else np.zeros((len(self.points),2),np.float32)
        self.tiles=[]
        for m in g.materials:
            tile=textures(dictionary,size).get(m.textures[0].name.lower()) if m.textures else None
            if tile is None:tile=np.full((size,size,4),255,np.uint8)
            self.tiles.append((tile.astype(np.uint16)*np.array(m.color,np.uint16)//255).astype(np.uint8))
        self.tiles=np.array(self.tiles)

    def draw(self,pts,args):
        image,depth,eye,basis,focal=args
        raster(image,depth,np.ascontiguousarray(pts),self.faces,self.uv,self.materials,self.tiles,eye,basis,focal)


def animated(name,clip,times):
    if name+".dff" not in models.entries:
        name=name.rstrip("0123456789")
    if name+".dff" not in models.entries:
        print("Missing cutscene prop",name,flush=True)
        return []
    model=object_model(name)
    mats=pose_matrices(model,clip,times)
    lookup={b.index:i for f in model.frame_list if f.bone_data for b in f.bone_data.bones
            for i,fr in enumerate(model.frame_list) if fr.bone_data and fr.bone_data.header.id==b.id}
    parts=[]
    for a in model.atomic_list:
        g=model.geometry_list[a.geometry]
        if not g.triangles:continue
        geo=Geometry(g,name,256)
        skin=g.extensions.get("skin")
        geo.head=None
        if skin:
            head=next((i for i,f in enumerate(model.frame_list) if f.name.lower()=="head"),None)
            if head is not None:
                geo.head=mats[:,head,:3,3]+np.array([0,0,1.08],np.float32)

            indices=[lookup[i] for i in range(skin.num_bones)]
            palette=mats[:,indices]@np.array(skin.bone_matrices,np.float32).transpose(0,2,1)
            ids=np.array(skin.vertex_bone_indices,np.int32)
            weights=np.array(skin.vertex_bone_weights,np.float32)
            parts.append((geo,lambda k,p=geo.points,m=palette,j=ids,w=weights:skin_points(p,m[k],j,w)))
        else:
            parts.append((geo,lambda k,p=geo.points,m=mats[:,a.frame]:p@m[k,:3,:3].T+m[k,:3,3]))
    return parts


def camera_data(raw):
    rows=[]
    for part in raw.split(b"\0")[0].split(b";")[:4]:
        lines=part.decode().strip().splitlines()
        vals=np.array([[float(v.rstrip("f")) for v in l.rstrip(",").split(",")] for l in lines[1:]])
        if len(vals)<int(lines[0].rstrip(",")):raise ValueError("Incomplete camera track")
        rows.append(vals)
    return rows


def curve(keys,t):
    i=np.searchsorted(keys[:,0],t,side="right")-1
    i=max(0,min(i,len(keys)-2))
    a,b=keys[i],keys[i+1]
    f=np.clip((t-a[0])/max(b[0]-a[0],1e-8),0,1)
    p,left,right=a[1:].reshape(3,-1)
    q,incoming,_=b[1:].reshape(3,-1)
    return (1-f)**3*p+3*(1-f)**2*f*right+3*(1-f)*f*f*incoming+f**3*q


def backdrop(center,interior,scene_name):
    radius=250 if not interior else 100
    rows=db.execute("""select p.model,d.txd,x,y,z,sx,sy,sz,qx,qy,qz,qw from placements p
        join definitions d on d.id=p.model_id where (p.interior=? or (?=0 and p.interior=13)) and abs(x-?)<? and abs(y-?)<?
        and abs(z-?)<65 and lower(p.model) not like 'lod%'""",(interior,interior,center[0],radius,center[1],radius,center[2]))
    parts=[]
    if scene_name=="law_1b":
        rows=list(rows)
        for nm in ("yt_main_body","yt_main_body2","yt_doors14","yacht_chunk_kb"):
            rows.append((nm,"yacht",*yacht_origin,1,1,1,0,0,0,1))
    for name,dictionary,x,y,z,sx,sy,sz,*q in rows:
        name=name.lower()
        if name+".dff" not in models.entries or name.endswith("_nt"):continue
        obj=object_model(name);mat=pose_matrices(obj,b"",[0])[0]
        rot=Rotation.from_quat(q).as_matrix()
        for a in obj.atomic_list:
            g=obj.geometry_list[a.geometry]
            if not g.triangles:continue
            geo=Geometry(g,dictionary.lower())
            m=mat[a.frame]
            pts=((geo.points@m[:3,:3].T+m[:3,3])*[sx,sy,sz])@rot
            pts=(pts+np.array([x,y,z])-center).astype(np.float32)
            parts.append((geo,pts))
    return parts


def sound_blocks(path,frames):
    pcm=subprocess.check_output(["ffmpeg","-v","error","-i",str(path),"-ac","1","-ar","18816","-f","s16le","-"])
    samples=np.zeros(frames*2352,np.int32)
    src=np.frombuffer(pcm,"<i2")
    samples[:min(len(src),len(samples))]=src[:len(samples)]
    v=samples.reshape(-1,28)
    shifts=np.clip(12-np.ceil(np.log2(np.maximum(1,np.abs(v).max(1))/7)),0,12).astype(int)
    step=(1<<(12-shifts))[:,None]
    codes=(np.clip(np.rint(v/step),-8,7).astype(np.uint8)&15)
    data=np.zeros((len(v),16),np.uint8);data[:,0]=shifts
    data[:,2:]=codes[:,::2]|(codes[:,1::2]<<4)
    return data.reshape(frames,-1)


def scene(name,center,interior,bank):
    camera=camera_data(cuts.read(name+".dat"))
    frames=4*math.ceil(max(keys[-1,0] for keys in camera)*FPS/4)
    times=np.arange(frames)/FPS
    actors=[]
    raw=cuts.read(name+".ifp")
    _,begin,size=next(chunks(raw,0,len(raw)))
    for tag,p,n in chunks(raw,begin,begin+size):
        if tag==b"NAME":actor=raw[p:p+n].split(b"\0")[0].decode().lower()
        if tag==b"DGAN":
            if name=="law_1b":actor={"csplay":"csplay2","csmerc":"csmerc2","csalsb":"csalsb2"}.get(actor,actor)
            actors.extend(animated(actor,raw[p:p+n],times))
    background=backdrop(center,interior,name)
    audio=sound_blocks(game/"Audio"/(name+".mp3"),frames)
    start=bank.tell()//2048
    last_eye=focus=None
    zoom=1.0
    speaker=-1
    for k,t in enumerate(times):
        fov,roll,eye,target=(curve(keys,t) for keys in camera)
        forward=target-eye;forward/=np.linalg.norm(forward)
        focal=W*.5/np.tan(np.deg2rad(fov[0])*.5)
        if name not in ("int_m","int_d"):
            choices=[]
            for index,(geo,_) in enumerate(actors):
                if geo.head is None:continue
                delta=geo.head[k]-eye
                depth=delta@forward
                if depth<.45:continue
                direction=delta/np.linalg.norm(delta)
                alignment=direction@forward
                if alignment<.89:continue
                score=alignment-.003*min(depth,12)+(.025 if index==speaker else 0)
                choices.append((score,index,direction,depth))
            if choices:
                _,speaker,direction,depth=max(choices,key=lambda v:v[0])
                # Aim just below the eyes. Keep some shoulder and hand motion in frame.
                direction=direction.copy();direction[2]-=.13/depth
                direction/=np.linalg.norm(direction)
                factor=1.0 if last_eye is None or np.linalg.norm(eye-last_eye)>1.2 else .22
                focus=direction if focus is None else focus+factor*(direction-focus)
                zoom+=factor*(np.clip(40*depth/(.24*focal),1.0,3.2)-zoom)
                forward=focus/np.linalg.norm(focus)
                focal*=zoom
            else:
                focus=None;zoom=1.0;speaker=-1
            last_eye=eye.copy()
        right=np.cross(forward,[0,0,1]);right/=max(np.linalg.norm(right),1e-8)
        up=np.cross(right,forward);angle=np.deg2rad(roll[0])
        basis=np.column_stack((right*np.cos(angle)+up*np.sin(angle),up*np.cos(angle)-right*np.sin(angle),forward))
        image=np.full((H,W,3),[80,117,154] if not interior else [51,55,74],np.uint8);depth=np.zeros((H,W),np.float32)
        args=(image,depth,eye.astype(np.float32),np.ascontiguousarray(basis,np.float32),focal)
        for geo,pts in background:geo.draw(pts,args)
        # Cutscene objects are placed one metre above the camera track origin.
        if name=="int_a":depth.fill(0)
        actor_args=(image,depth,args[2]-np.array([0,0,1],np.float32),args[3],args[4])
        for geo,pose in actors:geo.draw(pose(k),actor_args)
        bank.write(encode(image)+audio[k].tobytes())
        bank.write(bytes(-bank.tell()%2048))
    print(name,frames,"frames",flush=True)
    return start,frames


def surface_samples(name):
    g=object_model(name).geometry_list[0]
    geo=Geometry(g,name)
    weights=np.array([(i,j,12-i-j) for i in range(13) for j in range(13-i)])/12
    points=(weights@geo.points[geo.faces]).reshape(-1,3)
    uv=(weights@geo.uv[geo.faces]).reshape(-1,2)
    return points,uv


def wardrobe(model,filename):
    # Transfer the original suit onto the topology shared by Tommy's gameplay poses.
    points,uv=surface_samples("player")
    other,other_uv=surface_samples(model)
    pixels=np.indices((64,64))[::-1].reshape(2,-1).T/63
    nearest=cKDTree(uv).query(pixels)[1]
    match=cKDTree(other).query(points[nearest])[1]
    x,y=np.rint(other_uv[match]*63).astype(int).T%64
    color=textures(model)[model][y,x,:3].reshape(64,64,3)
    rgb=color.astype(np.uint16)>>3
    r,g,b=rgb.transpose(2,0,1)
    words=r|(g<<5)|(b<<10)
    (OUT/filename).write_bytes(np.where(words,words,32768).astype("<u2").tobytes())


def passenger():
    raw=(game/"anim/ped.ifp").read_bytes()
    _,begin,size=next(chunks(raw,0,len(raw)))
    with (OUT/"story_passenger.h").open("w") as h:
        for tag,p,n in chunks(raw,begin,begin+size):
            if tag==b"NAME":clip=raw[p:p+n].split(b"\0")[0].decode().lower()
            if tag!=b"DGAN" or clip not in ("car_sit","idle_stance"):continue
            seated=clip=="car_sit"
            geo,pose=animated("igmerc2",raw[p:p+n],np.array([0.]))[0]
            points=pose(0)*64
            points[:,2]-=points[:,2].min()
            points[:,1]-=np.median(points[:,1])
            cells=np.rint(points/[10,11,10]).astype(int)
            unique,group=np.unique(cells,axis=0,return_inverse=True)
            group=group.ravel()
            label="mercedes_"+("seated" if seated else "standing")
            print("static const struct Point "+label+"_points[]={",file=h)
            for i in range(len(unique)):
                x,y,z=np.rint(points[group==i].mean(axis=0)).astype(int)
                print("{%d,%d,%d,0},"%(x,y,z-20 if seated else z),file=h)
            print("};\nstatic const struct Face "+label+"_faces[]={",file=h)
            seen=set()
            for fi,face in enumerate(geo.faces):
                a,b,c=group[face]
                key=tuple(sorted((a,b,c)))
                if a==b or b==c or a==c or key in seen:continue
                seen.add(key)
                x,y=np.rint(geo.uv[face].mean(0)*63).astype(int)%64
                r,g,bcol=geo.tiles[geo.materials[fi],y,x,:3]
                print("{{%d,%d,%d},{%d,%d,%d},253,0},"%(a,b,c,r,g,bcol),file=h)
            print("};",file=h)


if __name__=="__main__":
    game=Path(sys.argv[1])
    models=Archive(game/"models/gta3.dir");cuts=Archive(game/"anim/cuts.dir")
    db=sqlite3.connect(ROOT/"build/world/vice-city.db")
    wardrobe("player2","story-suit.raw");wardrobe("player3","story-work.raw");passenger()
    if "--actors-only" in sys.argv:sys.exit(0)
    meta=[]
    with (OUT/"story.tmp").open("wb") as bank:
        for name,center,interior in SCENES:
            if center is None:
                # CREATE_OBJECT for the yacht body saved in SCM global 0xb28.
                scm=(game/"data/main.scm").read_bytes()
                xyz=re.search(rb"\x9b\x02\x04\xf8\x06(.{4})\x06(.{4})\x06(.{4})\x02\x28\x0b",scm,re.S)
                yacht_origin=np.array([struct.unpack("<f",v)[0] for v in xyz.groups()])
                center=yacht_origin+[.003,-1.381,3.149]
            meta.append(scene(name,np.array(center),interior,bank))
        bank.write((OUT/"story-suit.raw").read_bytes())
        bank.write((OUT/"story-work.raw").read_bytes())
    (OUT/"story.tmp").replace(OUT/"story.bin")
    (OUT/"story_movies.h").write_text("static const struct {int sector,frames;} movies[]={"+",".join("{%d,%d}"%m for m in meta)+"};\n")
