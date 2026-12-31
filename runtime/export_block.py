"""Export the approved meshes and retail placements into fixed-point level data."""
from pathlib import Path
import json, math, struct
import bpy
from mathutils import Matrix, Quaternion, Vector

root = Path(__file__).resolve().parents[1]
assets = root / "build/ocean-drive"
out = root / "build/disc/block.h"
import sys
sys.path.insert(0,str(root/"runtime"))
sys.path.insert(0,str(root))
from world.road_edges import anchor_road_edges, FACE, POINT, PARKING_ROAD, PARKING_BANDS, PARKING_PAINT
from retail_path import retail_dir
import retail_collision as collision
from mathutils.bvhtree import BVHTree
cols=collision.models(root)
placements = {}
for line in next((retail_dir(root)/"data").rglob("oceandrv.ipl")).read_text().splitlines():
    row = [field.strip() for field in line.split(",")]
    if len(row) == 13:
        placements.setdefault(row[1], []).append([float(v) for v in row[3:]])
origin = Vector(placements["od_clevelander_dy"][0][:3])
origin.z = 9.697433472


def matrix(row):
    x,y,z,sx,sy,sz,qx,qy,qz,qw = row
    return Matrix.LocRotScale(Vector((x,y,z))-origin,
                              Quaternion((qw,-qx,-qy,-qz)),Vector((sx,sy,sz)))


def objects(path):
    with bpy.data.libraries.load(str(assets / path)) as (available, loaded):
        loaded.objects = available.objects
    for obj in loaded.objects:
        if obj:
            bpy.context.scene.collection.objects.link(obj)
    bpy.context.view_layer.update()
    return [o for o in loaded.objects if o and o.type == "MESH" and not o.hide_render]


textures = {}
chunks = []
wheels = []
light = Vector((0.35,-0.5,0.8)).normalized()


def infernus_cabin(obj, mesh, matrix):
    # The retail detail atlas includes upholstery, lamps, exhausts and the
    # underbody. Classify connected islands in car space before vertex welding.
    part = obj.name.split(".")[0]
    if part not in {"chassis_hi", "door_lf_hi_ok", "door_rf_hi_ok"}:
        return set()
    xyz = [tuple(round(c*64) for c in matrix @ v.co) for v in mesh.vertices]
    at_vertex = {}
    candidates = set()
    cabin = set()
    for tri in mesh.loop_triangles:
        material = mesh.materials[tri.material_index].name
        points = [xyz[i] for i in tri.vertices]
        if part == "chassis_hi" and all(abs(x)<=8 and 37<=y<=40 and 32<=z<=39 for x,y,z in points):
            cabin.add(tri.index)  # Cabin mirror and mount
        if material.split(".")[0] != "infernus868bit128":
            continue
        if part.startswith("door_"):
            cabin.add(tri.index)  # Inner door card uses the detail atlas.
            continue
        candidates.add(tri.index)
        for v in points:
            at_vertex.setdefault(v, []).append(tri.index)

    while candidates:
        island = []
        pending = [candidates.pop()]
        while pending:
            i = pending.pop()
            island.append(i)
            for v in mesh.loop_triangles[i].vertices:
                for neighbor in at_vertex[xyz[v]]:
                    if neighbor in candidates:
                        candidates.remove(neighbor)
                        pending.append(neighbor)
        # Complete islands inside the retail passenger tub: seats, headliner,
        # dashboard, steering wheel, floor and inner trim.
        if all(abs(x)<=70 and -104<=y<=112 and -24<=z<=40
               for i in island for x,y,z in (xyz[v] for v in mesh.loop_triangles[i].vertices)):
            cabin.update(island)
    return cabin


