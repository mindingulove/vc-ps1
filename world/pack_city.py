# /// script
# dependencies = ["Pillow>=10,<13","numpy","shapely>=2,<3"]
# ///
"""Join Vice City path groups and produce a sector-indexed exterior streaming bank."""
from pathlib import Path
from collections import defaultdict,Counter
import math,mmap,sqlite3,struct,json,statistics
import numpy as np_array
from shapely.geometry import Polygon, box
from shapely import STRtree, union_all
from PIL import Image
from bridge_materials import terrain_masonry
from bridge_deck import BridgeDeck
from spatial_faces import group_faces
from pavement_cover import PavementCover
from road_edges import EDGE_ROWS, anchor_road_edges
root=Path(__file__).resolve().parents[1];world=root/"build/world";out=root/"build/disc"
import sys
sys.path.insert(0,str(root/"runtime"))
from street_lod import simplify
road_before=road_after=changed_cells=0
db=sqlite3.connect(world/"vice-city.db")
ox,oy,oz=216.6577148,-1275.393677,9.697433472
lines=db.execute("select data from sources where lower(path) like '%/paths.ipl'").fetchone()[0].decode().splitlines()
rows=[l.split("#")[0].strip() for l in lines[lines.index("path")+1:]]
median_width=defaultdict(float)
nodes=[];edges=set();pending=defaultdict(list);groups=Counter();matched=0
for i in range(0,len(rows),13):
    if rows[i].lower()=="end":break
    kind,model=map(int,rows[i].split(","))
    if model!=-1:raise ValueError(rows[i])
    groups[kind]+=1
    local={};links=[]
    for j,line in enumerate(rows[i+1:i+13]):
        r=list(map(float,line.split(",")))
        typ,nxt=int(r[0]),int(r[1])
        if not typ:continue
        x,y,z=r[3]/16-ox,r[4]/16-oy,r[5]/16-oz
        ident=None
        if typ==1:
            key=(kind,math.floor(x),math.floor(y))
            candidates=[k for dx in (-1,0,1) for dy in (-1,0,1)
                        for k in pending[(kind,key[1]+dx,key[2]+dy)]
                        if max(abs(x-nodes[k][0]),abs(y-nodes[k][1]))<1 and abs(z-nodes[k][2])<2]
            if candidates:
                ident=min(candidates,key=lambda k:(nodes[k][0]-x)**2+(nodes[k][1]-y)**2)
                prev=nodes[ident];pending[kind,math.floor(prev[0]),math.floor(prev[1])].remove(ident)
                matched+=1
        if ident is None:
            ident=len(nodes);nodes.append((x,y,z,kind))
            if typ==1:pending[key].append(ident)
        if kind==1:median_width[ident]=max(median_width[ident],r[6])
        local[j]=ident
        # Retail pedestrian links mark street crossings in column three.
        # Ambient walkers patrol the sidewalk while cars use the road graph.
        if nxt>=0 and (kind!=0 or not int(r[2])):links.append((j,nxt))
    for a,b in links:
        if local[a]!=local[b]:edges.add(tuple(sorted((local[a],local[b]))))
