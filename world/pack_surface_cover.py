# /// script
# dependencies = ["numpy", "lz4"]
# ///
"""Mark building faces under outdoor surfaces for the PS1 ordering table."""
import json
from pathlib import Path
import re
import struct

import lz4.block
import numpy as np

root = Path(__file__).resolve().parents[1]
world = root / "build/world"
out = root / "build/disc"
paths = json.loads((world / "city-images.json").read_text())
street = {int(line.split()[0]) for line in (world / "road-ids.txt").read_text().splitlines()}
cover_images = [i for i, p in enumerate(paths) if
                (i in street or Path(p).stem.startswith("ws_alley_conc") or Path(p).stem in {"bow_church_grass_gen", "bow_church_dirt_to_wall","grass_128hv","grassgrn256","whitesand_256"})
                and not any(s in Path(p).stem for s in ("seawall", "dockwall"))]
source = np.memmap(world / "city-mesh.raw", mode="r", dtype=[("p", "<f4", (3, 3)), ("color", "u1", 4)])
materials = np.memmap(world / "city-material.raw", mode="r", dtype=[("uv", "<f4", 6), ("id", "<u4")])
triangles = source["p"][np.isin(materials["id"], cover_images)]
origin = np.floor(triangles.min(axis=(0, 1))[:2]).astype(int)-2
limit = np.ceil(triangles.max(axis=(0, 1))[:2]).astype(int)+2
heights = np.full(tuple((limit-origin)[::-1]), -np.inf, dtype="f4")
for a,b,c in triangles:
    u,v = b-a,c-a
    det = u[0]*v[1]-u[1]*v[0]
    if abs(det)<.05 or abs(det)<2*max(abs(u[1]*v[2]-u[2]*v[1]),abs(u[2]*v[0]-u[0]*v[2])):
        continue
    x0,y0 = np.floor(np.minimum(np.minimum(a,b),c)[:2]).astype(int)
    x1,y1 = np.ceil(np.maximum(np.maximum(a,b),c)[:2]).astype(int)
    yy,xx = np.ogrid[y0:y1,x0:x1]
    dx,dy = xx+.5-a[0],yy+.5-a[1]
    s,t = (dx*v[1]-dy*v[0])/det,(u[0]*dy-u[1]*dx)/det
    patch = heights[y0-origin[1]:y1-origin[1], x0-origin[0]:x1-origin[0]]
    np.maximum(patch,np.where((s>=0)&(t>=0)&(s+t<=1),a[2]+s*u[2]+t*v[2],-np.inf),out=patch)

refs = {}
with (out/"BLDFAR.BIN").open("rb") as directory:
    for sector,count in re.findall(r"\{(\d+),(\d+)\}",(out/"building_index.h").read_text()):
        if int(count)==0:
            continue
        directory.seek(int(sector)*2048)
        size,compressed = struct.unpack("<II",directory.read(8))
        raw = directory.read(compressed or size)
        if compressed:
            raw = lz4.block.decompress(raw,uncompressed_size=size)
        _,start,n,_ = struct.unpack_from("<4I",raw)
        for sector,x,y,z,*_ in struct.iter_unpack("<I7hH",raw[start:start+20*n]):
            refs[sector] = (x,y,z)

models = json.loads((world/"near-building.json").read_text())
ranges = json.loads((world/"building-ranges.json").read_text())
concrete = {i for i,p in enumerate(paths) if Path(p).stem in {"concretebig4256128","concretebigb256128"}}

def face_key(triangle):
    return tuple(sorted(map(tuple,np.rint(triangle*64).astype(int))))

stair_risers = {}
for i,((name,_),(start,count)) in enumerate(zip(models,ranges,strict=True)):
    if name not in {"deco_polbuild","hospital","wash_hospital"}:
        continue
    points = source["p"][start:start+count]
    rise = np.ptp(points[:,:,2],axis=1)
    normals = np.cross(points[:,1]-points[:,0],points[:,2]-points[:,0])
    mask = (rise>.12)&(rise<.26)&(np.abs(normals[:,2])<.02)&np.isin(materials["id"][start:start+count],list(concrete))
    stair_risers[i] = {face_key(triangle) for triangle in points[mask]}

# These street walls have separate inward- and outward-facing skins.
# Cull their reverse faces before the PS1 ordering table sorts the signs.
depot_wall_ids = {i for i,path in enumerate(paths) if Path(path).stem in {
    "bow_dryclean_wall_upr", "bow_dryclean_wall_upr_crnr", "pinkbuildmidwall1_256", "highwallbig1_256"}}
closed_walls = {}
for model,((name,_),(first,count)) in enumerate(zip(models,ranges,strict=True)):
    if name=="wshbuildws2326":
        ids=materials["id"][first:first+count]
        closed_walls[model]={face_key(t) for t,i in zip(source["p"][first:first+count],ids) if Path(paths[i]).stem.startswith("fountain")}
    elif name in {"stardepot","starblocks03"}:
        ids = materials["id"][first:first+count]
        closed_walls[model] = {face_key(t) for t in source["p"][first:first+count][np.isin(ids,list(depot_wall_ids))]}

