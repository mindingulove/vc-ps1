# /// script
# dependencies = ["numpy", "Pillow>=10,<13"]
# ///
"""Cull rest-mesh triangles facing away from the ordinary rear chase camera."""
import re
from itertools import product
from pathlib import Path
out=Path(__file__).resolve().parents[1]/"build/disc"
source=(out/"block.h").read_text()
def entries(name):
    body=source.split(" "+name+"[] = {",1)[1].split("};",1)[0]
    return [[int(v) for v in re.findall(r"-?\d+",row)] for row in body.splitlines() if "{" in row]
wheel_start=int(re.search(r"wheels\[\] = \{\s*\{[^}]*?,(\d+),\d+\}",(out/"contact.h").read_text())[1])
wheel_faces=[]
points=entries("car_points");faces=entries("car_faces");indices=[]
for i,face in enumerate(faces):
    if min(face[:3])>=wheel_start:
        wheel_faces.append(i);continue
    a,b,c=[points[j][:3] for j in face[:3]]
    u=[v-w for v,w in zip(b,a)];v=[y-x for y,x in zip(c,a)]
    n=[u[(j+1)%3]*v[(j+2)%3]-v[(j+1)%3]*u[(j+2)%3] for j in range(3)]
    if any(sum(n[j]*(eye[j]-a[j]) for j in range(3))>=0 for eye in product((-112,112),(-560,-245),(50,300))):
        indices.append(i)
from face_groups import face_groups,write_groups
indices,groups=face_groups(points,faces,indices)
groups.append((0,0,0,len(indices),len(wheel_faces),0));indices.extend(wheel_faces)
with (out/"rear_faces.h").open("w") as f:
    print("static const unsigned short rear_faces[]={"+",".join(map(str,indices))+"};",file=f)
    write_groups(f,"rear_groups",groups)
    wheel_set=set(wheel_faces)
    all_faces,all_groups=face_groups(points,faces,(i for i in range(len(faces)) if i not in wheel_set))
    all_groups.append((0,0,0,len(all_faces),len(wheel_faces),0))
    all_faces.extend(wheel_faces)
    print("static const unsigned short all_car_faces[]={"+",".join(map(str,all_faces))+"};",file=f)
    starts=[int(v) for v in re.findall(r"\{-?\d+,-?\d+,-?\d+,(\d+),\d+\}",(out/"contact.h").read_text().split("wheels[] = {")[1])]
    wheel_offsets=[next(i for i in wheel_faces if min(faces[i][:3])>=v) for v in starts]+[len(faces)]
    assert wheel_faces==list(range(wheel_offsets[0],len(faces))) and len(wheel_offsets)==5
    for k in range(4):
        end=starts[k+1] if k<3 else len(points)
        assert all(starts[k]<=v<end for face in faces[wheel_offsets[k]:wheel_offsets[k+1]] for v in face[:3])
    print("static const unsigned short wheel_face_offsets[]={"+",".join(map(str,wheel_offsets))+"};",file=f)
    write_groups(f,"all_car_groups",all_groups)
from chase_lod import write_chase_lod
write_chase_lod(out,points,faces,wheel_offsets)
print(len(indices),"rear chase candidates of",len(faces))

# Reindex resident geometry into small groups with conservative visibility bounds.
# The original car arrays keep their vertex IDs for suspension and deformation.
from collections import defaultdict
from street_lod import simplify
with (out/'resident_batches.h').open('w') as hdr:
    rows=[]
    for name in ('hotel','road','palm0','palm1'):
        pts=entries(name+'_points');groups=defaultdict(list)
        original=entries(name+'_faces')
        lod=simplify(name,pts,original) if name in ('hotel','road') else dict(enumerate(original))
        for i,face in enumerate(original):
            cell=tuple(sum(pts[j][k] for j in face[:3])//(3*12*64) for k in (0,1))
            groups[cell].append(i)
        for subset in groups.values():
            common=[original[i] for i in subset if lod.get(i)==original[i]]
            detail=[original[i] for i in subset if lod.get(i)!=original[i]]
            distant=[lod[i] for i in subset if i in lod and lod[i]!=original[i]]
            remap={j:k for k,j in enumerate(dict.fromkeys(j for face in common+distant for j in face[:3]))}
            low_points=len(remap)
            faces=[]
            for face in common+detail+distant:
                faces.append([remap.setdefault(j,len(remap)) for j in face[:3]]+face[3:])
            vs=[pts[j] for j in remap];batch=len(rows)
            print(f'static const struct Point resident_v{batch}[]={{',file=hdr)
            for v in vs:print('{%d,%d,%d},'%tuple(v[:3]),file=hdr)
            print(f'}};\nstatic const struct Face resident_f{batch}[]={{',file=hdr)
            for f in faces:print('{{%d,%d,%d},{%d,%d,%d,%d,%d,%d},%d,%d},'%tuple(f),file=hdr)
            print('};',file=hdr)
            bounds=[fn(p[k] for p in vs) for fn in (min,max) for k in (0,1)]
            rows.append((batch,len(vs),len(subset),*bounds,int(name=='road'),len(common),len(distant),low_points))
        if name=="hotel":
            print(f"#define RESIDENT_HOTEL_BATCHES {len(rows)}",file=hdr)
    print('static const struct {struct Mesh m;short x0,y0,x1,y1,ground,common,extra,low_points;} resident[]={',file=hdr)
    for i,n,f,x,y,xx,yy,g,common,extra,low in rows:
        print(f'{{{{resident_v{i},resident_f{i},{n},{f}}},{x},{y},{xx},{yy},{g},{common},{extra},{low}}},',file=hdr)
    print('};',file=hdr)