adj=defaultdict(list)
for a,b in sorted(edges):adj[a].append(b);adj[b].append(a)
source={(int(p.stem.split('_')[0]),int(p.stem.split('_')[1])):p for p in (world/'cells').glob('*.bin')}
bycell=defaultdict(list)
for i,(x,y,z,k) in enumerate(nodes):bycell[math.floor(x/64),math.floor(y/64)].append(i)
keys=sorted(set(source)|set(bycell));xmin=min(x for x,y in keys);xmax=max(x for x,y in keys)
ymin=min(y for x,y in keys);ymax=max(y for x,y in keys);w=xmax-xmin+1;h=ymax-ymin+1
def cell_id(cell):return (cell[1]-ymin)*w+cell[0]-xmin
node_id={ident:(cell_id(key)<<8)|index for key,ns in bycell.items() for index,ident in enumerate(ns)}
assert max(map(len,bycell.values()))<256
maxlinks=max(map(len,adj.values()))
top=Image.open(world/"streets-top.png").convert("RGB")
# Faces represented by the complete building banks must have a single owner.
# The older per-cell simplification can otherwise draw unrelated diagonals in front.
ranges=json.loads((world/'building-ranges.json').read_text())
covered=bytearray((world/'city-material.raw').stat().st_size//28)
for start,count in ranges:
    covered[start:start+count]=bytes([1])*count
index=[(0,0)]*(w*h);largest=0;removed_points=0
road_slots={int(i):int(s) for i,s in (line.split() for line in (world/'road-ids.txt').read_text().splitlines())}
asphalt_ids=set(map(int,(world/"asphalt-ids.txt").read_text().split()))
image_paths=json.loads((world/'city-images.json').read_text())
edge_materials={slot:EDGE_ROWS[name] for i,slot in road_slots.items()
               if (name:=Path(image_paths[i]).stem) in EDGE_ROWS}
# Pin the inner edge of the concrete curb to its actual position at junctions.
concrete_edges={slot:(0,(0,57)) for i,slot in road_slots.items()
                if Path(image_paths[i]).stem=="kbpavement_testconc"}
median_surface={i for i,path in enumerate(image_paths) if Path(path).stem in {"bow_church_grass_gen","bow_church_dirt_to_wall"}}
club_paving={i for i,path in enumerate(image_paths) if Path(path).parts[-2:] in {("od_clubout","stones256.png"),("od_clubout","brickred2.png")}}
# Building-owned courtyard faces can be absent from the reduced terrain mesh.
# Index their original top surfaces in every touched collision cell.
courtyard_support=defaultdict(bytearray)
mesh=np_array.memmap(world/"city-mesh.raw",dtype=[("p","<f4",(3,3)),("flags","<u4")],mode="r")["p"]
images=np_array.memmap(world/"city-material.raw",dtype=[("uv","<f4",6),("id","<u4")],mode="r")["id"]
for tri in mesh[np_array.isin(images,list(club_paving))]:
    normal=np_array.cross(tri[1]-tri[0],tri[2]-tri[0])
    if normal[2]<=2*max(abs(normal[0]),abs(normal[1])):continue
    low=np_array.floor(tri.min(axis=0)/64).astype(int)
    high=np_array.floor(tri.max(axis=0)/64).astype(int)
    for cy in range(low[1],high[1]+1):
        for cx in range(low[0],high[0]+1):
            values=[n for px,py,pz in tri for n in (round((px-cx*64)*8),round((py-cy*64)*8),round(pz*64))]
            courtyard_support[cx,cy].extend(struct.pack('<9hH',*values,261))
# The pool entrance has marble steps over a continuous retail COL ramp.
# Keep its sloping triangles so tyres and bumper probes see the same incline.
col_mesh=np_array.memmap(world/"city-col.raw",dtype=[("p","<f4",(3,3)),("flags","<u4")],mode="r")
collision=col_mesh["p"]
# Retail COL material 2 is grass. Keep the original top triangles so a
# wheel on a grass verge can be distinguished from the paved wheel beside it.
col_material_plus_one=col_mesh["flags"]>>24
grass_roads=defaultdict(bytearray)
for tri in collision[col_material_plus_one==3]:
    normal=np_array.cross(tri[1]-tri[0],tri[2]-tri[0])
    if -normal[2]<.01 or -normal[2]<max(abs(normal[0]),abs(normal[1])):continue
    low=np_array.floor(tri.min(axis=0)/64).astype(int)
    high=np_array.floor(tri.max(axis=0)/64).astype(int)
    for cy in range(low[1],high[1]+1):
        for cx in range(low[0],high[0]+1):
            values=[n for x,y,z in tri for n in (round((x-cx*64)*8),round((y-cy*64)*8),round(z*64))]
            grass_roads[cx,cy].extend(struct.pack('<9hH',*values,2))
pool=collision[(collision[:,:,0].min(1)>=-65)&(collision[:,:,0].max(1)<=-46)&
               (collision[:,:,1].min(1)>=767)&(collision[:,:,1].max(1)<=781)]
# Use the original alley floor triangles where the retail collision grid
# has no support. Rendering may simplify a face independently of its floor.
alley_concrete=[i for i,path in enumerate(image_paths) if Path(path).stem.startswith("ws_alley_conc")]
pavement=[i for i,path in enumerate(image_paths) if Path(path).parts[-2:]==("generic","kbpavement_testconc.png")]
alley_mouth=(mesh[:,:,0].min(1)<240)&(mesh[:,:,0].max(1)>231)&(mesh[:,:,1].min(1)<740)&(mesh[:,:,1].max(1)>732)
alley=mesh[np_array.isin(images,alley_concrete) | (alley_mouth & np_array.isin(images,pavement))]
# Match the Washington shop block’s shared alley pavement by material and elevation.
junction_ids=[i for i in alley_concrete if Path(image_paths[i]).parent.name=="washlandb"]
junctions=mesh[np_array.isin(images,junction_ids)]
alley_index=STRtree([Polygon(tri[:,:2]) for tri in junctions])
alley_grade=junctions[:,:,2].mean(axis=1)
def at_alley(points,cell):
    tri=np_array.asarray(points)/64
    outline=Polygon(tri[:,:2]+np_array.asarray(cell)*64)
    if outline.area<.01:return False
    hits=alley_index.query(outline,predicate="dwithin",distance=.25)
    return np_array.any(np_array.abs(alley_grade[hits]-tri[:,2].mean())<.35)

for faces,material,winding in [(pool,262,-1),(alley,259,1)]:
    for tri in faces:
        normal=np_array.cross(tri[1]-tri[0],tri[2]-tri[0])
        if winding*normal[2]<=max(abs(normal[0]),abs(normal[1])):continue
        low=np_array.floor(tri.min(axis=0)/64).astype(int)
        high=np_array.floor(tri.max(axis=0)/64).astype(int)
        for cy in range(low[1],high[1]+1):
            for cx in range(low[0],high[0]+1):
                values=[n for x,y,z in tri for n in (round((x-cx*64)*8),round((y-cy*64)*8),round(z*64))]
                courtyard_support[cx,cy].extend(struct.pack('<9hH',*values,material))
# Keep architectural treads, landings and wall caps in collision cells. Their
# draw pages can be evicted or simplified independently of pedestrian movement.
pedestrian_support=defaultdict(bytearray)
architectural=("stair","step","ramp","wall","hosp","deco_polbuild")
ped_materials=[i for i,path in enumerate(image_paths) if any(k in Path(path).stem for k in ("stair","step","hedgewall"))]
ped_faces=np_array.isin(images,ped_materials)
# Stunt ramp tops also carry vehicle tyres.
vehicle_ramps=np_array.zeros(len(mesh),dtype=bool)
for (name,_),(start,count) in zip(json.loads((world/"near-building.json").read_text()),ranges,strict=True):
    if any(k in name.lower() for k in architectural):
        ped_faces[start:start+count]=True
    if name=="ramp":vehicle_ramps[start:start+count]=True
for face_id in np_array.flatnonzero(ped_faces):
    tri=mesh[face_id]
    normal=np_array.cross(tri[1]-tri[0],tri[2]-tri[0])
    if normal[2]<=max(.001,abs(normal[0]),abs(normal[1])):continue
    lo=np_array.floor(tri.min(axis=0)/64).astype(int)
    hi=np_array.floor(tri.max(axis=0)/64).astype(int)
    for cy in range(lo[1],hi[1]+1):
        for cx in range(lo[0],hi[0]+1):
            values=[n for px,py,pz in tri for n in (round((px-cx*64)*8),round((py-cy*64)*8),round(pz*64))]
            pedestrian_support[cx,cy].extend(struct.pack('<9hH',*values,254))
            if vehicle_ramps[face_id]:courtyard_support[cx,cy].extend(struct.pack('<9hH',*values,264))
entrance_steps={i for i,path in enumerate(image_paths) if Path(path).parts[-2:]==('wash_hosp','concretebigb2_256128.png')}
# A metre-wide sloping grass shoulder needs only one colour on the PS1.
# Keep the textured cap, original curb profile and wheel-contact triangles.
median_colors={i:Image.open(image_paths[i]).convert("RGB").resize((1,1),Image.Resampling.BOX).getpixel((0,0))
               for i in median_surface}
median_base={i for i,path in enumerate(image_paths) if Path(path).stem=='dockpave_256'}
bridge_masonry={i for i,path in enumerate(image_paths) if terrain_masonry(path)}
dock_walls={i for i,path in enumerate(image_paths) if Path(path).stem.startswith("dockwall")}
seawall_images={i for i,path in enumerate(image_paths) if Path(path).stem=="sea_wall_temp"}
shoreline_images={i for i,path in enumerate(image_paths) if Path(path).stem in {"rock1_128","grassstoneedge_256","rocktq128","sea_wall_temp","old_corugwal2_256"} or Path(path).stem.startswith(("dockwall","kbseawall","seabed")) or "bridg" in Path(path).parent.name}
sea_height=round((struct.unpack_from("<f",db.execute("select data from sources where lower(path)='data/waterpro.dat'").fetchone()[0],4)[0]-.5-oz)*64)
bridge_images={i for i,path in enumerate(image_paths) if "bridg" in Path(path).parent.name or Path(path).parent.name=="bwidge"}
# A deck may use the same texture as nearby streets. Match the placed road
# to the bridge structure below it before selecting the drivable surface.
def supported_deck_faces():
    import shapely
    np=np_array
    mesh=np.memmap(world/"city-mesh.raw",mode="r",dtype=[("p","<f4",(3,3)),("flags","u1",4)])["p"]
    imgs=np.memmap(world/"city-material.raw",mode="r",dtype=[("uv","<f4",6),("id","<u4")])["id"]
    support=mesh[np.isin(imgs,list(bridge_images-set(road_slots)))]
    normal=np.cross(support[:,1]-support[:,0],support[:,2]-support[:,0])
    use=abs(normal[:,2])>np.maximum(abs(normal[:,0]),abs(normal[:,1]))
    support=support[use];normal=normal[use]
    if not len(support):return set()
    index=STRtree(shapely.polygons(support[:,:,:2]))
    road=np.flatnonzero(np.isin(imgs,list(set(road_slots)-bridge_images)))
    mid=mesh[road].mean(axis=1)
    i,j=index.query(shapely.points(mid[:,:2]),predicate="intersects")
    delta=mid[i]-support[j,0]
    gap=(normal[j]*delta).sum(axis=1)/normal[j,2]
    return set(road[i[(gap>=0)&(gap<=8)]])

def grass_under_sidewalks():
    """Find lawn faces that extend under a paved verge at the same grade."""
    import shapely
    def placed(name):
        return np_array.flatnonzero(np_array.isin(images,[i for i,p in enumerate(image_paths) if Path(p).stem==name]))
    grass=placed("grass_128hv")
    walks=placed("kbpavementgrass256")
    lawn=shapely.polygons(mesh[grass,:,:2])
    pavement=shapely.polygons(mesh[walks,:,:2])
    i,j=STRtree(pavement).query(lawn,predicate="intersects")
    area=shapely.area(shapely.intersection(lawn[i],pavement[j]))
    gap=mesh[walks[j],:,2].mean(axis=1)-mesh[grass[i],:,2].mean(axis=1)
    return set(grass[i[(area>0.01)&(gap>=-0.05)&(gap<3)]])

verge_backing=grass_under_sidewalks()
supported_decks=supported_deck_faces()
def under_span_faces():
    """Identify original structural faces under the local sloping road or sidewalk."""
    import shapely
    np=np_array
    # Bridges also use ordinary street materials. Query the actual pavement
    # footprint so piers at a cell edge and abutments at either end are included.
    water_walls={"dockwall2","old_corugwal2_256","dt_bridge_thing","newall6_16c128","grass_128hv"}
    candidates={i for i,path in enumerate(image_paths) if Path(path).stem in water_walls}
    ids=np.flatnonzero(np.isin(images,list(set(road_slots)-candidates)))
    tops=mesh[ids]
    normals=np.cross(tops[:,1]-tops[:,0],tops[:,2]-tops[:,0])
    up=normals[:,2]>2*np.maximum(abs(normals[:,0]),abs(normals[:,1]))
    tops,normals=tops[up],normals[up]
    index=STRtree(shapely.polygons(tops[:,:,:2]))
    ids=np.flatnonzero(np.isin(images,list((bridge_images-set(road_slots))|candidates)))
    triangles=mesh[ids]
    # A vertical face projects to a line. A small tolerance also joins
    # independently quantized edges along the outer rim of the deck.
    footprints=shapely.convex_hull(shapely.polygons(triangles[:,:,:2]))
    i,j=index.query(footprints,predicate="dwithin",distance=0.08)
    # A rail above the pavement must keep normal depth ordering. Compare all
    # three heights to the same local plane, including at a sloping crest.
    delta=triangles[i]-tops[j,0,None,:]
    heights=(delta*normals[j,None,:]).sum(axis=2)/normals[j,2,None]
    return set(ids[i[(heights.max(axis=1)<=0.04)&(heights.mean(axis=1)<-0.08)]])

under_span=under_span_faces()
print("Bridge faces beneath pavement:",len(under_span),flush=True)
submerged_images={i for i,path in enumerate(image_paths) if Path(path).stem.startswith("seabed")}
road_slot_ids=set(road_slots.values())
coast_material={slot:Path(image_paths[i]).stem for i,slot in road_slots.items() if Path(image_paths[i]).stem in {'kbseawall_test','grass_128hv','whitesand_256'}}
# The Ocean Drive neon sheet has an opaque black backing in the converted
# texture. The hotel bank already supplies the shaded balcony underneath.
neon_backing={i for i,path in enumerate(image_paths) if Path(path).parts[-2:]==('od_neons1','black64.png')}
mesh_kinds=(world/"city-mesh.raw").read_bytes()[39::40]
# The ordering table cannot hide buried timber behind every sloping sand face.
# Cull only when one authored sand triangle covers the entire timber triangle.
def buried_beach_faces():
    mesh=np_array.memmap(world/"city-mesh.raw",dtype=[("points","<f4",(3,3)),("flags","<u4")],mode="r")
    material=np_array.memmap(world/"city-material.raw",dtype=[("uv","<f4",6),("image","<u4")],mode="r")
    def indices(stem):
        ids=[i for i,path in enumerate(image_paths) if Path(path).stem==stem]
        return np_array.flatnonzero(np_array.isin(material["image"],ids))
    sand=mesh["points"][indices("whitesand_256")]
    low=sand[:,:,:2].min(axis=1);high=sand[:,:,:2].max(axis=1)
    hidden=set()
    for face in indices("beachwood"):
        tri=mesh["points"][face]
        candidates=(low<=tri[:,:2].min(axis=0)+.001).all(axis=1)&(high>=tri[:,:2].max(axis=0)-.001).all(axis=1)
        for a,b,c in sand[candidates]:
            u,v=b-a,c-a
            det=u[0]*v[1]-u[1]*v[0]
            if abs(det)<.0001:continue
            d=tri-a
            t=(d[:,0]*v[1]-d[:,1]*v[0])/det
            q=(d[:,1]*u[0]-d[:,0]*u[1])/det
            if (t>=-.0001).all() and (q>=-.0001).all() and (t+q<=1.0001).all() and (d[:,2]<t*u[2]+q*v[2]-.01).all():
                hidden.add(face)
                break
    return hidden

# Match the concrete strip under each planted median to its retail sidewalk
# collision. Adjacent roads and building sidewalks retain their own material.
def planted_median_bases():
    caps=mesh[np_array.isin(images,list(median_surface))]
    cap_index=STRtree([Polygon(t[:,:2]) for t in caps])
    selected=set();polygons=[];levels=[]
    for face in np_array.flatnonzero(np_array.isin(images,list(median_base))):
        tri=mesh[face]
        poly=Polygon(tri[:,:2])
        if poly.area==0:continue
        near=cap_index.query(poly,predicate='dwithin',distance=1.5)
        if not any(caps[k,:,2].min()-.5<=tri[:,2].max() and
                   tri[:,2].min()<=caps[k,:,2].max()+.03 for k in near):continue
        selected.add(face);polygons.append(poly);levels.append(tri[:,2].mean())
    return selected,STRtree(polygons),levels

planted_bases,base_index,base_levels=planted_median_bases()
concrete_slots={road_slots[i] for i in alley_concrete if i in road_slots}
cover_ids=[i for i,p in enumerate(image_paths) if Path(p).stem in {'grass_128hv','kbpavement_testconc','kbpavement_test','bow_sidewalk_alt','kbpavementgrass256'}]
pier_materials={i for i,p in enumerate(image_paths) if Path(p).parent.name=="nbwbridge"
                and Path(p).stem in {"bigbrick","newall10_seamless128"}}
bridge_pavement=[i for i in road_slots if i in bridge_images and ("pave" in Path(image_paths[i]).stem or i in asphalt_ids)]
pier_decks=BridgeDeck(mesh[np_array.isin(images,bridge_pavement)])
pavement_cover=PavementCover(mesh[np_array.isin(images,cover_ids)])

def median_contacts(roads,cx,cy):
    from shapely.geometry import Point
    records=bytearray(roads)
    for i,tri in enumerate(struct.iter_unpack('<9hH',roads)):
        if tri[9]!=5:continue
        x=cx*64+sum(tri[0:9:3])/24
        y=cy*64+sum(tri[1:9:3])/24
        z=sum(tri[2:9:3])/192
        matches=base_index.query(Point(x,y),predicate="dwithin",distance=.125)
        if any(abs(base_levels[k]-z)<.125 for k in matches):
            struct.pack_into('<H',records,20*i+18,1)
    return records

def exposed_backing(faces, vertices, backing, waterfront):
    # Drop a backing rectangle only when street geometry covers both triangles.
    points=list(struct.iter_unpack("<4h",vertices))
    # Keep the ground fill below waterfront lawns. Adjacent long grass faces
    # can leave a raster-width seam where they meet at different distances.
    cover_materials=(54,252) if waterfront else (54,59,252)
    polygons=[];grades=[]
    for a,b,c,*style in struct.iter_unpack("<3H8B",faces):
        if style[-2] not in cover_materials:continue
        tri=[points[i] for i in (a,b,c)]
        a,b,c=tri
        if (b[0]-a[0])*(c[1]-a[1])<=(b[1]-a[1])*(c[0]-a[0]):continue
        polygon=Polygon([p[:2] for p in tri])
        if polygon.area<1:continue
        polygons.append(polygon);grades.append((min(p[2] for p in tri),max(p[2] for p in tri)))
    if not polygons:return backing
    index=STRtree(polygons)
    keep=[]
    for i in range(0,len(backing),2):
        pair=backing[i:i+2]
        corners=[points[k] for face in pair for k in struct.unpack_from("<3H",face)]
        xs,ys,zs,_=zip(*corners)
        patch=box(min(xs),min(ys),max(xs),max(ys))
        matching=[polygons[k] for k in index.query(patch) if grades[k][0]>=max(zs) and grades[k][1]<=min(zs)+64]
        if not matching or not union_all(matching).covers(patch):keep.extend(pair)
    return keep

from neon import placed_neon
neon_cells=placed_neon(db,world,out,np_array.array([ox,oy,oz]))
assert set(neon_cells)<=set(keys)
buried_timber=buried_beach_faces()
print(f"Removed {len(buried_timber)} timber faces beneath placed sand",flush=True)
with (world/'city-material.raw').open('rb') as material_file, mmap.mmap(material_file.fileno(),0,access=mmap.ACCESS_READ) as materials,(out/"CITY.BIN").open('wb') as bank:
    for cell in keys:
        x,y=cell
        data=source[cell].read_bytes() if cell in source else struct.pack("<II",0,0)+struct.pack("<hhBB",-32768,-32768,0,0)*1024
        np,nf=struct.unpack_from('<II',data);end=8+6144+8*np
        pts=[p[:3] for p in struct.iter_unpack('<4h',data[6152:end])]
        faces=bytearray()
        atlas_path=world/'facades'/f'{x}_{y}.bin'
        atlas=atlas_path.read_bytes() if atlas_path.exists() else bytes(2080)+bytes([255])*(7*nf)
        if len(atlas)!=2080+7*nf:raise ValueError(cell)
        extra_points=[];fill_faces=[]
        def fill_point(u,v):
            i=min(31,u//2);j=min(31,v//2)
            lo,hi,mask,_=struct.unpack_from('<hhBB',data,8+6*(32*j+i))
            return lo
        # Pick a street-level backing surface from the placed COL. At a
        # building boundary the lowest sample may be basement and the highest
        # roof. Continue the adjacent road grade under the facade in that case.
        roads=(source[cell].with_suffix('.road').read_bytes() if cell in source else b'')+grass_roads[cell]
        roads=median_contacts(roads,x,y)
        road_points=[(t[0]/8,t[1]/8,t[2]) for t in struct.iter_unpack('<9hH',roads)]
        nearby={}
        def backing(u,v):
            if (u,v) in nearby:return nearby[u,v]
            low=fill_point(u,v)
            close=[z for x,y,z in road_points if (x-u)**2+(y-v)**2<=20**2]
            if close:
                street=round(statistics.median(close))
                if low==-32768 or abs(low-street)>64:low=street
            nearby[u,v]=low
            return low
        added={}
        merged=set()
        for j in range(8):
            for i in range(8):
                if (i,j) in merged:continue
                # Merge adjacent flat backing tiles. Retail street polygons above them
                # retain their original geometry and texture coordinates.
                size=1
                if i%2==0 and j%2==0:
                    # All backing material boundaries are already painted into
                    # one registered cell texture. Merge only coplanar patches.
                    z=[[backing((i+dx)*8,(j+dy)*8) for dx in range(3)] for dy in range(3)]
                    dzx=z[0][1]-z[0][0];dzy=z[1][0]-z[0][0]
                    if (max(abs(dzx),abs(dzy))*2<=48 and
                        all(z[v][u]!=-32768 and z[v][u]==z[0][0]+dzx*u+dzy*v
                            for v in range(3) for u in range(3))):
                        size=2
                        merged.update(((i+1,j),(i,j+1),(i+1,j+1)))
                uv0=[((i+dx*size)*8,(j+dy*size)*8) for dx,dy in ((0,0),(1,0),(0,1),(1,1))]
                heights=[backing(u,v) for u,v in uv0]
                if min(heights)==-32768 or max(heights)-min(heights)>96:continue
                ids=[]
                for (u,v),z in zip(uv0,heights):
                    key=(u*64,v*64,z-12)
                    if key not in added:
                        added[key]=np+len(extra_points);extra_points.append(struct.pack('<4h',*key,0))
                    ids.append(added[key])
                for corners in [(0,1,2),(2,1,3)]:
                    texuv=[min(63,q) for k in corners for q in uv0[k]]
                    fill_faces.append(struct.pack('<3H8B',*[ids[k] for k in corners],*texuv,250,127))
        originals=[i[0] for i in struct.iter_unpack('<I',source[cell].with_suffix('.src').read_bytes())] if nf else []
        assert len(originals)==nf
        wet_walls=set()
        coast=bytearray()
        visual_roads=bytearray()
        face_index=0
        for a,b,c,color in struct.iter_unpack('<4H',data[end:]):
            topface=bool(color&32768)
            uv=[((color>>(5*i))&31)*8 for i in range(3)]+[0]*3
            off=2080+7*face_index;face_index+=1
            image_id=struct.unpack_from("<I",materials,28*originals[face_index-1]+24)[0]
            if originals[face_index-1] in buried_timber or image_id in neon_backing or (image_id in submerged_images and max(pts[k][2] for k in (a,b,c)) < -270):continue
            if image_id in shoreline_images and min(pts[k][2] for k in (a,b,c))<sea_height:
                wet_walls.add((a,b,c))
            slot=atlas[off]
            if slot>=32 and slot-32 in road_slot_ids:
                material=coast_material.get(slot-32)
                tex=58 if mesh_kinds[originals[face_index-1]]==4 or material=='kbseawall_test' or image_id in dock_walls else 59 if material else 252
                deck=image_id in bridge_images or image_id in median_surface or originals[face_index-1] in supported_decks
                mountable=originals[face_index-1] in planted_bases
                if tex==252:
                    tri=[pts[k] for k in (a,b,c)]
                    lo_x=max(0,min(p[0] for p in tri)//128);hi_x=min(31,max(p[0] for p in tri)//128)
                    lo_y=max(0,min(p[1] for p in tri)//128);hi_y=min(31,max(p[1] for p in tri)//128)
                    # Bridge placements carry the preserved-geometry flag in
                    # the source mesh, even when they share a street texture.
                    if mesh_kinds[originals[face_index-1]]==1 and not material:
                        deck=True
                    if deck or any(fill_point(2*x,2*y)==-32768 for y in range(lo_y,hi_y+1) for x in range(lo_x,hi_x+1)):
                        ax,ay,az=tri[0]
                        bx,by,bz=(v-u for v,u in zip(tri[1],tri[0]))
                        cx,cy,cz=(v-u for v,u in zip(tri[2],tri[0]))
                        if bx*cy-by*cx>2*max(abs(by*cz-bz*cy),abs(bz*cx-bx*cz)):
                            values=[n for vx,vy,vz in tri for n in (round(vx/8),round(vy/8),vz)]
                            surface=263 if image_id in median_surface else (260 if deck else 258)+(image_id not in asphalt_ids)
                            visual_roads.extend(struct.pack('<9hH',*values,surface))
                if tex==59:
                    tri=[pts[k] for k in (a,b,c)]
                    ax,ay,az=tri[0]
                    bx,by,bz=(v-u for v,u in zip(tri[1],tri[0]))
                    cx,cy,cz=(v-u for v,u in zip(tri[2],tri[0]))
                    if abs(bx*cy-by*cx)>max(abs(by*cz-bz*cy),abs(bz*cx-bx*cz)):
                        values=[n for vx,vy,vz in tri for n in (round(vx/8),round(vy/8),vz)]
                        coast.extend(struct.pack('<9hH',*values,256 if material=='grass_128hv' else 257))
                if tex==58 and originals[face_index-1] in under_span:
                    faces.extend(struct.pack('<3H8B',a,b,c,*atlas[off+1:off+7],58,(slot-32)|128))
                    continue
                if (mountable or image_id in median_surface) and max(pts[k][2] for k in (a,b,c))-min(pts[k][2] for k in (a,b,c))>5:
                    if image_id in median_surface:
                        faces.extend(struct.pack('<3H8B',a,b,c,*median_colors[image_id],0,0,0,253,121))
                        continue
                    # A raised curb has a visible side between road and lawn.
                    faces.extend(struct.pack('<3H8B',a,b,c,*atlas[off+1:off+7],58,slot-32))
                    continue
                if mountable or (tex==59 and (originals[face_index-1] in under_span or originals[face_index-1] in verge_backing)):
                    faces.extend(struct.pack('<3H8B',a,b,c,*atlas[off+1:off+7],59,(slot-32)|128))
                    continue
                elif tex==252 and deck:tex=54
                elif image_id in median_base and topface:tex=59
                faces.extend(struct.pack('<3H8B',a,b,c,*atlas[off+1:off+7],tex,slot-32));continue
            if slot==254:continue
            floorface=topface and all(abs(pts[k][2]-backing(pts[k][0]//64,pts[k][1]//64))<90 for k in (a,b,c))
            alley_face=image_id in alley_concrete
            step=image_id in entrance_steps
            if step and not topface and 5<=max(pts[k][2] for k in (a,b,c))-min(pts[k][2] for k in (a,b,c))<=16:
                # Short risers need a different light value from horizontal treads.
                faces.extend(struct.pack('<3H8B',a,b,c,105,99,91,0,0,0,253,123))
                continue
            if image_id in bridge_masonry or step or alley_face:floorface=False
            elif covered[originals[face_index-1]] and not floorface:continue
            # The bridge underside is a closed, downward-facing surface.
            # Its long triangles can cross the deck in a centroid-sorted OT.
            underside=False
            if mesh_kinds[originals[face_index-1]]==1 and not floorface:
                pa,pb,pc=(pts[k] for k in (a,b,c))
                ux,uy,uz=(v-u for v,u in zip(pb,pa))
                vx,vy,vz=(v-u for v,u in zip(pc,pa))
                underside=ux*vy-uy*vx < -max(abs(uy*vz-uz*vy),abs(uz*vx-ux*vz))
            if image_id in seawall_images or image_id in bridge_masonry:
                underside=True  # Authored seaward face, hidden from the landward side.
            # Long pier shafts cross the deck elevation. Draw them behind
            # the pavement when the camera looks down from deck height.
            shaft=originals[face_index-1] in under_span
            if alley_face:
                # Keep the driveable cap local. The vertical foundation extends
                # below street grade and must sort behind it when seen from above.
                shaft=not topface
            if step:underside=True
            if shaft:floorface=False
            if image_id in pier_materials:
                xyz=np_array.array([pts[k] for k in (a,b,c)],dtype=float)
                if np_array.ptp(xyz[:,2])>2*64:
                    world_points=xyz/64+[cell[0]*64,cell[1]*64,0]
                    split=pier_decks.partition(world_points)
                    if split:
                        source_uv=np_array.frombuffer(atlas[off+1:off+7],dtype="u1").reshape(3,2)
                        for weights,buried in split:
                            ids=[]
                            for point in np_array.rint(weights@xyz).astype(int):
                                key=tuple(point)
                                if key not in added:
                                    added[key]=np+len(extra_points)
                                    extra_points.append(struct.pack('<4h',*key,0))
                                ids.append(added[key])
                            if len(set(ids))!=3:continue
                            if (a,b,c) in wet_walls:wet_walls.add(tuple(ids))
                            if slot<16:
                                texcoords=np_array.rint(weights@source_uv).astype(int).ravel()
                                faces.extend(struct.pack('<3H8B',*ids,*texcoords,251,slot+32*underside+64*buried))
                            else:
                                faces.extend(struct.pack('<3H8B',*ids,*uv,253,122 if buried else 123 if underside else 0))
                        continue
            if slot<16:
                faces.extend(struct.pack('<3H8B',a,b,c,*atlas[off+1:off+7],251,slot+16*floorface+32*underside+64*shaft))
            else:
                faces.extend(struct.pack('<3H8B',a,b,c,*uv,253,126 if floorface else 122 if shaft else 123 if underside else 0))
        ns=bycell[cell];network=bytearray()
        for n in ns:
            px,py,pz,kind=nodes[n];targets=[node_id[t] for t in adj[n]]
            # Low two bits identify the route, upper six store median width in half metres.
            kind |= round(2*median_width[n])<<2
            network.extend(struct.pack('<3hBB'+'I'*maxlinks,round((px-x*64)*64),round((py-y*64)*64),round(pz*64),kind,len(targets),*targets,*([0]*(maxlinks-len(targets)))))
        scale=top.width/4500
        left=(ox+x*64+2680)*scale;bottom=(2140-(oy+y*64))*scale
        image=top.transform((64,64),Image.Transform.AFFINE,(scale,0,left,0,-scale,bottom),Image.Resampling.BILINEAR).quantize(16)
        palette=(image.getpalette()+[0]*48)[:48];clut=[]
        for j in range(0,48,3):
            r,g,b=palette[j:j+3];clut.append(((r>>3)|(g>>3)<<5|(b>>3)<<10) or 32768)
        tex=image.tobytes()
        # Index only occupied metre squares. Each mask holds sixteen quarter-metre samples.
        wall_data=source[cell].with_suffix('.wall').read_bytes() if cell in source else b''
        masks=dict(struct.iter_unpack('<HH',wall_data))
        floors=bytearray(data[8:6152])
        groups=[];samples=[]
        for tile in range(1024):
            if tile%16==0:groups.append(len(samples))
            lo,hi,bits,pad=struct.unpack_from('<hhBB',floors,6*tile)
            if lo==hi:pad&=15
            floors[6*tile+4]=len(samples)-groups[-1]
            floors[6*tile+5]=pad
            for bit in range(8):
                if pad&(1<<bit):samples.append(masks[tile*8+bit])
        wall_index=struct.pack('<65H',*groups,len(samples))+struct.pack('<%dH'%len(samples),*samples)
        vertices=data[6152:end]+b''.join(extra_points)
        # Only render records enter the planar reducer. COL triangles, route
        # nodes, bridge support and quarter-metre wall masks keep their indices.
        records=list(struct.iter_unpack('<3H8B',faces))
        street=[i for i,f in enumerate(records) if f[9] in (54,252)]
        if street:
            original=[list(records[i]) for i in street]
            reduced=simplify("road",pts,original,resident=False)
            road_before+=len(street)
            road_after+=len(reduced)
            changed_cells+=len(reduced)!=len(street)
            if len(reduced)!=len(street):
                for j,i in enumerate(street):records[i]=reduced.get(j)
                faces=bytearray().join(struct.pack('<3H8B',*f) for f in records if f)
        if wet_walls:
            # PS1 water is opaque. Clip retaining walls at the actual waterline
            # before depth sorting so submerged triangles cannot cover the river.
            trimmed=bytearray()
            water_vertices={}
            for face in struct.iter_unpack('<3H8B',faces):
                ids=face[:3]
                if ids not in wet_walls:
                    trimmed.extend(struct.pack('<3H8B',*face));continue
                corners=[(k,struct.unpack_from('<3h',vertices,k*8),face[3+2*j:5+2*j]) for j,k in enumerate(ids)]
                polygon=[]
                for j,(k,b,uv) in enumerate(corners):
                    _,a,old_uv=corners[j-1]
                    if (a[2]<sea_height)!=(b[2]<sea_height):
                        t=(sea_height-a[2])/(b[2]-a[2])
                        xyz=(round(a[0]+t*(b[0]-a[0])),round(a[1]+t*(b[1]-a[1])),sea_height)
                        if xyz not in water_vertices:
                            water_vertices[xyz]=np+len(extra_points)
                            extra_points.append(struct.pack('<4h',*xyz,0))
                        polygon.append((water_vertices[xyz],tuple(round(u+t*(v-u)) for u,v in zip(old_uv,uv))))
                    if b[2]>=sea_height:polygon.append((k,uv))
                for j in range(2,len(polygon)):
                    tri=(polygon[0],polygon[j-1],polygon[j])
                    coords=face[3:9] if face[9]==253 else tuple(c for _,uv in tri for c in uv)
                    trimmed.extend(struct.pack('<3H8B',*(k for k,_ in tri),*coords,*face[9:]))
            faces=trimmed
            vertices=data[6152:end]+b''.join(extra_points)
        faces.extend(b''.join(exposed_backing(faces,vertices,fill_faces,bool(wet_walls))))
        faces,vertices=pavement_cover.split(faces,vertices,cell,concrete_slots)
        faces,vertices=anchor_road_edges(faces,vertices,edge_materials)
        # Optional curb splits must fit a small cell. Growing dense cells
        # also grows the shared geometry pool in the console's 2 MiB RAM.
        if len(faces)<512*14:
            pinned,points=anchor_road_edges(faces,vertices,concrete_edges,
                                          select=lambda tri:at_alley(tri,cell))
            if len(pinned)<=512*14:
                faces,vertices=pinned,points
        faces=group_faces(faces,list(struct.iter_unpack("<4h",vertices)))
        neon_start=0
        if cell in neon_cells:
            neon_start=1+len(faces)//14
            neon_faces=bytearray()
            neon_vertices=bytearray()
            neon_ids={}
            for triangle,uv,style in neon_cells[cell]:
                ids=[]
                for xyz in triangle:
                    key=tuple(xyz)
                    if key not in neon_ids:
                        neon_ids[key]=(len(vertices)+len(neon_vertices))//8
                        neon_vertices.extend(struct.pack('<4h',*xyz,0))
                    ids.append(neon_ids[key])
                neon_faces.extend(struct.pack('<3H8B',*ids,*uv,45,style))
            vertices+=neon_vertices
            faces.extend(group_faces(neon_faces,list(struct.iter_unpack("<4h",vertices))))
        remap={}
        for offset in range(0,len(faces),14):
            ids=struct.unpack_from('<3H',faces,offset)
            struct.pack_into('<3H',faces,offset,*(remap.setdefault(k,len(remap)) for k in ids))
        removed_points+=len(vertices)//8-len(remap)
        vertices=b''.join(vertices[8*k:8*k+8] for k in remap)
        packed=(struct.pack('<4I',len(remap),len(faces)//14,len(ns),cell_id(cell)|(neon_start<<16))+struct.pack('<16H',*clut)+bytes(a|(b<<4) for a,b in zip(tex[::2],tex[1::2]))+floors+vertices+faces)
        packed+=bytes(-len(packed)%4)+network+atlas[:2080]
        physical=roads+pedestrian_support[cell]
        road=physical+visual_roads+courtyard_support[cell]+coast
        bins=[[] for _ in range(64)]
        for i,tri in enumerate(struct.iter_unpack('<9hH',road)):
            xs=[max(0,min(7,v//64)) for v in tri[0:9:3]]
            ys=[max(0,min(7,v//64)) for v in tri[1:9:3]]
            for by in range(min(ys),max(ys)+1):
                for bx in range(min(xs),max(xs)+1):
                    bins[by*8+bx].append(i)
        offsets=[0];coastal=[];indices=[]
        for bucket in bins:
            coastal.append(len(indices)+sum(i<len(physical)//20 for i in bucket))
            indices.extend(bucket);offsets.append(len(indices))
        packed+=struct.pack('<I',len(road)//20)+road+struct.pack('<129H',*offsets,*coastal)+struct.pack('<%dH'%len(indices),*indices)+wall_index
        # Reserve the bounds, LOD counts and camera heights for every cell,
        # including dense cells that would otherwise rebuild them while driving.
        groups=(len(faces)//14+23)//24
        sectors=(len(packed)+groups*17+128+2047)//2048
        sector=bank.tell()//2048
        bank.write(packed)
        bank.write(bytes(sectors*2048-len(packed)))
        index[cell_id(cell)]=(sector,sectors);largest=max(largest,sectors)
from land_height import write_land
write_land(out/'city_land.h', source, (xmin,xmax,ymin,ymax), mesh[np_array.isin(images,list(asphalt_ids))])
with (out/'city_index.h').open('w') as f:
    for name,v in [('XMIN',xmin),('YMIN',ymin),('W',w),('H',h),('SECTORS',largest),('LINKS',maxlinks)]:
        print(f'#define CITY_{name} ({v})',file=f)
    capacities=[0]*9
    for x,y in keys:
        slot=x%3+3*(y%3)
        capacities[slot]=max(capacities[slot],index[cell_id((x,y))][1])
    offsets=[0]
    for capacity in capacities:offsets.append(offsets[-1]+capacity)
    print('#define CITY_POOL_SECTORS',offsets[-1],file=f)
    print('static const unsigned short city_slot_sectors[]={'+','.join(map(str,offsets))+'};',file=f)
    print('static const struct CityEntry city_index[]={',file=f)
    for off,n in index:print('{%d,%d},'%(off,n),file=f)
    print('};',file=f)
(out/'PATHS.IPL').write_bytes(db.execute("select data from sources where lower(path) like '%/paths.ipl'").fetchone()[0])
print('Street render triangles:',road_before,'->',road_after,'in',changed_cells,'changed cells')
print('Unused render vertices removed:',removed_points)
print(len(keys),'cells, sectors per slot',largest,'nodes',Counter(a[3] for a in nodes),'edges',len(edges),'joined boundaries',matched,'max degree',maxlinks)
# Seed the travel menu on a connected retail road with four supported wheels.
districts=[("OCEAN DRIVE",245,-1304),("DOWNTOWN",-560,1050),("AIRPORT",-1330,-880),
           ("VICE POINT",440,580),("LITTLE HAVANA",-1070,-425),("STARFISH ISLAND",-380,-545),
           ("VICEPORT",-840,-1190),("WASHINGTON BEACH",170,-760)]
with (out/'destinations.h').open('w') as f:
    print('static const struct Destination destinations[]={',file=f)
    for label,wx,wy in districts:
        found=False
        for n in sorted((i for i,p in enumerate(nodes) if p[3]==1 and adj[i]),key=lambda i:(nodes[i][0]+ox-wx)**2+(nodes[i][1]+oy-wy)**2):
            x,y,z,_=nodes[n];neighbor=max(adj[n],key=lambda k:(nodes[k][0]-x)**2+(nodes[k][1]-y)**2)
            nx,ny,nz,_=nodes[neighbor];dx,dy=nx-x,ny-y;length=math.hypot(dx,dy)
            if length<8:continue
            ux,uy=dx/length,dy/length
            for distance in (0,4,8):
                px=x+distance*ux;py=y+distance*uy
                ground=[]
                for up,side in [(2,1),(2,-1),(-2,1),(-2,-1),(5,0),(8,0)]:
                    sx=px+up*ux+side*uy;sy=py+up*uy-side*ux
                    cell=(math.floor(sx/64),math.floor(sy/64));path=source.get(cell)
                    if not path:break
                    d=path.read_bytes();idx=(int(sy//2)%32)*32+int(sx//2)%32
                    lo,hi,blocked,_=struct.unpack_from('<hhBB',d,8+6*idx)
                    if lo==-32768 or abs(lo/64-z)>2 or blocked&1:break
                    ground.append(lo)
                if len(ground)==6:found=True;break
            if found:break
        if not found:raise ValueError(label)
        xx,yy,hh=round(px*64),round(py*64),round(math.atan2(dx,dy)*4096/math.tau)&4095
        if label=="OCEAN DRIVE":xx,yy,hh=28*64,-28*64,135
        print('{"%s",%d,%d,%d,%d},'%(label,xx,yy,hh,ground[0]),file=f)
    print('};',file=f)
