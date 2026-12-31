# /// script
# dependencies=["numpy","pillow","lz4","shapely>=2.1,<3"]
# ///
"""Pack one planar mesh per placement, with near and far texture levels."""
from pathlib import Path
from collections import defaultdict
from functools import lru_cache
import json,struct,math
import numpy as np
import lz4.block as lz
from bridge_materials import terrain_masonry
from building_shade import bake_detached_shadows, shade_hotels, trim_window_backing
from pier_cover import outside_piers, pier_solids, split_pier_frontage
from street_front import front_texture
from wall_grade import WallGrades
from PIL import Image
world=Path(__file__).resolve().parents[1]/'build/world';out=world.parent/'disc'
source=np.memmap(world/'near-building.raw',mode='c',dtype=[('p','<f4',(3,3)),('uv','<f4',(3,2)),('img','<u4'),('rgb','u1',(4,))])
paths=json.loads((world/'city-images.json').read_text())
@lru_cache(maxsize=512)
def texture(i):
    image=Image.open(paths[i]).convert('RGBA')
    # Preserve individual leaves when the full hedge tile repeats along a wall.
    sample=Image.Resampling.NEAREST if Path(paths[i]).stem=='hedgewall_64' else Image.Resampling.LANCZOS
    tile=image.resize((16,16),sample)
    if Path(paths[i]).stem=='was_meshfence':
        # A filtered 16px tile merges the fine wire into opaque patches.
        # Keep the authored frame and use a repeating diamond for its mesh.
        alpha=np.array(image.resize((16,16),Image.Resampling.NEAREST).getchannel('A'))
        y,x=np.indices((10,16))
        alpha[4:14]=np.where((x==1) | (y==0) | ((x+y)%8==0) | ((x-y)%8==0),255,0)
        tile.putalpha(Image.fromarray(alpha))
    return tile
opaque_windows=[i for i,path in enumerate(paths) if "window" in Path(path).stem
                and texture(i).getchannel("A").getextrema()[0]==255]
ground_images={i for i,path in enumerate(paths) if Path(path).stem in {'grass_128hv','whitesand_256'} or Path(path).stem.startswith('ws_alley_conc')}
shore_images={i for i,path in enumerate(paths) if Path(path).stem in {
    "rock1_128","rocktq128","grassstoneedge_256","gravelkb_128","grass_concpath_128hv","ws_gravel2grass128"}}
road_images={int(row.split()[0]) for row in (world/"road-ids.txt").read_text().splitlines()}
view_ids=list(map(int,(world/'building-view-ids.txt').read_text().split()))
views=np.memmap(world/'building-views.raw',mode='r',dtype=[('box','<f4',(8,3)),('rgba','u1',(5,32,32,4))])
assert len(view_ids)==len(views)
view_index={placement:k for k,placement in enumerate(view_ids)}

duplicate_leaves=0
spatial=defaultdict(list);total=0;maxsize=0;pages=0
def blocks(idx):
    if len(idx)<=1000 and len(set(src['img'][idx]))<=16:
        vertices=np.rint(src['p'][idx].reshape(-1,3)*64).astype('i4')
        if len(np.unique(vertices,axis=0))<=1024:
            yield idx
            return
    xyz=centers[idx];order=np.argsort(xyz[:,np.ptp(xyz,axis=0).argmax()],kind='stable');m=len(idx)//2
    yield from blocks(idx[order[:m]]);yield from blocks(idx[order[m:]])
@lru_cache(maxsize=256)
def texture_patch(image, grid, x, y):
    with Image.open(paths[image]) as source:
        w,h=source.size
        return source.convert('RGBA').resize((16,16),Image.Resampling.LANCZOS,
            (x*w/grid,y*h/grid,(x+1)*w/grid,(y+1)*h/grid))

