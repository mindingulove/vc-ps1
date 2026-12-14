"""Convert two vehicle LODs with their retail wheels and two sidewalk pedestrians."""
from pathlib import Path
import json,math,sys
import numpy as np
import bpy
from mathutils import Matrix,Vector
root=Path(__file__).resolve().parents[1];out=root/"build/disc"
sys.path[:0]=[str(root),str(root/"runtime"),str(root/".deps/DragonFF")]
from gtaLib.dff import dff
from gtaLib.txd import txd
from ragdoll_archive import read_animation_source
from player_animation import decode_clips,read_clips,tracks,assign_skin,sample
game=Path(sys.argv[sys.argv.index("--")+1])
catalog=json.loads((out/"actors.json").read_text())
bank=(out/"ACTORS.BIN").open("rb")
def asset(n):
    meta=catalog["files"][n];bank.seek(meta["offset"]);return bank.read(meta["size"])
def clump(n):
    obj=dff();obj.load_memory(asset(n));return obj.clumps[0]
def textures(name):
    dic=txd();dic.load_memory(asset(name+".txd"))
    return {t.name.lower():(t.width,t.height,t.to_rgba(0)) for t in dic.native_textures}
def transf(c):
    world=[]
    for fr in c.frame_list:
        m=Matrix.Translation(fr.position)@Matrix(tuple(fr.rotation_matrix)).transposed().to_4x4()
        world.append(world[fr.parent]@m if fr.parent>=0 else m)
    return world