def emit_chunk(name, meshes, transform, ground=False):
    vertices, faces = {}, []
    striped = {}
    def triangle(points, coords, tex, shade):
        if ground:
            edges = [(points[(i+1)%3]-points[i]).length for i in range(3)]
            if (tex not in striped and max(edges)>8) or (tex in striped and any(
                    (max(v[i] for v in coords)-min(v[i] for v in coords))*64>190 for i in (0,1))):
                a=edges.index(max(edges)); b=(a+1)%3; c=(a+2)%3
                mid=(points[a]+points[b])/2; uv=(coords[a]+coords[b])/2
                triangle([points[a],mid,points[c]], [coords[a],uv,coords[c]],tex,shade)
                triangle([mid,points[b],points[c]], [uv,coords[b],coords[c]],tex,shade)
                return
        ids=[]; uv=[]
        u_min=math.floor(min(t.x for t in coords)+0.00001)*64
        v_min=math.floor(min(1-t.y for t in coords)+0.00001)*64
        for p,t in zip(points,coords):
            xyz=tuple(round(v*64) for v in p)
            key=(xyz,body) if name=="car" else (xyz,True)
            index=vertices.setdefault(key,len(vertices))
            ids.append(index)
            uv.extend(((round(t.x*64)-u_min)%256, (round((1-t.y)*64)-v_min)%256))
        if len(set(ids))==3:
            faces.append((ids,uv,tex,shade))
    for obj in sorted(meshes,key=lambda o:(o.name.startswith("rim_"),o.name)):
        first_vertex=len(vertices)
        body=not obj.name.startswith("rim_")
        mesh=obj.data; mesh.calc_loop_triangles()
        mat=transform @ obj.matrix_world
        cabin = infernus_cabin(obj, mesh, mat) if name == "car" else set()
        for tri in mesh.loop_triangles:
            material=mesh.materials[tri.material_index] if mesh.materials else None
            img=next((n.image for n in material.node_tree.nodes if n.type=="TEX_IMAGE" and n.image),None) if material else None
            key=img.filepath.split("/")[-1].lower() if img else "solid"
            if key not in textures:
                textures[key]=(len(textures),img)
            if ground and Path(key).stem == PARKING_ROAD:
                striped[textures[key][0]] = PARKING_BANDS
            if tri.index in cabin:
                continue
            pts=[mat @ mesh.vertices[i].co for i in tri.vertices]
            if ground and (min(p.y for p in pts)>54 or max(p.y for p in pts)<-47):continue
            normal=(pts[1]-pts[0]).cross(pts[2]-pts[0]).normalized()
            shade=round(72+50*max(-0.8,normal.dot(light)))
            if img is None and material:
                shade=round(shade * max(0.055, max(material.diffuse_color[:3])))
            uv=[mesh.uv_layers.active.data[i].uv.copy() for i in tri.loops] if mesh.uv_layers.active else [Vector((0,0))]*3
            triangle(pts,uv,textures[key][0],shade)
        if name=="car" and obj.name.split(".")[0]=="chassis_hi":
            # Opaque passenger tub under the glazing. The inward-facing walls
            # cover oblique views through a damaged window. It deforms with
            # the body and adds no seats, dashboard or window geometry.
            # Taper the floor inward to keep the backing inside the door skins.
            lower=[Vector((x/64,y/64,-12/64)) for x,y in
                   [(-48,-77),(48,-77),(48,82),(-48,82)]]
            upper=[Vector((x/64,y/64,13/64)) for x,y in
                   [(-59,-103),(59,-103),(61,109),(-61,109)]]
            solid=textures["solid"][0]
            def lining(a,b,c,grey):
                # A constant (1,1) texel marks the lining on the solid white tile.
                triangle([a,b,c],[Vector((1/64,63/64))]*3,solid,grey)
            for i in (1,2):
                lining(lower[0],lower[i],lower[i+1],23)
            for i in range(4):
                j=(i+1)%4
                lining(lower[i],upper[i],upper[j],30)
                lining(lower[i],upper[j],lower[j],30)
        if name=="car" and not body:
            anchor=obj.parent.matrix_world.translation
            wheels.append((*[round(v*64) for v in anchor],first_vertex,len(vertices)-first_vertex))
    if ground:
        world = root/"build/world"
        images = json.loads((world/"city-images.json").read_text())
        road_slots = {Path(images[i]).stem: slot for i,slot in
                     (map(int,line.split()) for line in (world/"road-ids.txt").read_text().splitlines())}
        (out.parent/"block-road-bindings.txt").write_text("".join(f"{tex} {road_slots[PARKING_ROAD]}\n" for tex in striped))
        packed, points = anchor_road_edges(
            b"".join(FACE.pack(*ids,*uv,tex,shade) for ids,uv,tex,shade in faces),
            b"".join(POINT.pack(*xyz,0) for xyz,_ in vertices), {}, texture_rows=striped,
            paint_rows={tex:PARKING_PAINT for tex in striped})
        vertices = {(p[:3], True):i for i,p in enumerate(POINT.iter_unpack(points))}
        faces = [(f[:3],f[3:9],f[9],f[10]) for f in FACE.iter_unpack(packed)]
    chunks.append((name,vertices,faces))


road=objects("road.blend")
emit_chunk("road",road,matrix(placements["oceanrda05_dy"][0]),True)
emit_chunk("hotel",objects("od_clevelander_dy-planar.blend"),matrix(placements["od_clevelander_dy"][0]))
palm=objects("palm.blend")
hotel_col=collision.polygons(cols["od_clevelander_dy"],matrix(placements["od_clevelander_dy"][0]))
solids=[(1,*hotel_col)]
palm_index=0
for entry in placements["veg_palmkb5"]:
    if abs(entry[1]-origin.y)<52 and abs(entry[0]-origin.x)<60:
        emit_chunk(f"palm{palm_index}",palm,matrix(entry))
        solids.append((3+palm_index,*collision.polygons(cols["veg_palmkb5"],matrix(entry))))
        palm_index+=1
