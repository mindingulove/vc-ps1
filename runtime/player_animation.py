"""Bake ANPK skeleton clips onto Tommy's reduced mesh using his DFF skin weights."""
import struct
from bisect import bisect_right
from mathutils import Matrix, Quaternion, Vector

def chunks(data):
    pos=0
    while pos<len(data):
        tag,size=struct.unpack_from("<4sI",data,pos)
        end=pos+8+size
        if end>len(data):raise ValueError(f"Truncated IFP chunk {tag!r}")
        yield tag,data[pos+8:end]
        pos=(end+3)&~3

def read_clips(path):
    return decode_clips(path.read_bytes())

def decode_clips(data):
    tag,package=next(chunks(data))
    if tag!=b"ANPK":raise ValueError("Expected classic Vice City ANPK")
    clips={}
    for tag,data in chunks(package):
        if tag==b"NAME":name=data.partition(b"\0")[0].decode().lower()
        if tag==b"DGAN":clips[name]=data
    return clips

def tracks(clip):
    result={}
    for tag,part in chunks(clip):
        if tag!=b"CPAN":continue
        blocks=list(chunks(part))
        if len(blocks)==1:continue
        (_,info),(kind,data)=blocks
        ident=struct.unpack_from("<i",info,40)[0]
        fmt={b"KR00":"<5f",b"KRT0":"<8f",b"KRTS":"<11f"}[kind]
        keys=[]
        for values in struct.iter_unpack(fmt,data):
            x,y,z,w=values[:4]
            quat=Quaternion((w,-x,-y,-z)).normalized()
            pos=Vector(values[4:7]) if len(values)>5 else None
            keys.append((values[-1],quat,pos))
        result[ident]=keys
    return result

def sample(keys,time):
    j=bisect_right([k[0] for k in keys],time)
    a=keys[max(0,j-1)];b=keys[min(j,len(keys)-1)]
    mix=(time-a[0])/(b[0]-a[0]) if a[0]!=b[0] else 0
    return a[1].slerp(b[1],mix),a[2].lerp(b[2],mix) if a[2] is not None else None

def assign_skin(obj,geometry):
    skin=geometry.extensions["skin"]
    groups=[obj.vertex_groups.new(name=str(i)) for i in range(skin.num_bones)]
    for i,(ids,weights) in enumerate(zip(skin.vertex_bone_indices,skin.vertex_bone_weights)):
        for bone,w in zip(ids,weights):
            if w>0:groups[bone].add([i],w,"REPLACE")

def bake(f,clump,mesh,path):
    clips=read_clips(path)
    skin=clump.geometry_list[0].extensions["skin"]
    bind=[Matrix(m).transposed() for m in skin.bone_matrices]
    frames=clump.frame_list
    bones=next(fr.bone_data.bones for fr in frames if fr.bone_data.bones)
    lookup={b.id:b.index for b in bones}
    weights=[[(g.group,g.weight) for g in v.groups if g.weight>0] for v in mesh.vertices]
    if not all(weights):raise ValueError("Reduced player mesh lost skin weights")
    print("static const struct Point player_poses[][%d]={"%len(mesh.vertices),file=f)
    first=0
    for label,name,count in [("IDLE","idle_stance",8),("WALK","walk_player",12),
                             ("RUN","run_player",12),("BACK","walk_back",12)]:
        anim=tracks(clips[name])
        duration=max(keys[-1][0] for keys in anim.values())
        print(f"#define ANIM_{label} {first}\n#define FRAMES_{label} {count}",file=f)
        first+=count
        poses=[]
        for k in range(count):
            world=[];palette=[None]*len(bones)
            for frame in frames:
                ident=frame.bone_data.header.id
                rot=Matrix(tuple(frame.rotation_matrix)).transposed().to_quaternion()
                loc=Vector(frame.position)
                if ident in anim:
                    rot,offset=sample(anim[ident],duration*k/count)
                    if offset is not None:
                        loc=offset.copy()
                        if ident==0:loc.y-=anim[0][0][2].y+(anim[0][-1][2].y-anim[0][0][2].y)*k/count
                local=Matrix.Translation(loc) @ rot.to_matrix().to_4x4()
                world.append(local if frame.parent<0 else world[frame.parent] @ local)
                if ident in lookup:
                    idx=lookup[ident];palette[idx]=world[-1] @ bind[idx]
            pts=[sum(((palette[i] @ v.co)*w for i,w in ws),Vector())/sum(w for _,w in ws)
                 for v,ws in zip(mesh.vertices,weights)]
            poses.append(pts)
        floor=min(p.z for pts in poses for p in pts)
        print(name,"height",round(max(p.z for pts in poses for p in pts)-floor,2),"duration",round(duration,2))
        for pts in poses:
            print("{",file=f)
            for p in pts:print("{%d,%d,%d,0},"%(round(p.x*64),round(p.y*64),round((p.z-floor)*64)),file=f)
            print("},",file=f)
    print("};",file=f)
