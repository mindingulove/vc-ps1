"""Export placed daytime triangles and retail collision surfaces in hotel-local metres."""
from pathlib import Path
import sys,sqlite3,struct,json
import bpy,numpy as np
from mathutils import Matrix
root=Path(__file__).resolve().parents[1];out=root/"build/world"
sys.path.insert(0,str(root/".deps/DragonFF"))
from gtaLib.col import coll
db=sqlite3.connect(out/"vice-city.db")
sys.path.insert(0,str(root/'world'))
from palm_trunks import triangular_palm
from resolve_generic import resolve_shared_textures
resolve_shared_textures(out/'textures/generic')
origin=np.array([216.6577148,-1275.393677,9.697433472],dtype='f')
objects=[o for o in bpy.context.visible_objects if o.type=="MESH" and "ipl_seq" in o]
tri_layout=np.dtype([("xyz","<f4",(3,3)),("color","u1",(3,)),("kind","u1")])
colmodels={}
wanted={o.data.name.lower() for o in objects}
for dictionary,data in db.execute("select name,data from assets where name like '%.col'"):
    for key,offset,size in db.execute("select model,offset,size from collision where dictionary=?",(dictionary,)):
        if key not in wanted:continue
        c=coll()
        try:c.load_memory(data[offset:offset+size])
        except (ValueError,struct.error,IndexError) as exc:
            print("Invalid retail collision",dictionary,key,str(exc));continue
        for m in c.models:
            if key not in colmodels or len(m.mesh_faces)>len(colmodels[key].mesh_faces):colmodels[key]=m
def packed(point,idx,world,colors,kinds):
    result=np.empty(len(idx),dtype=tri_layout)
    verts=point@world[:3,:3].T+world[:3,3]-origin
    result["xyz"]=verts[idx];result["color"]=colors;result["kind"]=kinds
    return result
retaining_images=set()
cache={};materials={};collision={};image_ids={p:i for i,p in enumerate(json.loads((out/'city-images.json').read_text()))} if (out/'city-images.json').exists() else {}
uv_layout=np.dtype([("uv","<f4",(3,2)),("image","<u4")])
def visual(mesh):
    mesh.calc_loop_triangles()
    points=np.empty(len(mesh.vertices)*3,'f');mesh.vertices.foreach_get('co',points)
    ids=np.empty(3*len(mesh.loop_triangles),'i');mesh.loop_triangles.foreach_get('vertices',ids)
    slots=np.empty(len(mesh.loop_triangles),'i');mesh.loop_triangles.foreach_get('material_index',slots)
    palette=[];images=[]
    for m in mesh.materials:
        if m not in materials:
            arr=np.array(m.diffuse_color[:3]) if m else np.array([.5,.5,.5])
            if m and m.use_nodes:
                node=next((n for n in m.node_tree.nodes if n.type=='TEX_IMAGE' and n.image),None)
                if node:
                    rgba=np.empty(len(node.image.pixels),'f');node.image.pixels.foreach_get(rgba)
                    rgb=rgba.reshape(-1,4)[::5];rgb=rgb[rgb[:,3]>.3]
                    if len(rgb):arr=rgb[:,:3].mean(axis=0)
            materials[m]=np.clip(np.power(np.maximum(arr,0),1/2.2)*255,12,255)
        palette.append(materials[m])
        node=next((n for n in m.node_tree.nodes if n.type=="TEX_IMAGE" and n.image),None) if m and m.use_nodes else None
        path=str(Path(bpy.path.abspath(node.image.filepath)).resolve()) if node else ""
        images.append(image_ids.setdefault(path,len(image_ids)))
        if Path(path).stem=="new_wall_rebrck_256128":retaining_images.add(images[-1])
    refs=np.zeros(len(slots),dtype=uv_layout)
    if mesh.uv_layers.active:
        loops=np.empty(3*len(slots),dtype="i");mesh.loop_triangles.foreach_get("loops",loops)
        uvs=np.empty(len(mesh.loops)*2,"f");mesh.uv_layers.active.data.foreach_get("uv",uvs)
        refs["uv"]=uvs.reshape(-1,2)[loops].reshape(-1,3,2)
    refs["image"]=np.array(images or [image_ids.setdefault("",len(image_ids))])[slots]
    return points.reshape(-1,3),ids.reshape(-1,3),np.array(palette or [[170,170,170]])[slots],refs
def colmesh(name):
    m=colmodels.get(name)
    if not m:return None
    p=[tuple(v) for v in m.mesh_verts];f=[(a.a,a.b,a.c) for a in m.mesh_faces]
    kinds=[a.surface.material+1 for a in m.mesh_faces]
    for box in m.boxes:
        import itertools
        s=len(p);p.extend(itertools.product(*zip(box.min,box.max)))
        for a,b,c,d in [(0,1,3,2),(4,6,7,5),(0,4,5,1),(2,3,7,6),(0,2,6,4),(1,5,7,3)]:
            # Box caps use the same clockwise top winding as retail COL faces.
            f.extend([(s+a,s+c,s+b),(s+a,s+d,s+c)]);kinds.extend([box.surface.material+1]*2)
    if f:return np.asarray(p,dtype='f'),np.asarray(f),np.array(kinds).clip(1,254)