emit_chunk("car",objects("infernus-assembled.blend"),Matrix.Identity(4))
# Sample retail road and hotel support surfaces in placed world coordinates.
road_col=cols["oceanrda05_dy"]
points,polys=collision.polygons(road_col,matrix(placements["oceanrda05_dy"][0]))
road_tree=BVHTree.FromPolygons(points,polys,all_triangles=True)
hotel_tree=BVHTree.FromPolygons(*hotel_col,all_triangles=True)
collision.export(out.parent/"world_col_data.h",cols["infernus"],solids)
grid_x,grid_y=8,-44
grid_w,grid_h=208,372
with (out.parent/"contact.h").open("w") as table:
    table.write(f"#define GRID_X {grid_x*64}\n#define GRID_Y ({grid_y*64})\n#define GRID_W {grid_w}\n#define GRID_H {grid_h}\n")
    table.write("static const struct Surface terrain[GRID_H][GRID_W] = {\n")
    for j in range(grid_h):
        row=[]
        for i in range(grid_w):
            x,y=grid_x+(i+0.5)/4,grid_y+(j+0.5)/4
            pt,_,face,_=road_tree.ray_cast(Vector((x,y,5)),Vector((0,0,-1)))
            kind=1 if face is not None and road_col.mesh_faces[face].surface.material==1 else 2
            hp,hn,_,_=hotel_tree.ray_cast(Vector((x,y,1.2)),Vector((0,0,-1)),2.0)
            if hp is not None and abs(hn.z)>.7 and (pt is None or hp.z>pt.z):
                pt=hp;kind=2
            if pt is not None:
                height=round(pt.z*64)
                assert -128<=height<=127
                row.append(f"{{{height},{kind}}}")
            else:row.append("{0,0}")
        table.write("{"+",".join(row)+"},\n")
    table.write("};\nstatic const struct Wheel wheels[] = {\n")
    assert len(wheels)==4
    for wheel in wheels:table.write("{%d,%d,%d,%d,%d},\n"%wheel)
    table.write("};\n")
with out.open("w") as f:
    tile_data=bytearray()
    f.write(f"#define BLOCK_TILE_COUNT {len(textures)}\n")
    f.write(f"#define CAR_SOLID_TILE {textures['solid'][0]}\n")
    for idx,img in textures.values():
        colors=[]
        if img:
            w,h=img.size; rgba=img.pixels[:]
        for y in range(64):
            for x in range(64):
                if img:
                    i=((h-1-y*h//64)*w+x*w//64)*4
                    rgb=[round(min(1,max(0,c))**(1/2.2)*31) for c in rgba[i:i+3]]
                    color=(rgb[0]|rgb[1]<<5|rgb[2]<<10) or 0x8000
                    if rgba[i+3]<0.5:color=0
                else:color=0x7fff
                colors.append(color)
        tile_data.extend(struct.pack("<4096H",*colors))
    (out.parent/"BLOCKTEX.BIN").write_bytes(tile_data)
    for name,verts,faces in chunks:
        f.write(f"static const struct Point {name}_points[] = {{\n")
        for xyz,_ in verts:f.write("{%d,%d,%d},\n"%xyz)
        f.write(f"}};\nstatic const struct Face {name}_faces[] = {{\n")
        for ids,uv,tex,shade in faces:
            f.write("{{%d,%d,%d},{%d,%d,%d,%d,%d,%d},%d,%d},\n"%(*ids,*uv,tex,shade))
        f.write("};\n")
        print(name,len(verts),len(faces))
    # Keep the lip of each wheel opening on the retail hub. Allow progressively
    # larger dents farther from the tyre so the adjacent panels still crumple.
    car_vertices=next(verts for name,verts,_ in chunks if name=="car")
    limits=[]
    for xyz,body in car_vertices:
        distance=min(math.dist(xyz,w[:3]) for w in wheels)
        limits.append(min(42,max(0,round((distance-31)*1.5))) if body else 0)
    # The cached renderer projects this enclosing box once, including after
    # impacts. Wheel-arch corrections can move a mount by 3/6 units in X/Y.
    for ((x,y,z),body),limit in zip(car_vertices,limits):
        if body:
            assert abs(x)+max(3,limit)<=132 and abs(y)+max(6,limit)<=230 and -72<=z<=128
    f.write("static const unsigned char dentable[] = {"+",".join(map(str,limits))+"};\n")
    f.write("static const struct Mesh meshes[] = {\n")
    for name,verts,faces in chunks:f.write(f"{{{name}_points,{name}_faces,{len(verts)},{len(faces)}}},\n")
    f.write("};\n")
    f.write("#define MAX_POINTS %d\n#define MAX_FACES %d\n"%(max(len(c[1]) for c in chunks),sum(len(c[2]) for c in chunks)))
import sys
sys.path.insert(0,str(root/"runtime"))
from camera_collision_export import export
export(solids,out.parent/"camera_collision.h")
print("textures",len(textures))
