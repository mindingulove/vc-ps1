"""Export complete planar building meshes with original face materials and UVs."""
from pathlib import Path
import bpy,numpy as np,struct,json,sys
root=Path(__file__).resolve().parents[1];sys.path.insert(0,str(root))
from planar import dissolved_copy
from mathutils.bvhtree import BVHTree
out=root/'build/world';paths=json.loads((out/'city-images.json').read_text());images={p:i for i,p in enumerate(paths)}
sys.path.insert(0,str(root/'world'))
from palm_trunks import triangular_palm
from resolve_generic import resolve_shared_textures
resolve_shared_textures(out/'textures/generic')
origin=np.array([216.6577148,-1275.393677,9.697433472])
def surface_supported(mesh, target, check_slivers=False):
    """Check interiors of original triangles, including skinny wall panels."""
    vertices=[v.co for v in target.vertices]
    tree=BVHTree.FromPolygons(vertices,[t.vertices[:] for t in target.loop_triangles],all_triangles=True)
    for triangle in mesh.loop_triangles:
        a,b,c=(mesh.vertices[i].co for i in triangle.vertices)
        normal=(b-a).cross(c-a)
        if normal.length<=.125:
            continue
        longest=max((b-a).length,(c-b).length,(a-c).length)
        if check_slivers and longest>12 and normal.length/longest<1/64:
            # This replacement panel is thinner than one geometry unit. Its
            # quantized vertices can fold even when a ray hits the original.
            return False
        normal.normalize()
        middle=(a+b+c)/3
        for sample in (middle,.65*a+.35*middle,.65*b+.35*middle,.65*c+.35*middle):
            if tree.ray_cast(sample+normal*.08,-normal,.16)[0] is not None:
                break
        else:
            return False
    return True

cache={};entries=[];ranges=[];source_pos=0
objects=[o for o in bpy.context.visible_objects if o.type=='MESH' and 'ipl_seq' in o]
palm_counts={}
with (out/'near-building.raw').open('wb') as bank:
 for obj in objects:
    mesh=obj.data;mesh.calc_loop_triangles();count=len(mesh.loop_triangles);first=source_pos
    if mesh.name.startswith("veg_palm"):
        if mesh not in palm_counts:
            simplified=triangular_palm(mesh);simplified.calc_loop_triangles();palm_counts[mesh]=len(simplified.loop_triangles)
        count=palm_counts[mesh]
    source_pos+=count
    if mesh not in cache:
        vs=np.array([v.co[:] for v in mesh.vertices])
        ext=np.ptp(vs,axis=0) if len(vs) else [0]*3
        name=mesh.name.lower()
        building=min(ext[:2])>=2 and max(ext[:2])>=6 and ext[2]>=3 and not any(k in name for k in ('seabed','palm','tree','veg_','shad','billbrd','bridge','road','oceanrd','lamp','crane'))
        cache[mesh]=None
        if building:
            copy=dissolved_copy(mesh);copy.calc_loop_triangles()
            # A dissolved concave n-gon can bridge an opening or lose a
            # sliver of facade. Keep the authored triangulation in that case.
            if not surface_supported(mesh,copy) or not surface_supported(copy,mesh,check_slivers=True):
                bpy.data.meshes.remove(copy)
                copy=mesh.copy()
                copy.calc_loop_triangles()
            try:
                p=np.array([v.co[:] for v in copy.vertices])
                ids=np.array([t.vertices[:] for t in copy.loop_triangles],dtype=int)
                n=np.cross(p[ids[:,1]]-p[ids[:,0]],p[ids[:,2]]-p[ids[:,0]])
                if np.linalg.norm(n[:,:2],axis=1).sum()>70:
                    uv=copy.uv_layers.active
                    tx=np.array([[uv.data[i].uv[:] for i in t.loops] for t in copy.loop_triangles],dtype='<f4') if uv else np.zeros((len(ids),3,2),'<f4')
                    materials=[]
                    for mat in copy.materials:
                        node=next((n for n in mat.node_tree.nodes if n.type=='TEX_IMAGE' and n.image),None) if mat and mat.use_nodes else None
                        path=str(Path(bpy.path.abspath(node.image.filepath)).resolve()) if node else ''
                        materials.append((images.get(path,images.get('',0)),tuple(round(v*255) for v in mat.diffuse_color[:3]) if mat else (140,140,140)))
                    slots=[materials[t.material_index] if materials else (images.get('',0),(140,140,140)) for t in copy.loop_triangles]
                    cache[mesh]=(p,ids,tx,slots)
            finally:bpy.data.meshes.remove(copy)
    if cache[mesh] is None:continue
    p,ids,uv,slots=cache[mesh];m=np.asarray(obj.matrix_world)
    xyz=p@m[:3,:3].T+m[:3,3]-origin
    tris=np.empty(len(ids),dtype=[('p','<f4',(3,3)),('uv','<f4',(3,2)),('img','<u4'),('rgb','u1',(4,))])
    tris['p']=xyz[ids];tris['uv']=uv;tris['img']=[v[0] for v in slots];tris['rgb'][:,:3]=[v[1] for v in slots];tris.tofile(bank)
    entries.append((mesh.name,len(ids)));ranges.append((first,count))
(out/'building-ranges.json').write_text(json.dumps(ranges));(out/'near-building.json').write_text(json.dumps(entries))
print(len(entries),'instances',sum(n for _,n in entries),'planar triangles',source_pos,'source faces')
