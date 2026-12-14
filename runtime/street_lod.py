"""Simplify only interior fans. Each collapse preserves the original patch perimeter."""
from collections import Counter, defaultdict
from pathlib import Path
import json
import numpy as np
from PIL import Image
import sys

root = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(root/"world"))
from street_front import front_texture

FACADE_TILE = 53

def baked_front(vertices, faces):
    world=root/"build/world"
    names=json.loads((world/"near-building.json").read_text())
    layout=[("p","<f4",(3,3)),("uv","<f4",(3,2)),("img","<u4"),("rgb","u1",(4,))]
    bank=np.memmap(world/"near-building.raw",mode="r",dtype=layout)
    offset=0
    for name,count in names:
        if name=="od_clevelander_dy":
            break
        offset+=count
    else:
        raise ValueError("Missing Clevelander placement")
    triangles=bank[offset:offset+count]
    paths=json.loads((world/"city-images.json").read_text())
    image,chosen,uv=front_texture(triangles,paths)
    mapped={}
    for i in np.flatnonzero(chosen):
        xyz=[tuple(v) for v in np.rint(triangles["p"][i]*64).astype(int)]
        mapped[tuple(sorted(xyz))]=dict(zip(xyz,uv[i].tolist()))
    result={}
    for i,face in enumerate(faces):
        xyz=[tuple(vertices[j][:3]) for j in face[:3]]
        coords=mapped.get(tuple(sorted(xyz)))
        if coords:
            result[i]=[*face[:3],*(n for v in xyz for n in coords[v]),FACADE_TILE,128]
    assert result
    atlas=Image.new("RGBA",(64,64))
    atlas.paste(image)
    # Only the first 32 rows are sampled. The transparent entry is PS1 color zero.
    rgba=np.asarray(atlas,dtype=np.uint16)
    r,g,b=(rgba[:,:,i]>>3 for i in range(3))
    words=np.where(rgba[:,:,3]>=96,(r|(g<<5)|(b<<10))|0x8000,0)
    (root/"build/disc/hotel-front-lod.raw").write_bytes(words.astype("<u2").tobytes())
    return result

def simplify(name,vertices,faces, *, resident=True):
    points=np.asarray(vertices)[:,:3].astype(float)
    baked=baked_front(vertices,faces) if name=="hotel" else {}
    result={i:list(baked.get(i,f)) for i,f in enumerate(faces)}
    cells=[tuple(sum(vertices[k][d] for k in f[:3])//2304 for d in (0,1)) for f in faces] if resident else []
    incident=defaultdict(set)
    for i,f in result.items():
        for v in f[:3]:incident[v].add(i)
    period=64
    max_edge=(12 if name=="road" else 24)*64
    # For each interior vertex, replace its closed planar fan with triangles
    # from a neighboring vertex. Reject folds, UV seams and changes of material.
    for v in range(len(points)):
        ids=sorted(incident[v])
        if len(ids)<3 or (cells and len({cells[i] for i in ids})!=1):continue
        fan=[result[i] for i in ids]
        if len({(f[9],f[10]) for f in fan})!=1:continue
        ring=Counter(k for f in fan for k in f[:3] if k!=v)
        if any(n!=2 for n in ring.values()) or len(ring)!=len(ids):continue
        xyz=points[[f[:3] for f in fan]]
        normal=np.cross(xyz[:,1]-xyz[:,0],xyz[:,2]-xyz[:,0])
        areas=np.linalg.norm(normal,axis=1)
        if min(areas)<1:continue
        axis=normal[0]/areas[0]
        if min(normal@axis/areas)<.9998:continue
        if np.abs((xyz-points[v])@axis).max()>1:continue
        corners={}
        for f in fan:
            start=f.index(v,0,3)
            base=np.array(f[3+2*start:5+2*start])
            for j,k in enumerate(f[:3]):
                uv=np.array(f[3+2*j:5+2*j])-base
                if k in corners and np.any(corners[k]!=uv):break
                corners[k]=uv
            else:continue
            break
        else:
            for dest in sorted(ring,key=lambda n:np.linalg.norm(points[n]-points[v])):
                replacements={}
                for i,f,area in zip(ids,fan,areas):
                    if dest in f[:3]:continue
                    tri=list(f[:3]);j=tri.index(v);tri[j]=dest
                    a,b,c=points[tri]
                    if np.dot(np.cross(b-a,c-a),axis)<1:break
                    if max(np.linalg.norm(a-b),np.linalg.norm(b-c),np.linalg.norm(c-a))>max_edge:break
                    # Preserve affine texture coordinates across the removed fan.
                    p=points[f[:3]]
                    w=np.linalg.lstsq((p[1:]-p[0]).T,points[dest]-p[0],rcond=None)[0]
                    old=np.array(f[3:9]).reshape(3,2)
                    estimate=old[0]+w@(old[1:]-old[0])
                    new=old.copy();new[j]=old[j]+corners[dest]
                    if np.max(np.abs(estimate-new[j]))>1.1:break
                    if f[9]!=FACADE_TILE:
                        new-=np.floor_divide(new.min(axis=0),period)*period
                    if new.min()<0 or new.max()>255:break
                    replacements[i]=[*tri,*new.ravel().tolist(),*f[9:]]
                else:
                    # A valid disk loses exactly two triangles and keeps every
                    # edge of the ring. Non-manifold input stays untouched.
                    if len(replacements)!=len(ids)-2:continue
                    boundary=Counter(tuple(sorted((a,b))) for f in replacements.values()
                                     for a,b in zip(f[:3],f[1:3]+f[:1]))
                    original=Counter(tuple(sorted(k for k in f[:3] if k!=v)) for f in fan)
                    if Counter({e:n for e,n in boundary.items() if n==1})!=original:continue
                    for i in ids:
                        for k in result.pop(i)[:3]:incident[k].discard(i)
                    for i,f in replacements.items():
                        result[i]=f
                        for k in f[:3]:incident[k].add(i)
                    break
    if resident:print(f"{name}: {len(faces)} near, {len(result)} distant triangles, {len(baked)} source facade triangles baked")
    return result
