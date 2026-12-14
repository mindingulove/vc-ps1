"""Resolve retail IDE light records against IPL placements and pack the demo lights."""
from pathlib import Path
import csv,json,sqlite3,sys
from mathutils import Quaternion,Vector

root=Path(__file__).resolve().parents[1]
game=Path(sys.argv[sys.argv.index("--")+1]);out=root/"build/disc"
db=sqlite3.connect(root/"build/world/vice-city.db")
origin=Vector(db.execute("select x,y,z from placements where model='od_clevelander_dy'").fetchone());origin.z=9.697433472
groups={};effects=[]
for path,data in db.execute("select path,data from sources where lower(path) like '%.ide'"):
    section=""
    for line in data.decode("cp1252").splitlines():
        line=line.partition("#")[0].strip()
        if "," not in line:
            if line:section=line.lower()
            continue
        if section!="2dfx":continue
        row=next(csv.reader([line],skipinitialspace=True));effects.append(row)
        if int(row[8])==0:groups.setdefault(int(row[0]),[]).append(row)
lights=[];near=[]
for seq,id_,name,x,y,z,sx,sy,sz,qx,qy,qz,qw in db.execute("select seq,model_id,model,x,y,z,sx,sy,sz,qx,qy,qz,qw from placements"):
    rot=Quaternion((qw,-qx,-qy,-qz))
    for r in groups.get(id_,()):
        pos=Vector((x,y,z))+rot @ Vector(tuple(float(v)*s for v,s in zip(r[1:4],(sx,sy,sz))))
        lights.append([seq,*pos,*r[4:]])
        loc=pos-origin
        if -30<loc.x<110 and -55<loc.y<140 and -1<loc.z<50 and not name.startswith('lod'):
            near.append((*[round(v*64) for v in loc],*map(int,r[4:7])))
raw=(game/"data/timecyc.dat").read_bytes()
rows=[list(map(float,line.partition("//")[0].split())) for line in raw.decode("cp1252").splitlines() if line.partition("//")[0].strip()]
assert len(rows)%24==0
(out/"TIMECYC.DAT").write_bytes(raw)
(out/"lights.json").write_text(json.dumps(dict(definitions=effects,placed=lights),separators=(",",":")))
with (out/"daylight_data.h").open("w") as f:
    print("static const unsigned char daylight[][24][6]={",file=f)
    for k in range(0,len(rows),24):
        print("{",file=f)
        for r in rows[k:k+24]:print("{%s},"%(",".join(str(int(v)) for v in r[15:18]+r[:3])),file=f)
        print("},",file=f)
    print("};\nstatic const struct Lamp lamps[]={",file=f)
    for row in dict.fromkeys(near):print("{%d,%d,%d,%d,%d,%d},"%row,file=f)
    print("};",file=f)
print(len(rows),"time records",len(lights),"placed lights",len(set(near)),"local")