palm_boxes=[]
def pole_mesh(mesh):
    # Keep narrow poles as individual meshes when simplifying the city.
    # Bound their draw cost even where several traffic lights share a junction.
    obj=bpy.data.objects.new("Pole export",mesh)
    bpy.context.collection.objects.link(obj)
    modifier=obj.modifiers.new("Pole silhouette","DECIMATE")
    modifier.ratio=min(1,88/max(1,len(mesh.loop_triangles)))
    try:
        evaluated=obj.evaluated_get(bpy.context.evaluated_depsgraph_get())
        reduced=evaluated.to_mesh()
        try:
            points,indices,colors,_=visual(reduced)
            return points,indices,colors
        finally:evaluated.to_mesh_clear()
    finally:bpy.data.objects.remove(obj,do_unlink=True)

posts=[];post_models={}
post_names=("lamppost1","lamppost2","lamppost3","mlamppost","mtraffic1","mtraffic2")
with (out/'city-mesh.raw').open('wb') as faces,(out/'city-material.raw').open('wb') as refs_file,(out/'city-col.raw').open('wb') as cols:
    for o in objects:
        mesh=o.data;name=mesh.name.lower();world=np.asarray(o.matrix_world,dtype='f')
        if mesh not in cache:cache[mesh]=visual(triangular_palm(mesh) if name.startswith("veg_palm") else mesh)
        pts,idx,rgb,refs=cache[mesh];refs.tofile(refs_file)
        palm=name=="veg_palmkbb11"
        post=name in post_names and bool(colmodels.get(name) and colmodels[name].boxes)
        # A freestanding retaining wall closes the street-facing side of raised
        # terrain. Preserve its narrow faces through cell mesh simplification.
        kind=2 if post else int(palm or "bridg" in name or name=="nbw_grssypatch")
        if name=="roadsign" or name.startswith("wshmalsign") or name=="veg_palwee02":kind=3
        if name.startswith("dk_rdsign"):kind=4
        kinds=np.where(np.isin(refs["image"],list(retaining_images)),3,kind) if retaining_images else kind
        packed(pts,idx,world,rgb,kinds).tofile(faces)
        if name not in collision:collision[name]=colmesh(name)
        c=collision[name]
        if c:
            indices=c[1][:, ::-1] if np.linalg.det(world[:3,:3])<0 else c[1]
            # Street furniture on median strips must not bake a permanent wall
            # into the road when the corresponding prop is streamed out.
            roadside=name in {"veg_palmbig14","bussign1","telgrphpole02"}
            packed(c[0],indices,world,int(palm or post or roadside),c[2]).tofile(cols)
        if post and c:
            if name not in post_models:
                post_models[name]=pole_mesh(mesh)
            box=min(colmodels[name].boxes,key=lambda b:b.min[2])
            mid=(np.array(box.min)+np.array(box.max))/2
            base=world[:3,:3]@np.array([mid[0],mid[1],box.min[2]])+world[:3,3]-origin
            xyz=world[:3,3]-origin
            posts.append([*np.rint(xyz*64).astype(int),*np.rint(world[:2,0]*4096).astype(int),
                          *np.rint((base-xyz)*64).astype(int),round(max(box.max[0]-box.min[0],box.max[1]-box.min[1])*32),post_names.index(name)])
        if palm:
            model=colmodels[name]
            assert len(model.boxes)==1 and not model.mesh_faces and not model.spheres
            box=model.boxes[0];lo=np.array(box.min);hi=np.array(box.max)
            rot=world[:3,:3];scale=np.linalg.norm(rot,axis=0)
            assert np.max(np.abs(rot[2,:2]))<1e-5 and rot[2,2]>0
            center=(rot@((lo+hi)/2)+world[:3,3]-origin)*64
            half=(hi-lo)*scale*32
            palm_boxes.append(np.rint([*center,*half,*(4096*rot[:2,0]/scale[0])]).astype(int))
with (out.parent/'disc'/'posts.h').open('w') as hdr:
    for name,(pts,idx,rgb) in sorted(post_models.items()):
        pts,remap=np.unique(np.rint(pts*64).astype(int),axis=0,return_inverse=True)
        idx=remap.reshape(-1)[idx]
        print('static const struct Point '+name+'_points[]={',file=hdr)
        for pt in pts:print('{%d,%d,%d,0},'%tuple(pt),file=hdr)
        print('};\nstatic const struct Face '+name+'_faces[]={',file=hdr)
        for face,color in zip(idx,rgb):print('{{%d,%d,%d},{%d,%d,%d},253,0},'%(*face,*color),file=hdr)
        print('};',file=hdr)
    print('static const struct Mesh post_meshes[]={',file=hdr)
    for name in post_names:
        print('{'+name+'_points,'+name+'_faces,COUNT('+name+'_points),COUNT('+name+'_faces)},' if name in post_models else '{0},',file=hdr)
    print('};\nstatic const struct Post {int x,y;short z,c,s,bx,by,bz,r,model;} posts[]={',file=hdr)
    for row in sorted(posts):print('{'+','.join(map(str,row))+'},',file=hdr)
    print('};',file=hdr)
with (out.parent/'disc'/'sidewalk_palms.h').open('w') as hdr:
    print('static const struct PalmBox {int x,y;short z,hx,hy,hz,c,s;} sidewalk_palms[]={',file=hdr)
    for row in palm_boxes:print('{'+','.join(map(str,row))+'},',file=hdr)
    print('};',file=hdr)
(out/"city-images.json").write_text(json.dumps(list(image_ids)))
print("Exterior instances",len(objects),"meshes",len(cache))
