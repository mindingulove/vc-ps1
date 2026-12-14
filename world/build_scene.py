"""Build an instanced Blender scene from all retail Vice City placements."""
from pathlib import Path
import json
import sqlite3
import sys
import bpy
from mathutils import Matrix,Quaternion,Vector

root=Path(__file__).resolve().parents[1]
sys.path.insert(0,str(root/".deps/DragonFF"))
from gtaLib.dff import dff
out=root/"build/world"
db=sqlite3.connect(out/"vice-city.db")
bpy.ops.wm.read_factory_settings(use_empty=True)
scene=bpy.context.scene
layers={}
materials={}
images={}
missing=set()
fallbacks={}
for file in (out/"textures").glob("*/*.png"):
    fallbacks.setdefault(file.stem,[]).append(file)

def material(txd, mat):
    tex=mat.textures[0].name.lower() if mat.textures else ""
    color=tuple(mat.color)
    key=(txd,tex,color)
    if key in materials:return materials[key]
    m=bpy.data.materials.new(tex or "Solid")
    m.diffuse_color=[c/255 for c in color]
    if tex:
        filename=tex.replace("/","_").replace("\\","_")+".png"
        file=out/"textures"/txd/filename
        if not file.exists():file=out/"textures"/"generic"/filename
        if not file.exists() and len(fallbacks.get(tex,[]))==1:file=fallbacks[tex][0]
        if file.exists():
            if file not in images:
                image=bpy.data.images.load(str(file))
                image.pack()
                images[file]=image
            m.use_nodes=True
            nodes=m.node_tree.nodes
            node=nodes.new("ShaderNodeTexImage");node.image=images[file]
            shader=nodes.get("Principled BSDF")
            m.node_tree.links.new(node.outputs["Color"],shader.inputs["Base Color"])
            m.node_tree.links.new(node.outputs["Alpha"],shader.inputs["Alpha"])
            nodes.active=node
        else:missing.add((txd,tex))
    materials[key]=m
    return m

def build(name,txd):
    rw=dff()
    rw.load_memory(db.execute("select data from assets where name=?",(name+".dff",)).fetchone()[0])
    points=[];faces=[];uv=[];indices=[];slots={}
    for clump in rw.clumps:
        transforms=[]
        for frame in clump.frame_list:
            local=Matrix.Translation(frame.position) @ Matrix(tuple(frame.rotation_matrix)).transposed().to_4x4()
            transforms.append(transforms[frame.parent] @ local if frame.parent>=0 else local)
        for atom in clump.atomic_list:
            geom=clump.geometry_list[atom.geometry]
            transform=transforms[atom.frame] if transforms else Matrix.Identity(4)
            start=len(points)
            points.extend(transform @ Vector(v) for v in geom.vertices)
            local_slots=[slots.setdefault(material(txd,m),len(slots)) for m in geom.materials]
            layer=geom.uv_layers[0] if geom.uv_layers else None
            for t in geom.triangles or geom.extensions.get('mat_split',[]):
                ids=t.a,t.b,t.c
                if len(set(ids))<3:continue
                faces.append(tuple(start+i for i in ids))
                indices.append(local_slots[t.material] if local_slots else 0)
                for i in ids:uv.extend((layer[i].u,1-layer[i].v) if layer else (0,0))
    mesh=bpy.data.meshes.new(name)
    mesh.from_pydata(points,[],faces)
    for m in slots:mesh.materials.append(m)
    if faces:
        mesh.polygons.foreach_set("material_index",indices)
        mesh.uv_layers.new(name="UV").data.foreach_set("uv",uv)
    return mesh

def collection(district,layer):
    for key,parent in [((district,),scene.collection),((district,layer),None)]:
        if key not in layers:
            c=bpy.data.collections.new(" / ".join(key))
            (parent or layers[(district,)]).children.link(c)
            if len(key)==2 and layer!="Exterior Day":c.hide_viewport=True;c.hide_render=True
            layers[key]=c
    return layers[(district,layer)]

meshes={}
triangles=0
placedsql="""select p.*,d.txd,d.section,d.params from placements p
join definitions d on d.id=p.model_id order by p.seq"""
for seq,district,id_,name,interior,x,y,z,sx,sy,sz,qx,qy,qz,qw,txd,section,params in db.execute(placedsql):
    if name not in meshes:meshes[name]=build(name,txd)
    mesh=meshes[name]
    triangles+=len(mesh.polygons)
    layer="Exterior Day"
    if interior not in (0,13,-1):layer=f"Interior {interior}"
    elif name.startswith("lod") or name.startswith("islandlod"):layer="Distance models"
    elif section=="tobj":
        on,off=map(int,params.split(",")[-2:])
        if not (on<=12<off if on<off else 12>=on or 12<off):layer="Night"
    obj=bpy.data.objects.new(name,mesh)
    collection(district,layer).objects.link(obj)
    obj.location=(x,y,z);obj.rotation_mode='QUATERNION'
    obj.rotation_quaternion=Quaternion((qw,-qx,-qy,-qz));obj.scale=(sx,sy,sz)
    obj["ipl_seq"]=seq;obj["ide_id"]=id_;obj["area"]=interior
    if seq%1000==0:print("Placed",seq,flush=True)
# Water.dat supplies global water elevation. Terrain hides the submerged portions.
water=bpy.data.meshes.new("Water")
water.from_pydata([(-3000,-3000,6),(3000,-3000,6),(3000,3000,6),(-3000,3000,6)],[],[(0,1,2,3)])
m=bpy.data.materials.new("Water");m.diffuse_color=(.045,.24,.32,1);water.materials.append(m)
scene.collection.objects.link(bpy.data.objects.new("Water",water))
cam=bpy.data.cameras.new("City Overview");cam.type="ORTHO";cam.ortho_scale=4500;cam.clip_end=8000
eye=bpy.data.objects.new("City Overview",cam);scene.collection.objects.link(eye);eye.location=(-430,-110,3500)
eye.rotation_euler=(0,0,0);scene.camera=eye
scene.render.engine="BLENDER_WORKBENCH";scene.display.shading.color_type="TEXTURE"
scene.display.shading.light="FLAT";scene.render.resolution_x=1536;scene.render.resolution_y=1536
scene.render.resolution_percentage=100
for a in bpy.context.screen.areas:
    if a.type=="VIEW_3D":
        a.spaces.active.region_3d.view_perspective="CAMERA"
        a.spaces.active.shading.color_type="TEXTURE"
scene.render.filepath=str(out/"overview.png")
report=dict(placements=seq,meshes=len(meshes),instanced_triangles=triangles,
            empty_meshes=[k for k,m in meshes.items() if not len(m.polygons)],
            packed_images=len(images),missing_textures=sorted(missing))
(out/"scene-audit.json").write_text(json.dumps(report,indent=2))
print("Saving",seq,"instances;",triangles,"triangles",flush=True)
bpy.context.preferences.filepaths.save_version=0
bpy.ops.wm.save_as_mainfile(filepath=str(out/"Vice City.blend"),compress=True)
bpy.ops.render.render(write_still=True)