def detail_tiles(tri,slots,atlas,uv):
    # Repack small authored UV islands (window frames, signs and balcony trim)
    # into spare material tiles before rounding coordinates to PS1 texels.
    groups=defaultdict(list)
    for j,(image,coords) in enumerate(zip(tri['img'],uv)):
        if image not in slots or not np.isfinite(coords).all():continue
        for grid in (4,2):
            q=coords*grid
            lo=np.floor(q.min(0)+.001).astype(int)
            if np.all(q.max(0)<=lo+1.001):
                groups[image,grid,*(lo%grid)].append((j,lo))
                break
    which={}
    for k,(key,faces) in enumerate(sorted(groups.items(),key=lambda e:-len(e[1]))):
        slot=len(slots)+k
        if slot>=16:break
        image,grid,x,y=key
        atlas.paste(texture_patch(image,grid,x,y),(16*(slot%4),16*(slot//4)))
        for j,lo in faces:
            uv[j]=np.clip(uv[j]*grid-lo,0,15/16)
            which[j]=slot
    return which

from spatial_faces import group_faces
from foliage import leaf_id, is_foliage
leaf_ids={i:leaf_id(p) for i,p in enumerate(paths) if leaf_id(p) is not None}

def write_page(ids,bank,placement,parts,standalone):
    global total,maxsize,pages,duplicate_leaves
    if is_foliage(names[placement][0]):
        # The PS1 leaf renderer is two-sided. Retail often stores the same
        # textured triangle twice with opposite winding.
        unique={}
        for face_id in ids:
            face=src[face_id]
            corners=sorted(tuple(p)+tuple(uv) for p,uv in zip(face['p'],face['uv']))
            key=(int(face['img']),face['rgb'].tobytes(),tuple(corners))
            unique.setdefault(key,face_id)
        duplicate_leaves+=len(ids)-len(unique)
        ids=list(unique.values())
    tri=src[ids];low=tri['p'].min(axis=(0,1));high=tri['p'].max(axis=(0,1))
    origin=np.floor((low+high)/2).astype(int);points=np.rint((tri['p']-origin)*64).astype('i4')
    if abs(points).max()>32767:raise ValueError('unrepresentable building')
    points,indices=np.unique(points.reshape(-1,3),axis=0,return_inverse=True)
    indices=indices.reshape(-1,3)
    imgs=tri['img'];slots={i:k for k,i in enumerate(dict.fromkeys(i for i in imgs if paths[i]))}
    assert len(slots)<=16
    atlas=Image.new('RGBA',(64,64))
    for i,k in slots.items():atlas.paste(texture(i),(16*(k%4),16*(k//4)))
    uv=tri['uv'].copy();uv[:,:,1]=1-uv[:,:,1]
    foliage=is_foliage(names[placement][0]) or sum(i in leaf_ids for i in imgs)*2>=len(imgs)
    hotel=names[placement][0].startswith(('od_','xod_','odn_'))
    # The Beacon has recessed glazing behind a projecting canopy. A single
    # elevation projects sky through its opaque trim at street level.
    planar_front = hotel and names[placement][0] not in ('xod_beacon_dy', 'od_colony_dy')
    front=front_texture(tri,paths,protect_opaque=True) if planar_front and len(slots)<=8 else None
    if front is not None:
        front_image,front_faces,front_uv=front
        atlas=Image.new('RGBA',(64,64))
        atlas.paste(front_image,(0,0))
        slots={image:k+8 for image,k in slots.items()}
        for image,k in slots.items():atlas.paste(texture(image),(16*(k%4),16*(k//4)))
    detail=detail_tiles(tri,slots,atlas,uv) if hotel and front is None and len(slots)<16 else {}
    pal=atlas.convert('RGB').quantize(15);colors=(pal.getpalette()+[0]*45)[:45]
    hedge=next((i for i in slots if Path(paths[i]).stem=='hedgewall_64'),None)
    if hedge is not None:
        # Shared facade colors can collapse all of the foliage to one dark green.
        base=atlas.convert('RGB').quantize(11).getpalette()[:33]
        leaves=texture(hedge).convert('RGB').quantize(4).getpalette()[:12]
        colors=base+leaves
        delta=np.asarray(atlas,dtype='i4')[:,:,:3,None]-np.array(colors).reshape(15,3).T
        pal=Image.fromarray((delta*delta).sum(axis=2).argmin(axis=2).astype('u1'))
    clut=[0]+[32768|(r>>3)|(g>>3)<<5|(b>>3)<<10 for r,g,b in zip(colors[::3],colors[1::3],colors[2::3])]
    px=np.where(np.asarray(atlas)[:,:,3].ravel()<96,0,np.asarray(pal).ravel()+1).astype('u1')
    small=np.asarray(atlas.resize((32,32),Image.Resampling.BOX)).astype('i4')
    palette=np.array(colors).reshape(15,3)
    error=small[:,:,:3,None]-palette.T[None,None,:,:]
    far=np.where(small[:,:,3]<96,0,1+(error*error).sum(axis=2).argmin(axis=2)).astype('u1').ravel()
    # Glass and signs sit just ahead of the supporting wall in the retail mesh.
    foreground={i for i in slots if any(word in Path(paths[i]).stem for word in ('window','hotsign','hotelsign','shopfront'))}
    faces=bytearray()
    finite=np.isfinite(uv).all(axis=(1,2)) & (np.abs(uv).max(axis=(1,2))<1e6);uv[~finite]=0
    leaf_uv=np.rint(64*uv).astype(int)
    leaf_uv-=64*(leaf_uv.min(axis=1,keepdims=True)//64)
    uv=np.rint(16*uv).astype(int);uv-=16*(uv.min(axis=1,keepdims=True)//16)
    for n,i in enumerate(imgs):
        coords=(uv[n].ravel()%256).tolist() if i in slots else tri['rgb'][n,:3].tolist()+[0]*3
        if i in leaf_ids and leaf_uv[n].max()<=255:
            faces.extend(struct.pack('<3H8B',*indices[n],*leaf_uv[n].ravel(),leaf_ids[i],128))
            continue
        if front is not None and front_faces[n]:
            faces.extend(struct.pack('<3H8B',*indices[n],*front_uv[n].ravel(),254,128))
            continue
        # Terrain carried by a building placement still belongs below pavement.
        tex=51 if i in shore_images and i in slots else 254 if i in slots else 253
        if i in ground_images:
            a,b,c=tri['p'][n]
            normal=np.cross(b-a,c-a)
            if abs(normal[2])>max(abs(normal[0]),abs(normal[1])):tex=57
        faces.extend(struct.pack('<3H8B',*indices[n],*coords,tex,detail.get(n,slots.get(i,0)) | (64 if hotel and i in slots and tri["rgb"][n,3]!=1 else 0) | (32 if i in foreground else 0) | (16 if tri["rgb"][n,3] else 0)))
    # A single complete building can use five pre-rendered views at distance.
    # Store them in its existing 32x32 mip allocation with its existing CLUT.
    proxy=b''
    if not foliage and not np.all(tri["rgb"][:,3]) and standalone and parts==1 and placement in view_index and len(ids)>=64 and not any(i in ground_images for i in slots):
        view=views[view_index[placement]]
        corners=np.rint((view['box']-origin)*64).astype('i4')
        if abs(corners).max()<=32767 and 2600+8*len(points)+14*len(ids)+64<=12*2048:
            sheet=np.zeros((32,32,4),dtype='u1')
            for side in range(5):
                y=(side//2)*10;x=(side%2)*16
                sheet[y:y+10,x:x+16]=Image.fromarray(view['rgba'][side]).resize((16,10),Image.Resampling.BOX)
            rgba=sheet.astype('i4');error=rgba[:,:,:3,None]-palette.T[None,None,:,:]
            far=np.where(rgba[:,:,3]<96,0,1+(error*error).sum(axis=2).argmin(axis=2)).astype('u1').ravel()
            proxy=np.pad(corners,((0,0),(0,1))).astype('<i2').tobytes()
    faces=group_faces(faces,points.tolist())
    order={}
    for offset in range(0,len(faces),14):
        original=struct.unpack_from('<3H',faces,offset)
        struct.pack_into('<3H',faces,offset,*(order.setdefault(k,len(order)) for k in original))
    verts=np.zeros((len(points),4),'<i2');verts[:,:3]=points[list(order)]
    packed=struct.pack('<4H',len(points),len(ids),placement,parts|(0x1000 if all(32<=faces[j]<40 for j in range(12,len(faces),14)) else 0)|(0x2000 if foliage else 0)|(0x8000 if proxy else 0))+struct.pack('<16H',*clut)+(px[::2]|px[1::2]<<4).tobytes()+(far[::2]|far[1::2]<<4).tobytes()+verts.tobytes()+faces+proxy
    sectors=(len(packed)+2047)//2048;assert sectors<=12
    sector=bank.tell()//2048;bank.write(packed);bank.write(bytes(-len(packed)%2048))
    entry=(sector,*origin,*(np.floor(low[:2]).astype(int)),*(np.ceil(high[:2]).astype(int)),sectors)
    for y in range(math.floor((low[1]-128)/128),math.floor((high[1]+128)/128)+1):
        for x in range(math.floor((low[0]-128)/128),math.floor((high[0]+128)/128)+1):spatial[x,y].append(entry)
    total+=len(ids);pages+=1;maxsize=max(maxsize,sectors)
names=json.loads((world/'near-building.json').read_text())
pier_masonry=[i for i,path in enumerate(paths) if Path(path).parts[-2:]==('nbwbridge','bigbrick.png')]
piers=pier_solids(source,pier_masonry)
frontage_materials=[i for i,path in enumerate(paths) if Path(path).stem in {"wallwhitetinge256","grass_128hv","grassgrn256","kb_plain_marble3"}]
city_mesh=np.memmap(world/'city-mesh.raw',mode='r',dtype=[('p','<f4',(3,3)),('flags','<u4')])
city_ids=np.memmap(world/'city-material.raw',mode='r',dtype=[('uv','<f4',6),('id','<u4')])
cover_ids=road_images | ground_images | {i for i,path in enumerate(paths) if Path(path).stem in
    {'bow_church_grass_gen','bow_church_dirt_to_wall','grassgrn256'}}
grades=WallGrades(city_mesh['p'][np.isin(city_ids['id'],list(cover_ids))])
source['rgb'][:,3] = 0
baked_hotels = bake_detached_shadows(source, names, paths)
with (out/'BLDNEAR.BIN').open('wb') as bank:
    start=0
    street_faces=0
    terrain_images=road_images | {i for i,path in enumerate(paths) if terrain_masonry(path) or Path(path).stem.startswith("ws_alley_conc")}
    baked_faces=0
    for placement,(name,n) in enumerate(names):
        src=baked_hotels.get(placement, source[start:start+n])
        if placement not in baked_hotels or name.startswith('od_dirty'):
            src=shade_hotels(src,paths,name)
        if name.startswith(("od_", "xod_", "odn_")):
            src=trim_window_backing(src,opaque_windows)
        src=outside_piers(src,piers,pier_masonry) if len(src) else src
        src=split_pier_frontage(src,piers,frontage_materials)
        if len(src) and not is_foliage(name):
            src=grades.split(src)
        centers=src['p'].mean(axis=1)
        baked_faces+=len(src)
        # Shared road materials are already exported with original UVs in city cells.
        ids=np.flatnonzero(~np.isin(src["img"],list(terrain_images)))
        street_faces+=len(src)-len(ids)
        if len(ids):
            pieces=list(blocks(ids))
            for block in pieces:write_page(block,bank,placement,len(pieces),len(ids)==len(src))
        start+=n
assert total+street_faces+duplicate_leaves==baked_faces and start==len(source)
print("Split",grades.count,"wall triangles at outdoor grade")
print("Removed",duplicate_leaves,"duplicate two-sided foliage faces")
print('Packed',total,'of',baked_faces,'planar faces in',pages,'pages;',street_faces,'street faces owned by city cells',flush=True)
keys=sorted(spatial);xmin=min(x for x,y in keys);xmax=max(x for x,y in keys);ymin=min(y for x,y in keys);ymax=max(y for x,y in keys)
index={};maxsect=0
with (out/'BLDFAR.BIN').open('wb') as bank:
    for x,y in keys:
        info=spatial[x,y]
        packed=struct.pack('<4I',0,16,len(info),0)
        for entry in info:packed+=struct.pack('<I7hH',*entry)
        maxsect=max(maxsect,(len(packed)+2047)//2048)
        compressed=lz.compress(packed,store_size=False)
        # Only pay the decoder cost when it saves at least one full CD sector.
        if (len(compressed)+2055)//2048 < (len(packed)+2055)//2048:
            packed=struct.pack('<2I',len(packed),len(compressed))+compressed
        else:
            packed=struct.pack('<2I',len(packed),0)+packed
        index[x,y]=(bank.tell()//2048,(len(packed)+2047)//2048)
        bank.write(packed);bank.write(bytes(-len(packed)%2048))
assert all(s < 1<<24 and n < 256 for s,n in index.values())
with (out/'building_index.h').open('w') as f:
    print('#define REGION_X',xmin,'\n#define REGION_Y',ymin,'\n#define REGION_W',xmax-xmin+1,'\n#define REGION_H',ymax-ymin+1,'\n#define REGION_SECTORS',maxsect,file=f)
    print('static const struct RegionEntry region_index[]={',file=f)
    for y in range(ymin,ymax+1):print(','.join('{%d,%d}'%index.get((x,y),(0,0)) for x in range(xmin,xmax+1))+',',file=f)
    print('};',file=f)
print('Largest building directory',maxsect,'sectors')