def tile(atlas,slot,size,img,color):
    for y in range(size):
        for x in range(size):
            rgb=color
            if img:
                w,h,rgba=img;k=4*(y*h//size*w+x*w//size)
                rgb=[rgba[k+i]*color[i]//255 for i in range(3)]
            atlas[(slot//2*size+y)*64+slot%2*size+x]=(rgb[0]>>3)|((rgb[1]>>3)<<5)|((rgb[2]>>3)<<10) or 0x8000
def faces(g,start,texids,size,wheel=False):
    out=[]
    for t in g.triangles:
        ids=[t.a,t.b,t.c];uv=[(0,0)]*3 if wheel else [(g.uv_layers[0][i].u,g.uv_layers[0][i].v) for i in ids]
        coords=[]
        for axis in (0,1):
            v=[round(a[axis]*size) for a in uv];low=min(v)//size*size;coords.append([(k-low)%256 for k in v])
        out.append(([i+start for i in ids],list(sum(zip(*coords),())),texids[t.material],118))
    return out
all_assets=[]
wheel_ranges={}
wheels=clump("generic/wheels.dff")
for index,(name,wheel,col) in enumerate([("taxi","saloon",(255,188,34)),("sentinel","alloy",(100,145,190))]):
    c=clump(name+".dff");mats=transf(c);images=textures(name);atlas=[0]*4096
    a=next(a for a in c.atomic_list if c.frame_list[a.frame].name.endswith('_vlo'))
    g=c.geometry_list[a.geometry];pts=[mats[a.frame]@Vector(v) for v in g.vertices]
    for j,m in enumerate(g.materials):
        color=tuple(m.color)[:3]
        if color in [(255,0,175),(60,255,0)]:color=col
        tile(atlas,j,32,images.get(m.textures[0].name.lower()) if m.textures else None,color)
    fs=faces(g,0,[240+index*4+i for i in range(len(g.materials))],32)
    ranges=[]
    wheel_geom=wheels.geometry_list[next(a.geometry for a in wheels.atomic_list if wheels.frame_list[a.frame].name=="wheel_"+wheel+"_l1")]
    for i,fr in enumerate(c.frame_list):
        if fr.name not in ("wheel_lf_dummy","wheel_rf_dummy","wheel_lb_dummy","wheel_rb_dummy"):continue
        m=Matrix.Translation(mats[i].translation)@Matrix.Rotation(math.pi if fr.name.startswith("wheel_l") else 0,4,"Z")@Matrix.Scale(.7,4)
        ranges.append((*m.translation,len(pts),len(wheel_geom.vertices)))
        fs.extend(faces(wheel_geom,len(pts),[240+index*4]*len(wheel_geom.materials),32,True))
        pts.extend(m@Vector(v) for v in wheel_geom.vertices)
    atlas[0]=0x8421;low=min(p.z for p in pts)
    wheel_ranges[name]=[(round(x*64),round(y*64),round((z-low)*64),start,count) for x,y,z,start,count in ranges]
    all_assets.append((name,atlas,[[tuple((round(p.x*64),round(p.y*64),round((p.z-low)*64))) for p in pts]],fs))
clips=read_clips(game/"anim/ped.ifp")
fall_clips=clips
if "--ragdoll" in sys.argv:
    source=Path(sys.argv[sys.argv.index("--ragdoll")+1])
    fall_clips=decode_clips(read_animation_source(source))
fall_tracks=[tracks(fall_clips[n]) for n in ("fall_back","car_jackedlhs")]
fall_header=[]
walk=tracks(clips["walk_civi"])
punch=next(line.split() for line in (game/"data/fistfite.dat").read_text().splitlines() if line.split()[:1]==["Punch"])
strike=tracks(clips[punch[7].lower()])
punch_header=["/* Retail fistfite.dat and ped.ifp, sampled at first contact. */",
              f"enum {{ PED_HIT_START={2*int(punch[1])}, PED_HIT_END={2*int(punch[2])}, PED_HIT_DAMAGE={int(punch[8])} }};"]
for index,name in enumerate(["bfybe","bmybe"]):
    c=clump(name+".dff");g=c.geometry_list[0];mesh=bpy.data.meshes.new(name)
    mesh.from_pydata([tuple(p) for p in g.vertices],[],[(t.a,t.b,t.c) for t in g.triangles])
    uv=mesh.uv_layers.new()
    for loop in mesh.loops:uv.data[loop.index].uv=tuple(g.uv_layers[0][loop.vertex_index])
    obj=bpy.data.objects.new(name,mesh);bpy.context.collection.objects.link(obj)
    assign_skin(obj,g);mod=obj.modifiers.new("Sidewalk LOD","DECIMATE");mod.ratio=min(1,125/len(g.triangles))
    mesh=obj.evaluated_get(bpy.context.evaluated_depsgraph_get()).to_mesh();mesh.calc_loop_triangles()
    atlas=[0]*4096;imgs=textures(name);tile(atlas,0,64,imgs[g.materials[0].textures[0].name.lower()],(255,255,255))
    bones=next(fr.bone_data.bones for fr in c.frame_list if fr.bone_data.bones);indices={b.id:b.index for b in bones}
    bind=[Matrix(m).transposed() for m in g.extensions["skin"].bone_matrices];poses=[]
    def bake_pose(anim,time):
        world=[];pal=[None]*len(bind)
        for fr in c.frame_list:
            bone=fr.bone_data.header.id;loc=Vector(fr.position);q=Matrix(tuple(fr.rotation_matrix)).transposed().to_quaternion()
            if bone in anim:
                q,p=sample(anim[bone],time)
                if p is not None:loc=p.copy()
                if bone==0:loc.y=0
            m=Matrix.Translation(loc)@q.to_matrix().to_4x4()
            world.append(world[fr.parent]@m if fr.parent>=0 else m)
            if bone in indices:pal[indices[bone]]=world[-1]@bind[indices[bone]]
        vs=[]
        for v in mesh.vertices:
            ws=[w for w in v.groups if w.weight]
            vs.append(sum(((pal[w.group]@v.co)*w.weight for w in ws),Vector())/sum(w.weight for w in ws))
        return vs
    def duration(anim):
        return max(keys[-1][0] for keys in anim.values())
    poses=[bake_pose(walk,duration(walk)*k/4) for k in range(4)]
    contact=bake_pose(strike,int(punch[1])/30)
    fall_poses=[]
    for anim in fall_tracks:
        for k in range(3):
            vs=bake_pose(anim,duration(anim)*(k+1)/3)
            floor=min(v.z for v in vs)
            center_x=(min(v.x for v in vs)+max(v.x for v in vs))/2
            center=(min(v.y for v in vs)+max(v.y for v in vs))/2
            # World travel belongs to the pedestrian collision controller.
            coords=[(round((v.x-center_x)*64),round((v.y-center)*64),round((v.z-floor)*64)) for v in vs]
            assert all(-128<=n<=127 for point in coords for n in point), (name,k,coords)
            fall_poses.append(coords)
    # UV seams can duplicate a skinned vertex. Share its complete motion track.
    motion={}
    remap=[motion.setdefault(path,len(motion)) for path in zip(*fall_poses)]
    assert len(motion)<=256
    fall_header.append(f"static const unsigned char {name}_fall_map[]={{"+",".join(map(str,remap))+"};")
    fall_header.append(f"static const signed char {name}_fall[][6][3]={{")
    for path in motion:
        fall_header.append("{"+",".join("{%d,%d,%d}"%pt for pt in path)+"},")
    fall_header.append("};")
    low=min(p.z for vs in poses for p in vs)
    coords=[(round(p.x*64),round(p.y*64),round((p.z-low)*64)) for p in contact]
    assert all(-128<=v<=127 for xyz in coords for v in xyz)
    punch_header.append(f"static const signed char {name}_punch[][3]={{"+",".join("{%d,%d,%d}"%xyz for xyz in coords)+"};")
    fs=[(list(t.vertices),[round(x*63)%64 for i in t.loops for x in mesh.uv_layers.active.data[i].uv],248+index,128) for t in mesh.loop_triangles]
    all_assets.append((name,atlas,[[(round(p.x*64),round(p.y*64),round((p.z-low)*64)) for p in vs] for vs in poses],fs))
(out/"ped_falls.h").write_text("\n".join(fall_header)+"\n")
(out/"ped_punch.h").write_text("\n".join(punch_header)+"\n")
if "--punch-only" in sys.argv: sys.exit(0)
# Intact near models share the approved Infernus dissolve settings. Each car
# keeps its own paint, geometry and four retail wheel anchors.
from face_groups import face_groups,write_groups
from planar import dissolved_copy
traffic_groups=[]
for index,(name,wheel,paint) in enumerate([("taxi","saloon",(255,188,34)),("sentinel","alloy",(100,145,190))]):
    c=clump(name+".dff");world=transf(c);imgs=textures(name)
    shared=catalog["files"].get("generic/wheels.txd")
    if shared:imgs.update(textures("generic/wheels"))
    pieces=[(c.geometry_list[a.geometry],world[a.frame],c.frame_list[a.frame].name) for a in c.atomic_list
            if not c.frame_list[a.frame].name.endswith(("_dam","_vlo")) and c.frame_list[a.frame].name!="extra2"]
    wg=wheels.geometry_list[next(a.geometry for a in wheels.atomic_list if wheels.frame_list[a.frame].name=="wheel_"+wheel+"_l0")]
    for i,fr in enumerate(c.frame_list):
        if fr.name in ("wheel_lf_dummy","wheel_rf_dummy","wheel_lb_dummy","wheel_rb_dummy"):
            scale=float(next(v for v in catalog['actors'] if v['name']==name)['fields'][-1])
            m=Matrix.Translation(world[i].translation)@Matrix.Rotation(math.pi if fr.name.startswith("wheel_l") else 0,4,"Z")@Matrix.Scale(scale,4)
            pieces.append((wg,m,"wheel"))
    ranges=[];wheel_faces=[]
    points={};fs=[];atlas=[0]*4096;slots={}
    for g,matrix,part in pieces:
        rolling=part=="wheel";start=len(points);first_face=len(fs)
        # Detachable exterior panels cover the intact chassis and engine bay.
        panel=128 if part in ("bonnet_hi_ok","boot_hi_ok") else 0
        mesh=bpy.data.meshes.new("Rigid car part")
        mesh.from_pydata([tuple(p) for p in g.vertices],[],[(t.a,t.b,t.c) for t in g.triangles])
        for i in range(len(g.materials)):mesh.materials.append(bpy.data.materials.new("Car material"))
        mesh.polygons.foreach_set("material_index",[t.material for t in g.triangles])
        uv=mesh.uv_layers.new()
        if g.uv_layers:
            uv.data.foreach_set("uv",[n for loop in mesh.loops for n in tuple(g.uv_layers[0][loop.vertex_index])])
        model=dissolved_copy(mesh);model.calc_loop_triangles()
        for t in model.loop_triangles:
            mat=g.materials[t.material_index];color=tuple(mat.color)[:3]
            if color in ((255,0,175),(60,255,0)):color=paint
            pos=[matrix@model.vertices[i].co for i in t.vertices]
            ids=[points.setdefault((tuple(round(v*64) for v in p),start if rolling else -1),len(points)) for p in pos]
            normal=(pos[1]-pos[0]).cross(pos[2]-pos[0]).normalized()
            light=.83+.17*normal.dot(Vector((.35,-.5,.8)))
            texname=mat.textures[0].name.lower() if mat.textures else ""
            key=(texname,color,mat.color.a)
            if texname in imgs and (key in slots or len(slots)<16):
                if key not in slots:
                    slot=slots[key]=len(slots);w,h,rgba=imgs[texname]
                    pixels=np.frombuffer(bytes(rgba),dtype=np.uint8).reshape(h,w,4)
                    for y in range(16):
                        for x in range(16):
                            part=pixels[y*h//16:max(y*h//16+1,(y+1)*h//16),
                                        x*w//16:max(x*w//16+1,(x+1)*w//16)]
                            rgb=part[:,:,:3].mean(axis=(0,1))*np.array(color)/255
                            if mat.color.a<255:
                                # Bake translucent glass against a dark cabin at this LOD.
                                alpha=mat.color.a/255*part[:,:,3].mean()/255
                                rgb=rgb*alpha+np.array((63,78,88))*(1-alpha)
                            r,gr,b=rgb.astype(int)
                            atlas[(slot//4*16+y)*64+slot%4*16+x]=((r>>3)|(gr>>3)<<5|(b>>3)<<10) or 0x8000
                coords=[model.uv_layers.active.data[i].uv for i in t.loops]
                axes=[[round(v[d]*16) for v in coords] for d in (0,1)]
                axes=[[(v-(min(axis)//16)*16)%256 for v in axis] for axis in axes]
                fs.append((ids,list(sum(zip(*axes),())),80+16*index+slots[key],min(127,round(128*light))|panel))
            else:
                rgb=[round(v*light) for v in color]
                if mat.color.a<200 and max(rgb)>150:rgb=[58,73,80]
                fs.append((ids,rgb+[0,0,0],253,panel))
        if rolling:
            ranges.append((*matrix.translation,start,len(points)-start))
            wheel_faces.extend(range(first_face,len(fs)))
        bpy.data.meshes.remove(model);bpy.data.meshes.remove(mesh)
    low=min(z for (x,y,z),_ in points)
    rest=[(x,y,z-low) for (x,y,z),_ in points]
    wheel_ranges[name+"_near"]=[(round(x*64),round(y*64),round(z*64)-low,start,count) for x,y,z,start,count in ranges]
    order,bounds=face_groups(rest,[v[0] for v in fs],range(wheel_faces[0]))
    bounds.append((0,0,0,len(order),len(wheel_faces),0));order.extend(wheel_faces)
    traffic_groups.append(bounds)
    all_assets.append((name+"_near",atlas,[rest],[fs[i] for i in order]))

with (out/"street_actors.h").open("w") as f:
    print("static const struct Wheel traffic_wheels[2][2][4]={",file=f)
    for suffix in ("","_near"):
        print("{",file=f)
        for name in ("taxi","sentinel"):
            print("{"+",".join("{%d,%d,%d,%d,%d}"%r for r in wheel_ranges[name+suffix])+"},",file=f)
        print("},",file=f)
    print("};",file=f)
    for name,groups in zip(("taxi_groups","sentinel_groups"),traffic_groups):write_groups(f,name,groups)
    for n,a,poses,fs in all_assets:
        print(f"static const uint16_t {n}_skin[4096] __attribute__((aligned(4)))={{"+",".join(map(str,a))+"};",file=f)
        print(f"static const struct Point {n}_poses[][{len(poses[0])}]={{",file=f)
        for pose in poses:print("{"+",".join("{%d,%d,%d,0}"%p for p in pose)+"},",file=f)
        print(f"}};\nstatic const struct Face {n}_tris[]={{",file=f)
        for ids,uv,tex,shade in fs:print("{{%d,%d,%d},{%d,%d,%d,%d,%d,%d},%d,%d},"%(*ids,*uv,tex,shade),file=f)
        print("};",file=f)
        print(n,len(poses[0]),len(fs))
    print("static const struct StreetModel street_models[]={",file=f)
    for n,a,poses,fs in all_assets:print(f"{{{n}_poses[0],{n}_tris,{len(poses[0])},{len(fs)}}},",file=f)
    print("};",file=f)
