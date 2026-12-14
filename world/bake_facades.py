# /// script
# dependencies=["numpy","Pillow>=10,<13"]
# ///
"""Transfer retail triangle UVs and masked TXD materials into PS1 city pages."""
from pathlib import Path
from collections import Counter
import functools,json,struct,sys
import numpy as np
from PIL import Image
root=Path(__file__).resolve().parents[1];out=root/"build/world"
raw=np.memmap(out/"city-mesh.raw",dtype=[("p","<f4",(3,3)),("c","u1",(4,))],mode="r")
refs=np.memmap(out/"city-material.raw",dtype=[("uv","<f4",(3,2)),("img","<u4")],mode="r")
paths=json.loads((out/"city-images.json").read_text())
@functools.lru_cache(maxsize=512)
def texture(i):
    with Image.open(paths[i]) as image:
        return image.convert("RGBA").resize((16,16),Image.Resampling.LANCZOS)
dest=out/"facades";dest.mkdir(exist_ok=True)
road_ids=dict(map(int,line.split()) for line in (out/"road-ids.txt").read_text().splitlines())
total=masked=0
for path in (out/'cells').glob('*.bin'):
    data=path.read_bytes();nv,nf=struct.unpack_from('<II',data)
    points=np.frombuffer(data,dtype='<i2',count=4*nv,offset=6152).reshape(-1,4)[:,:3]/64
    points+=np.array([*map(int,path.stem.split('_')),0])*64
    faces=np.frombuffer(data,dtype='<u2',offset=6152+nv*8).reshape(-1,4)
    orig=np.fromfile(path.with_suffix('.src'),dtype='<u4')
    assert len(orig)==nf
    imgs=refs['img'][orig]
    cut={i for i in set(imgs) if paths[i] and texture(i).getchannel("A").getextrema()[0]<96}
    idx=[j for j,i in enumerate(imgs) if paths[i] ]
    usage=Counter(i for i in imgs[idx] if i not in road_ids)
    slots={i:k for k,i in enumerate(sorted(usage,key=lambda i:(i in cut,usage[i]),reverse=True)[:16])}
    palette=Image.new("RGBA",(64,64));overlay=np.full((nf,7),255,dtype='u1')
    for i,k in slots.items():palette.paste(texture(i),(k%4*16,k//4*16))
    if idx:
        src=raw['p'][orig[idx]].astype('f8');tri=points[faces[idx,:3]]
        a=src[:,0];u=src[:,1]-a;v=src[:,2]-a
        def dot(x,y):return (x*y).sum(axis=-1)
        uu=dot(u,u);vv=dot(v,v);uv=dot(u,v);det=uu*vv-uv*uv
        delta=tri-a[:,None,:];du=dot(delta,u[:,None,:]);dv=dot(delta,v[:,None,:])
        good=det>1e-10;den=np.where(good,det,1)[:,None]
        w1=(du*vv[:,None]-dv*uv[:,None])/den;w2=(dv*uu[:,None]-du*uv[:,None])/den
        tex=refs['uv'][orig[idx]];xy=tex[:,:1]+w1[:,:,None]*(tex[:,1:2]-tex[:,:1])+w2[:,:,None]*(tex[:,2:3]-tex[:,:1])
        xy[:,:,1]=1-xy[:,:,1];good &= np.isfinite(xy).all(axis=(1,2)) & (np.abs(xy).max(axis=(1,2))<1e6);xy[~good]=0;size=np.array([64 if imgs[j] in road_ids else 16 for j in idx])[:,None,None];xy=np.rint(size*xy).astype('i');xy-=size*(xy.min(axis=1,keepdims=True)//size)
        for k,j in enumerate(idx):
            i=imgs[j]
            if i in road_ids and good[k]:
                coords=xy[k].copy()
                # Preserve the cross-road axis (and its painted lane position)
                # when a long face exceeds the GPU's byte UV repeat range.
                for axis in range(2):
                    while coords[:,axis].max()>255:
                        coords[:,axis]//=2
                overlay[j]=[32+road_ids[i],*coords.ravel()];continue
            if i in cut:overlay[j,0]=254
            if i in slots and good[k] and xy[k].max()<=255:
                overlay[j]=[slots[i],*xy[k].ravel()];total+=1;masked+=i in cut
    # CLUT entry zero skips transparent pixels on PS1. Opaque black uses 0x8000.
    img=palette.convert("RGB").quantize(15);colors=(img.getpalette()+[0]*45)[:45]
    clut=[0]+[((colors[j]>>3)|((colors[j+1]>>3)<<5)|((colors[j+2]>>3)<<10)) or 32768 for j in range(0,45,3)]
    b=np.where(np.asarray(palette.getchannel("A")).ravel()<96,0,np.asarray(img).ravel()+1).astype('u1')
    (dest/path.name).write_bytes(struct.pack('<16H',*clut)+(b[::2]|b[1::2]<<4).tobytes()+overlay.tobytes())
print(total,"textured triangles,",masked,"with cutout materials")
