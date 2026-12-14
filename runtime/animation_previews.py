"""Generate bounded, on-demand Tommy auditions for gameplay animation clips."""
import json
import struct
from pathlib import Path
import numpy as np
from mathutils import Matrix,Vector
from player_animation import tracks,sample
from import_animations import chunks

def export(out,clump,mesh,combat=False,aim_ticks=None):
    catalog=json.loads((out/"animations.json").read_text())
    skin=clump.geometry_list[0].extensions["skin"]
    frames=clump.frame_list
    indices={b.id:b.index for f in frames for b in f.bone_data.bones}
    names={f.name.lower():f.bone_data.header.id for f in frames}
    bind=np.array([np.asarray(Matrix(m).transposed()) for m in skin.bone_matrices])
    coords=np.array([(*v.co,1) for v in mesh.vertices])
    weights=np.zeros((len(mesh.vertices),len(bind)))
    for v in mesh.vertices:
        for group in v.groups:weights[v.index,group.group]=group.weight
    weights/=weights.sum(axis=1,keepdims=True)
    local=np.einsum('bij,vj,vb->bvi',bind,coords,weights)
    rest=[Matrix(tuple(f.rotation_matrix)).transposed().to_quaternion() for f in frames]
    playable=0
    idle=None
    hand=next(i for i,f in enumerate(frames) if f.name.lower()=="r hand")
    hand_weights=weights[:,indices[frames[hand].bone_data.header.id]]
    grip=int(hand_weights.argmax())
    aim_poses=[]
    selected={"FIGHTjab","FIGHTlngkck","colt45_fire","shotgun_fire"}
    bank="combat-poses.raw" if combat else "POSES.BIN"
    table="combat_clips.h" if combat else "clip_list.h"

    with (out/"ANIMS.BIN").open("rb") as raw,(out/bank).open("wb") as dst,(out/table).open("w") as header:
        if combat:
            print(f"#define HAND_VERTEX {grip}",file=header)
        print("static const struct Clip "+("combat_clips" if combat else "clips")+"[]={",file=header)
        if combat:
            base=next(c for c in catalog["clips"] if c["name"].lower()=="idle_stance")
            raw.seek(base["offset"]);payload=raw.read(base["size"])
            _,pos,n=list(chunks(payload,0,len(payload)))[1]
            idle=tracks(payload[pos:pos+n])
        for clip in catalog["clips"]:
            if combat and clip["name"] not in selected:continue
            path=catalog["packages"][clip["package"]]["source"]
            package=Path(path).stem
            match="/cuts.img/" not in path.lower() and all(t["bone"].lower() in names for t in clip["tracks"] if t["keys"])
            sector=dst.tell()//2048
            duration=max((t.get("end_seconds",0) for t in clip["tracks"]),default=0)
            count=0
            if match and duration>0:
                raw.seek(clip["offset"]);blob=raw.read(clip["size"])
                (_,pos,n)=list(chunks(blob,0,len(blob)))[1]
                keyed=tracks(blob[pos:pos+n])
                if set(keyed)<=indices.keys():
                    count=min(16,max(2,round(duration*12)))
                    pts=[]
                    for k in range(count):
                        u=k/(count-1);world=[];palette=[None]*len(bind)
                        for i,fr in enumerate(frames):
                            bone=fr.bone_data.header.id;q=rest[i];p=Vector(fr.position)
                            # The Colt animation only keys the right arm. Its parent
                            # chain and standing legs come from the locomotion pose.
                            if combat and bone not in keyed and bone in idle:
                                q,offset=sample(idle[bone],0)
                                if offset is not None:p=offset.copy()
                            if bone in keyed:
                                q,offset=sample(keyed[bone],duration*u)
                                if offset is not None:
                                    p=offset.copy()
                                    if bone==0:p.y-=keyed[0][0][2].y+(keyed[0][-1][2].y-keyed[0][0][2].y)*u
                            mat=Matrix.Translation(p) @ q.to_matrix().to_4x4()
                            world.append(world[fr.parent] @ mat if fr.parent>=0 else mat)
                            if bone in indices:palette[indices[bone]]=world[-1]
                        pts.append(np.einsum('bij,bvj->vi',np.asarray(palette)[:,:3,:],local))
                    pts=np.asarray(pts);pts[:,:,2]-=pts[:,:,2].min()
                    encoded=np.rint(64*pts)
                    if np.max(np.abs(encoded))>32767:raise ValueError(clip["name"])
                    if combat and package in aim_ticks:
                        # Both standing fire sequences keep the head above the hips and feet.
                        if np.any(np.ptp(pts[:,:,2],axis=1)<1.5):
                            raise ValueError(f"{package} standing fire collapsed below 1.5 m")
                        frame=min(count-1,round(aim_ticks[package]*(count-1)/(duration*30)))
                        aim_poses.append((package,encoded[frame].astype(int)))
                    dst.write(encoded.astype('<i2').tobytes())
                    dst.write(bytes(-dst.tell()%2048))
                    playable+=1
            print("{%s,%s,%d,%d,%d},"%(json.dumps(package),json.dumps(clip["name"]),sector,count,min(65535,max(1,round(duration*60)))),file=header)
        print("};",file=header)
        if combat:
            assert [name for name,_ in aim_poses]==["colt45","shotgun"]
            print("static const struct Point aim_poses[][COUNT(preview_points)]={",file=header)
            for name,pose in aim_poses:
                print("{",file=header)
                for x,y,z in pose:print(f"{{{x},{y},{z},0}},",file=header)
                print("},",file=header)
            print("};",file=header)
            print("static const struct {unsigned short vertex;unsigned char weight,left;} aim_arm[]={",file=header)
            for side in ("r","l"):
                bones=[indices[names[side+" "+part]] for part in ("upperarm","forearm","hand","finger")]
                for vertex,w in enumerate(weights[:,bones].sum(axis=1)):
                    if w>=1/255:print(f"{{{vertex},{round(w*255)},{int(side=='l')}}},",file=header)
            print("};",file=header)
    print("Tommy-compatible previews:",playable)
