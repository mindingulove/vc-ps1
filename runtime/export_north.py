"""Build a bounded CD chunk from the placed retail roads and three Ocean Drive storefronts."""
import math
import json
import sqlite3
import struct
import sys
from pathlib import Path

import bmesh
import bpy
from mathutils import Matrix, Vector
from mathutils.bvhtree import BVHTree

root = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(root / "runtime"))
sys.path.insert(0, str(root))
from world.road_edges import anchor_road_edges, FACE, POINT, PARKING_ROAD, PARKING_BANDS, PARKING_PAINT
from planar import dissolved_copy
from retail_collision import models, polygons

out = root / "build/disc"
db = sqlite3.connect(root / "build/world/vice-city.db")
origin = Vector(db.execute("select x,y,z from placements where model='od_clevelander_dy'").fetchone())
origin.z = 9.697433472
roads = ["oceanrda05_dy", "oceanrda04_dy"]
buildings = ["od_newscafe_dy", "xod_starlite_dy", "xod_tides_dy"]
surround = ["od_alleys2_01_dy", "odhighsandgrs1"]
wanted = roads + buildings + surround
shore = "odhighsandgrs1"
next_shore = "miamiland_kb04"
objects = {o.data.name:o for o in bpy.data.objects if o.type=="MESH" and o.data.name in [*wanted, next_shore]}
cols = models(root)
road_trees = []
walls = []
tiles = []
groups = []
grass_texture = None
world = root / "build/world"
images = json.loads((world / "city-images.json").read_text())
road_styles = {}
for line in (world / "road-ids.txt").read_text().splitlines():
    image, slot = map(int, line.split())
    road_styles[Path(images[image]).stem] = slot
