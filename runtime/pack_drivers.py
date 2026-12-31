"""Pack the retail seated pose and front-seat anchors for PS1 traffic."""
from retail_path import retail_dir
from pathlib import Path
import json
import re
import struct
import sys
import numpy as np

root = Path(__file__).resolve().parents[1]
out = root/"build/disc"
sys.path.insert(0,str(root/".deps/DragonFF"))
from gtaLib.dff import dff

header = (out/"player.h").read_text()
count = int(re.search(r"player_poses\[\]\[(\d+)\]",header)[1])
sector = int(re.search(r'\{"ped","CAR_sit",(\d+),', (out/"clip_list.h").read_text())[1])
with (out/"POSES.BIN").open("rb") as bank:
    bank.seek(sector*2048)
    pose = np.frombuffer(bank.read(count*6),"<i2").reshape(-1,3)
# Feet and lower legs are concealed by the floor and dashboard.
# Keep the head distinct at native resolution, even from the rear camera.
head = pose[:,2]>=50
skin = list(map(int,re.search(r"player_skin\[4096\][^=]*=\s*\{([^}]*)",header)[1].strip().strip(",").split(",")))
def seated_mesh(head_cell, body_cell):
    size = np.where(head[:,None],head_cell,body_cell)
    cells = np.column_stack((head,(pose.astype(int)+size//2)//size))
    _, groups = np.unique(cells,axis=0,return_inverse=True)
    groups = groups.ravel()
    vertices = np.array([np.rint(pose[groups==i].mean(axis=0)).astype(int)
                         for i in range(groups.max()+1)])
    faces = []
    traffic_faces = []
    seen = set()
    referenced = {}
    for ids,uv in re.findall(r"\{\{([\d,]+)\},\{([\d,]+)\},255,\d+\}",header.split("player_faces[]={")[1].split("};")[0]):
        original = list(map(int,ids.split(",")))
        ids = tuple(groups[original])
        if pose[original,2].max()<25 or len(set(ids))<3 or tuple(sorted(ids)) in seen:
            continue
        seen.add(tuple(sorted(ids)))
        ids = tuple(referenced.setdefault(v,len(referenced)) for v in ids)
        coords = np.array(list(map(int,uv.split(",")))).reshape(3,2)
        x,y = np.rint(coords.mean(axis=0)).astype(int)%64
        pixel = skin[y*64+x]
        rgb = [((pixel>>k)&31)*8 for k in (0,5,10)]
        if rgb[1]>rgb[0] and rgb[2]>rgb[0]:
            rgb = [rgb[1]*2//5,rgb[1]//2,rgb[2]*2//3]
        traffic_faces.append("{{%s},{%d,%d,%d},253,0}" % (",".join(map(str,ids)),*rgb))
        faces.append("{{%s},{%s},255,116}" % (",".join(map(str,ids)),uv))
    assert faces
    return vertices[list(referenced)], faces, traffic_faces
archive = retail_dir(root)/"models"
entries = {name.split(b"\0")[0].decode().lower():(sector,size) for sector,size,name in
           struct.iter_unpack("<II24s",(archive/"gta3.dir").read_bytes())}
with (out/"drivers.h").open("w") as h,(archive/"gta3.img").open("rb") as bank:
    for prefix, head_size, body_size in (("",[4,4,4],[12,12,10]),("moving_",[9,9,9],[18,18,18])):
        vertices,faces,traffic_faces=seated_mesh(head_size,body_size)
        print(f"static const struct Point {prefix}driver_points[]={{",file=h)
        for x,y,z in vertices:print("{%d,%d,%d,0},"%(x,y,z-20),file=h)
        print("};\nstatic const struct Face "+prefix+"driver_faces[]={"+",".join(faces)+"};",file=h)
        print("static const struct Face "+prefix+"npc_driver_faces[]={"+",".join(traffic_faces)+"};",file=h)
        print(f"{prefix or 'full_'}driver: {len(faces)} triangles")
    print("static const struct {short x,y,z,valid;} driver_seats[]={",file=h)
    for car in json.loads((out/"vehicle-catalog.json").read_text())["cars"]:
        start,length=entries[car["model"]+".dff"]
        bank.seek(start*2048)
        obj=dff()
        obj.load_memory(bank.read(length*2048))
        transforms=[]
        seat=[0,0,0,0]
        for frame in obj.clumps[0].frame_list:
            m=np.eye(4)
            m[:3,:3]=np.asarray(frame.rotation_matrix).T
            m[:3,3]=frame.position
            if frame.parent>=0:m=transforms[frame.parent]@m
            transforms.append(m)
            if frame.name=="ped_frontseat":
                x,y,z=np.rint(m[:3,3]*64).astype(int)
                seat=[-abs(x),y,z,1]
        print("{%d,%d,%d,%d},"%tuple(seat),file=h)
    print("};",file=h)
