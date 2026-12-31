"""Pack exterior retail light placements and intact traffic signal geometry."""
from bisect import bisect_right
import ctypes
import json
from pathlib import Path
import sqlite3
import sys

import numpy as np

root = Path(__file__).resolve().parents[1]
out = root / "build/disc"
sys.path.insert(0, str(root / ".deps/DragonFF"))
from gtaLib.dff import dff


# Reduce each material independently so the mast, arm and lens housing
# survive as the small connected components of the original L0 model.
simplify = ctypes.CDLL(str(out / "meshopt.dylib")).meshopt_simplify
pointer = ctypes.c_void_p
size = ctypes.c_size_t
simplify.argtypes = [pointer,pointer,size,pointer,size,size,size,ctypes.c_float,ctypes.c_uint,pointer]
simplify.restype = size

def signal_geometry(geom, matrix, omit, vertex_map, reduce_model):
    src, remap = np.unique([point(matrix,v) for v in geom.vertices], axis=0, return_inverse=True)
    positions = np.ascontiguousarray(src, dtype=np.float32)
    remap = remap.reshape(-1)
    faces = []
    for material in range(len(geom.materials)):
        original = [t for t in geom.triangles if t.material == material and vertex_map[t.a] not in omit]
        indices = np.array([[remap[t.a],remap[t.b],remap[t.c]] for t in original], dtype=np.uint32)
        if not len(indices):
            continue
        reduced = np.empty_like(indices)
        count = simplify(reduced.ctypes.data,indices.ctypes.data,indices.size,positions.ctypes.data,
                         len(src),12,min(indices.size,max(12,indices.size//5//3*3)),0.004,0,None)
        if not reduce_model:reduced=indices;count=indices.size
        for tri in reduced.reshape(-1)[:count].reshape(-1,3):
            colors = [geom.prelit_colors[i][:3] for i in np.flatnonzero(np.isin(remap,tri))]
            shade = np.rint(np.mean(colors,axis=0)).astype(int)
            if material:shade = np.maximum(22,shade//3)
            faces.append((tri,shade))
    used, lookup = np.unique([tri for tri,_ in faces],return_inverse=True)
    return src[used],list(zip(lookup.reshape(-1,3),[shade for _,shade in faces]))


def triangular_shafts(geom, matrix, name):
    """Replace elongated shaft components, preserving the individual lamp housings."""
    points, remap = np.unique([point(matrix,v) for v in geom.vertices],axis=0,return_inverse=True)
    remap=remap.ravel()
    neighbors=[set() for _ in points]
    for t in geom.triangles:
        ids=remap[[t.a,t.b,t.c]]
        for k in ids:neighbors[k].update(ids)
    omit=set()
    tubes=[]
    seen=set()
    for i in range(len(points)):
        if i in seen:continue
        component={i};stack=[i]
        while stack:
            extra=neighbors[stack.pop()]-component
            stack.extend(extra);component.update(extra)
        seen.update(component)
        v=points[list(component)]
        extent=np.ptp(v,axis=0);axis=int(np.argmax(extent))
        if name not in ("mtraffic1","mtraffic2","mlamppost") or extent[axis]<110 or np.max(np.delete(extent,axis))>45:continue
        ends=[]
        for sign in (-1,1):
            distance=sign*v[:,axis]
            end=v[distance>=distance.max()-min(8,extent[axis]//8)]
            center=(end.max(axis=0)+end.min(axis=0))/2
            radius=max(2,np.max(np.delete(np.ptp(end,axis=0),axis))/2)
            ring=[]
            for k in range(3):
                delta=np.zeros(3);angle=2*np.pi*k/3
                delta[(axis+1)%3]=radius*np.cos(angle);delta[(axis+2)%3]=radius*np.sin(angle)
                ring.append(tuple(np.rint(center+delta).astype(int)))
            ends.append(ring)
        tubes.append(ends);omit.update(component)
    vertices,faces=signal_geometry(geom,matrix,omit,remap,reduce_model=name in ("mtraffic1","mtraffic2","mlamppost"))
    vertices=list(vertices)
    for low,high in tubes:
        base=len(vertices);vertices.extend(low+high)
        for k,brightness in enumerate((90,112,132)):
            a=base+k;b=base+(k+1)%3
            for tri in ((a,b,b+3),(a,b+3,a+3)):
                faces.append((tri,(brightness,brightness,brightness)))
    return vertices,faces

def clump(blob):
    model = dff()
    model.load_memory(blob)
    return model.clumps[0]


def transforms(model):
    result = []
    for frame in model.frame_list:
        matrix = np.eye(4)
        matrix[:3, :3] = np.array(frame.rotation_matrix).T
        matrix[:3, 3] = frame.position
        result.append(result[frame.parent] @ matrix if frame.parent >= 0 else matrix)
    return result


def point(matrix, xyz):
    return tuple(np.rint((matrix @ [*xyz, 1])[:3] * 64).astype(int))


def row(values):
    return "{" + ",".join(map(str, values)) + "}"


db = sqlite3.connect(root / "build/world/vice-city.db")
origin = (*db.execute("select x,y from placements where model='od_clevelander_dy'").fetchone(), 9.697433472)
exterior = {seq for seq, in db.execute("select seq from placements where interior in (0,-1,13) and lower(model) not like 'lod%'")}
lights = json.loads((out / "lights.json").read_text())
# The collision exporter writes post origins in sorted fixed-point world coordinates.
post_rows = (out/"posts.h").read_text().split(" posts[]={",1)[1].split("};",1)[0]
post_at = {tuple(map(int,line.strip().strip("{},").split(",")[:3])):i
           for i,line in enumerate(post_rows.strip().splitlines())}
# Bound the runtime cache by the most origins inside any 168 m X window.
post_x = sorted(int(row[1:].split(",",1)[0]) for row in post_rows.strip().splitlines())
capacity = max((bisect_right(post_x,x+168*64)-i for i,x in enumerate(post_x)),default=1)
(out/"post_window.h").write_text(f"enum {{ POST_WINDOW_CAPACITY = {capacity} }};\n")
post_for_seq = {}
for seq,x,y,z in db.execute("select seq,x,y,z from placements where model in ('lamppost1','lamppost2','lamppost3','mlamppost','mtraffic1','mtraffic2')"):
    key = tuple(round((coord-base)*64) for coord,base in zip((x,y,z),origin))
    if key in post_at:
        post_for_seq[seq] = post_at[key]
placements = set()
for seq, x, y, z, *effect in lights["placed"]:
    mode = int(effect[12])
    if seq in exterior and mode != 12:
        placements.add((round((x-origin[0])*4), round((y-origin[1])*4), round((z-origin[2])*64),
                        *map(int, effect[:3]), mode, min(255,round(float(effect[7]))),
                        max(8,min(64,round(float(effect[9])*16))),post_for_seq.get(seq,65535)))

with (out / "city_lights.h").open("w") as header:
    def line(s):
        print(s, file=header)

    styles = sorted({lamp[3:-1] for lamp in placements})
    style_index = {style: i for i, style in enumerate(styles)}
    assert len(styles) <= 65536
    line("static const struct LampStyle {unsigned char r,g,b,mode,range,radius;} lamp_styles[]={")
    for style in styles:
        line(row(style) + ",")
    line("};")
    line("static const struct CityLamp {short x,y,z;unsigned short post,style;} city_lamps[]={")
    for lamp in sorted(placements):
        line(row((*lamp[:3], lamp[-1], style_index[lamp[3:-1]])) + ",")
    line("};")
    signals = []
    fixtures=[("lamppost1",0),("lamppost2",0),("lamppost3",0),("mlamppost",0),("mtraffic1",428),("mtraffic2",394)]
    for name, model_id in fixtures:
        model = clump(db.execute("select data from assets where name=?", (name+".dff",)).fetchone()[0])
        atom = next(a for a in model.atomic_list if model.frame_list[a.frame].name.lower().endswith("_l0"))
        matrix = transforms(model)[atom.frame]
        geom = model.geometry_list[atom.geometry]
        verts, faces = triangular_shafts(geom,matrix,name)
        line("static const struct Point signal_" + name + "_v[]={")
        for v in verts:
            line(row((*v,0))+",")
        line("};")
        line("static const struct Face signal_" + name + "_f[]={")
        for face,shade in faces:
            line("{"+row(face)+","+row(shade)+",253,0},")
        line("};")
        if not model_id:continue
        lamps = [point(matrix,list(map(float,r[1:4]))) for r in lights["definitions"] if int(r[0])==model_id and int(r[16])==12]
        assert len(lamps)==6
        signals.append([lamps[i] for i in ([0,1,2,3,4,5] if model_id==428 else [0,3,1,4,2,5])])
    line("static const struct Mesh signal_meshes[]={")
    for name,_ in fixtures:
        v="signal_"+name+"_v"; f="signal_"+name+"_f"
        line("{"+f"{v},{f},COUNT({v}),COUNT({f})"+"},")
    line("};")
    line("static const struct Point signal_bulbs[2][6]={")
    for points in signals:line(row([row((*p,0)) for p in points])+",")
    line("};")
    files=json.loads((out/"actors.json").read_text())["files"]
    line("static const struct Point vehicle_bulbs[3][3]={")
    with (out/"ACTORS.BIN").open("rb") as bank:
        for name in ("infernus","taxi","sentinel"):
            chunk=files[name+".dff"];bank.seek(chunk["offset"])
            model=clump(bank.read(chunk["size"]))
            frames=dict(zip([f.name for f in model.frame_list],transforms(model)))
            line(row([row((*point(frames[n],(0,0,0)),0)) for n in ("headlights","taillights","wheel_rf_dummy")])+",")
    line("};")