# Attribute shop furniture to its enclosure. From outside, the walls occlude
# the fittings. Inside, the normal per-triangle depth order applies.
interiors = {}
with (out/"shop_bounds.h").open("w") as header:
    print("static const struct {short placement,x0,y0,x1,y1;} shop_bounds[]={",file=header)
    for model,((name,_),(first,count)) in enumerate(zip(models,ranges,strict=True)):
        if name not in {"wash_ammu","wash_hardwares"}:continue
        points=source["p"][first:first+count]
        ids=materials["id"][first:first+count]
        exterior={"","coinlaundryblank256","greenwall2","roof12l","bow_dryclean_wall_lwr","highshopwall1256","tool_store"}
        interiors[model]={face_key(t) for t,i in zip(points,ids) if Path(paths[i]).stem not in exterior}
        bounds=[*np.floor(points[:,:,:2].min((0,1))).astype(int),*np.ceil(points[:,:,:2].max((0,1))).astype(int)]
        print("{%d,%d,%d,%d,%d},"%(model,*bounds),file=header)
    print("};",file=header)

marked = 0
with (out/"building-drive.bin").open("r+b") as bank:
    for sector,offset in refs.items():
        start = sector*2048
        bank.seek(start)
        n,f,model,flags = struct.unpack("<4H",bank.read(8))
        bank.seek(start+2600)
        vertices = np.frombuffer(bank.read(n*8),"<i2").reshape(n,4)
        points = vertices[:,:3]/64+offset
        faces = bytearray(bank.read(f*14))
        indices = np.ndarray((f,3),"<u2",buffer=faces,strides=(14,2))
        tex = np.ndarray((f,),"u1",buffer=faces,offset=12,strides=(14,))
        tri = points[indices]
        # Sample inside each corner as well as the centre. A vertical wall
        # needs its lower portion behind the grass but its crest remains visible.
        mid = tri.mean(axis=1)
        samples = np.concatenate((mid[:,None,:],.75*tri+.25*mid[:,None,:]),axis=1)
        xy = np.floor(samples[:,:,:2]).astype(int)-origin
        sx = np.clip(xy[:,:,0],0,heights.shape[1]-1)
        sy = np.clip(xy[:,:,1],0,heights.shape[0]-1)
        surface = heights[sy,sx]
        # A wall at the edge of a walk can stand between grid sample centres.
        # Its buried portion belongs behind the walk when viewed from above.
        normal = np.cross(tri[:,1]-tri[:,0],tri[:,2]-tri[:,0])
        wall = abs(normal[:,2]) < .2*np.linalg.norm(normal[:,:2],axis=1)
        local = surface[wall].copy()
        wy,wx = sy[wall],sx[wall]
        for dx,dy in ((-1,0),(1,0),(0,-1),(0,1)):
            np.maximum(local,heights[np.clip(wy+dy,0,heights.shape[0]-1),np.clip(wx+dx,0,heights.shape[1]-1)],out=local)
        surface[wall] = local
        under = (surface>samples[:,:,2]+np.where(wall,.025,.25)[:,None]).sum(axis=1)>=3
        select = under & np.isin(tex,[254,253,57])
        if model in interiors:
            for j in np.flatnonzero((tex==254)&~select):
                if face_key(tri[j]) in interiors[model]:tex[j]=43
            bank.seek(start+2600+n*8)
            bank.write(faces)
        if model in closed_walls:
            for j in np.flatnonzero(tex==254):
                if face_key(tri[j]) in closed_walls[model]:
                    faces[j*14+13] |= 64
            bank.seek(start+2600+n*8)
            bank.write(faces)
        if model in stair_risers:
            # The concrete atlas gives the vertical risers the same light as
            # the treads. Bake shaded concrete onto the short upright faces.
            rise = np.ptp(tri[:,:,2],axis=1)
            normal = np.cross(tri[:,1]-tri[:,0],tri[:,2]-tri[:,0])
            risers = (rise>.12)&(rise<.26)&(np.abs(normal[:,2])<.02)&(tex==254)
            for i in np.flatnonzero(risers):
                risers[i] = face_key(tri[i]) in stair_risers[model]
            for i in np.flatnonzero(risers):
                struct.pack_into("<8B",faces,14*i+6,103,99,93,0,0,0,253,0)
            if np.any(risers):
                select[risers] = False
                bank.seek(start+2600+n*8)
                bank.write(faces)
        if not np.any(select):
            continue
        # Two representative indices have six free bits each. Tall towers
        # can put the page origin well over 32 metres above the sidewalk.
        grade = np.median(surface[select][np.isfinite(surface[select])])
        grade = int(np.ceil(grade-offset[2]))
        low = (grade+32)%64-32
        high = (grade-low)//64
        if not -32<=high<=31:
            raise ValueError(f"Unrepresentable cover grade {grade} on page {sector}")
        pad = (int(vertices[0,3])&1023)|((low&63)<<10)
        tex[select] = np.choose(np.searchsorted([57,253,254],tex[select]),[48,49,50])
        bank.seek(start+2600+6)
        bank.write(struct.pack("<H",pad))
        bank.seek(start+2600+8+6)
        bank.write(struct.pack("<H",(int(vertices[1,3])&1023)|((high&63)<<10)))
        bank.seek(start+2600+n*8)
        bank.write(faces)
        bank.seek(start+6)
        bank.write(struct.pack("<H",flags|0x0400))
        marked += np.count_nonzero(select)
print(f"Tagged {marked} building faces below outdoor surfaces")
