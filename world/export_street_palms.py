"""Keep retail veg_palm04 geometry visible beside its collision trunk at street level."""
from pathlib import Path
import bpy
import numpy as np

out=Path(__file__).resolve().parents[1]/"build/disc/street_palms.h"
origin=np.array([216.6577148,-1275.393677,9.697433472])
objects=[o for o in bpy.context.visible_objects if o.type=="MESH" and o.data.name.lower()=="veg_palm04" and "ipl_seq" in o]
import sys
sys.path.insert(0,str(Path(__file__).resolve().parent))
from palm_trunks import triangular_palm
mesh=triangular_palm(objects[0].data)
mesh.calc_loop_triangles()
verts=np.array([v.co[:] for v in mesh.vertices])
used=sorted({k for t in mesh.loop_triangles if mesh.materials[t.material_index].name.startswith("kbtree3_test") for k in t.vertices})
remap={k:i for i,k in enumerate(used)}
with out.open("w") as h:
    print("static const struct Point street_palm_points[]={",file=h)
    for x,y,z in np.rint(verts[used]*64).astype(int):print(f"{{{x},{y},{z},0}},",file=h)
    print("};\nstatic const struct Face street_palm_faces[]={",file=h)
    for tri in mesh.loop_triangles:
        idx=list(tri.vertices)
        # The canopy is cutout foliage in the streamed scene. Retain only the
        # solid trunk here, which the cell simplifier can collapse entirely.
        if not mesh.materials[tri.material_index].name.startswith("kbtree3_test"):continue
        shade=round(96+18*tri.normal.x+10*tri.normal.y)
        print("{{%d,%d,%d},{%d,%d,%d},253,0},"%(*(remap[k] for k in idx),shade,shade-14,shade-30),file=h)
    print("};\nstatic const struct Mesh street_palm_mesh={street_palm_points,street_palm_faces,COUNT(street_palm_points),COUNT(street_palm_faces)};",file=h)
    print("static const struct {int x,y,z;short basis[3][3];} street_palms[]={",file=h)
    for o in sorted(objects,key=lambda o:o.matrix_world.translation.x):
        m=np.asarray(o.matrix_world)
        xyz=np.rint((m[:3,3]-origin)*64).astype(int)
        basis=np.rint(m[:3,:3]*4096).astype(int)
        print("{%d,%d,%d,{"%tuple(xyz)+",".join("{%d,%d,%d}"%tuple(row) for row in basis)+"}},",file=h)
    print("};",file=h)