road_bindings = {}
for name in wanted:
    obj = objects[name]
    if name in buildings:
        # One retail mesh can be instanced on several different blocks.
        target = Vector(db.execute(
            "select x,y,z from placements where model=? order by "
            "(x-?)*(x-?)+(y-?)*(y-?) limit 1",
            (name,origin.x,origin.x,origin.y,origin.y)).fetchone())
        instances = [o for o in bpy.data.objects if o.type=="MESH" and o.data==obj.data]
        obj = min(instances,key=lambda o:(o.matrix_world.translation-target).length_squared)
        assert (obj.matrix_world.translation-target).length < 0.1, name
    transform = Matrix.Translation(-origin) @ obj.matrix_world
    if name not in surround:
        verts, polys = polygons(cols[name], transform)
        tree = BVHTree.FromPolygons(verts, polys, all_triangles=True)
    if name in roads:
        road_trees.append((tree, cols[name]))
    elif name in buildings:
        walls.append(tree)
    bm = bmesh.new()
    bm.from_mesh(obj.data)
    bm.transform(transform)
    if name == shore:
        # The shoreline changes placement halfway along this road. The resident
        # corridor replaces both streamed cells, so include both sides of the join.
        neighbour = objects[next_shore]
        patch = neighbour.data.copy()
        patch.transform(Matrix.Translation(-origin) @ neighbour.matrix_world)
        slots = [obj.data.materials.find(material.name) for material in patch.materials]
        assert min(slots) >= 0, (next_shore, slots)
        for polygon in patch.polygons:
            polygon.material_index = slots[polygon.material_index]
        bm.from_mesh(patch)
        bpy.data.meshes.remove(patch)
    if name in surround:
        bmesh.ops.delete(bm,geom=[f for f in bm.faces if min(v.co.z for v in f.verts)>1.5 or max(v.co.z for v in f.verts)>4],context="FACES")
    if name in roads+surround:
        east = 128 if name == shore else 110 if name in surround else 86
        for axis, limit, sign in [(0,(-18 if name in surround else 12),1),(0,east,-1),(1,44,1),(1,135,-1)]:
            point=Vector((0,0,0));point[axis]=limit
            normal=Vector((0,0,0));normal[axis]=sign
            bmesh.ops.bisect_plane(bm,geom=list(bm.verts)+list(bm.edges)+list(bm.faces),
                plane_co=point,plane_no=normal,dist=.0001,clear_inner=True)
    mesh = bpy.data.meshes.new("Chunk geometry")
    bm.to_mesh(mesh);bm.free()
    for m in obj.data.materials:mesh.materials.append(m)
    if name in buildings or name == shore:
        mesh = dissolved_copy(mesh)
    mesh.calc_loop_triangles()
    uv=mesh.uv_layers.active
    mats={}
    for t in mesh.loop_triangles:mats[t.material_index]=mats.get(t.material_index,0)+t.area
    # Each group has one page with sixteen repeating 16x16 material tiles.
    atlas=bytearray(8192)
    palette={}
    stripe_rows={}
    for slot in sorted(mats,key=mats.get,reverse=True)[:16]:
        tile=len(palette);palette[slot]=tile
        m=mesh.materials[slot]
        node=next((n for n in m.node_tree.nodes if n.type=="TEX_IMAGE" and n.image),None) if m.node_tree else None
        img=node.image if node else None
        material=m.name.split(".")[0]
        if name in roads and material == PARKING_ROAD and material in road_styles:
            texture = 128 + 16*len(groups) + tile
            road_bindings[texture] = road_styles[material]
            # Pin the yellow centre line at the texture seam as well as both
            # edges of the white parking stripe.
            stripe_rows[texture] = PARKING_BANDS
        if name=="odhighsandgrs1" and material=="grass_128hv":
            grass_texture=128+16*len(groups)+tile
        pixels=img.pixels[:] if img else None
        for y in range(16):
            for x in range(16):
                if img:
                    w,h=img.size;i=4*((h-1-y*h//16)*w+x*w//16)
                    rgb=pixels[i:i+3]
                else:rgb=m.diffuse_color[:3]
                r,g,b=[round(min(1,max(0,v))**(1/2.2)*31) for v in rgb]
                pos=2*((tile//4*16+y)*64+tile%4*16+x)
                struct.pack_into("<H",atlas,pos,(r | g<<5 | b<<10) or 0x8000)
    vertices={};faces=[]
    def add(points,coords,mat):
        edges=[(points[i]-points[(i+1)%3]).length for i in range(3)]
        texture = 128 + 16*len(groups) + palette.get(mat,0)
        size = 64 if texture in stripe_rows else 16
        if name in roads and ((texture not in stripe_rows and max(edges)>12) or any(
                (max(v[i] for v in coords)-min(v[i] for v in coords))*size>190 for i in (0,1))):
            a=edges.index(max(edges));b=(a+1)%3;c=(a+2)%3
            mid=(points[a]+points[b])/2;u=(coords[a]+coords[b])/2
            add([points[a],mid,points[c]],[coords[a],u,coords[c]],mat)
            add([mid,points[b],points[c]],[u,coords[b],coords[c]],mat)
            return
        ids=[vertices.setdefault(tuple(round(v*64) for v in p),len(vertices)) for p in points]
        if len(set(ids))<3:return
        shifted=[]
        for axis in range(2):
            vals=[round(v[axis]*size)*(1 if axis==0 else -1) for v in coords]
            base=min(vals)//size*size
            shifted.append([(v-base)%256 for v in vals])
        normal=(points[1]-points[0]).cross(points[2]-points[0]).normalized()
        shade=round(100+22*normal.dot(Vector((.35,-.5,.8))))
        faces.append(struct.pack("<3H8B",*ids,*sum(([a,b] for a,b in zip(*shifted)),[]),
                                 128+16*len(groups)+palette.get(mat,0),shade))
    for t in mesh.loop_triangles:
        add([mesh.vertices[i].co.copy() for i in t.vertices],
            [uv.data[i].uv.copy() for i in t.loops],t.material_index)
    if stripe_rows:
        packed_points = b"".join(POINT.pack(*p,0) for p in vertices)
        packed_faces, packed_points = anchor_road_edges(b"".join(faces),packed_points,{},texture_rows=stripe_rows,
                                                       paint_rows={tex: PARKING_PAINT for tex in stripe_rows})
        vertices = {p[:3]:i for i,p in enumerate(POINT.iter_unpack(packed_points))}
        faces = [FACE.pack(*f) for f in FACE.iter_unpack(packed_faces)]
    groups.append((vertices,faces));tiles.append(atlas)
    print(name,len(vertices),len(faces),flush=True)

# Half-metre floor samples and facade blocking within the playable corridor.
grid=bytearray()
for j in range(180):
    for i in range(144):
        x,y=12+(i+.5)/2,45+(j+.5)/2
        start=Vector((x,y,2))
        samples=[]
        for tree,col in road_trees:
            pt,_,face,_=tree.ray_cast(start,Vector((0,0,-1)),4)
            if pt is not None:
                samples.append((pt.z,1 if col.mesh_faces[face].surface.material==1 else 2))
        height,kind=max(samples,default=(0,0))
        if kind:
            for wall in walls:
                if wall.find_nearest(Vector((x,y,height+.85)),1.15)[0] is not None:
                    kind=3;break
        grid.extend(struct.pack("<bB",max(-128,min(127,round(height*64))),kind))
# Keep random-access collision with one shared copy of each identical 4x4 patch.
patches={};indices=bytearray()
for row in range(0,180,4):
    for col in range(0,144,4):
        patch=b''.join(grid[((row+k)*144+col)*2:((row+k)*144+col+4)*2] for k in range(4))
        indices.append(patches.setdefault(patch,len(patches)))
grid=indices+b''.join(patches)
data=bytearray(b'ODN3'+grid+b''.join(tiles))
# Small spatial batches let the PS1 reject a whole off-screen façade at once.
from collections import defaultdict
batches=[]
for group,(verts,faces) in enumerate(groups):
    coords=list(verts);cells=defaultdict(list)
    for face in faces:
        points=[coords[j] for j in struct.unpack_from("<3H",face)]
        cell=tuple(sum(p[k] for p in points)//(3*18*64) for k in (0,1))
        cells[cell].append(face)
    for subset in cells.values():
        indices={};local=[]
        for face in subset:
            ids=[indices.setdefault(j,len(indices)) for j in struct.unpack_from("<3H",face)]
            local.append(struct.pack("<3H",*ids)+face[6:])
        points=[coords[j] for j in indices]
        bounds=[min(p[k] for p in points) for k in (0,1)]+[max(p[k] for p in points) for k in (0,1)]
        data.extend(struct.pack("<II",len(points),len(local)))
        for p in points:data.extend(struct.pack("<4h",*p,0))
        data.extend(b''.join(local));data.extend(bytes(-len(data)%4))
        batches.append((group,*bounds,len(points)))
(out/"NORTH.BIN").write_bytes(data)
(out/"north-road-bindings.txt").write_text("".join(f"{tex} {slot}\n" for tex,slot in sorted(road_bindings.items())))
with (out/"north_limits.h").open("w") as hdr:
    print("#pragma once",file=hdr)
    assert grass_texture is not None
    print(f"enum {{ NORTH_GRASS={grass_texture} }};",file=hdr)
    print(f"#define NORTH_GRID_SIZE {len(grid)}\n#define NORTH_SIZE {len(data)}\n#define NORTH_MAX_POINTS {max(b[-1] for b in batches)}\n#define NORTH_FACES {sum(len(f) for v,f in groups)}",file=hdr)
    print("static const short north_bounds[][5]={",file=hdr)
    for b in batches:print("{%d,%d,%d,%d,%d},"%b[:5],file=hdr)
    print("};",file=hdr)
