"""Pack retail distant car meshes into sector-aligned PS1 geometry records."""
import ctypes
from types import SimpleNamespace
import json
import struct
import sys
from retail_path import retail_dir
from pathlib import Path

import numpy as np


root = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(root / ".deps/DragonFF"))
from gtaLib.dff import dff
from gtaLib.txd import txd

out = root / "build/disc"
catalog = json.loads((out / "vehicle-catalog.json").read_text())
archive = retail_dir(root) / "models"
entries = {name.split(b"\0")[0].decode().lower(): (offset, size)
           for offset, size, name in struct.iter_unpack("<II24s", (archive/"gta3.dir").read_bytes())}


simplify = ctypes.CDLL(str(out/"meshopt.dylib")).meshopt_simplify
ptr, size = ctypes.c_void_p, ctypes.c_size_t
simplify.argtypes = [ptr,ptr,size,ptr,size,size,size,ctypes.c_float,ctypes.c_uint,ptr]
simplify.restype = size


def reduce_panel(g, coords, budget):
    # Collapse connected edges within this panel. Disconnected doors, glass and
    # fenders must never share a vertex merely because they are close in space.
    positions, remap = np.unique(np.rint(coords*64),axis=0,return_inverse=True)
    positions = np.ascontiguousarray(positions,dtype=np.float32)
    src = np.array([(t.a,t.b,t.c) for t in g.triangles])
    indices = np.ascontiguousarray(remap.ravel()[src],dtype=np.uint32)
    reduced = np.empty_like(indices)
    count = simplify(reduced.ctypes.data,indices.ctypes.data,indices.size,
                     positions.ctypes.data,len(positions),12,min(indices.size,3*budget),1.0,0,None)
    src_pts = positions[indices]
    mid = src_pts.mean(axis=1)
    normals = np.cross(src_pts[:,1]-src_pts[:,0],src_pts[:,2]-src_pts[:,0])
    normals /= np.maximum(1e-8,np.linalg.norm(normals,axis=1))[:,None]
    faces=[]
    for tri in reduced.ravel()[:count].reshape(-1,3):
        pts=positions[tri]
        n=np.cross(pts[1]-pts[0],pts[2]-pts[0])
        n/=max(1e-8,np.linalg.norm(n))
        costs=np.linalg.norm(mid-pts.mean(axis=0),axis=1)+(1-normals@n)*40
        ref=np.argmin(costs)
        material=g.triangles[ref].material
        corners=[]
        for vertex in tri:
            rows,cols=np.where(indices==vertex)
            best=np.argmin(costs[rows]+[1000*(g.triangles[i].material!=material) for i in rows])
            corners.append(src[rows[best],cols[best]])
        faces.append(SimpleNamespace(a=corners[0],b=corners[1],c=corners[2],material=material))
    return faces


wheel_names={}
for line in (retail_dir(root,"vehicle-source")/"data/default.ide").read_text(encoding="latin1").splitlines():
    row=[v.strip() for v in line.split(",")]
    if len(row)>1 and row[0].isdigit() and row[1].startswith("wheel_"):
        wheel_names[int(row[0])]=row[1]
metadata=json.loads((out/"actors.json").read_text())["files"]
with (out/"ACTORS.BIN").open("rb") as bank:
    def asset(name):
        entry=metadata[name]
        bank.seek(entry["offset"])
        return bank.read(entry["size"])
    wheel_file=dff()
    wheel_file.load_memory(asset("generic/wheels.dff"))
    wc=wheel_file.clumps[0]
    rims={wc.frame_list[a.frame].name:wc.geometry_list[a.geometry] for a in wc.atomic_list}
    wd=txd()
    wd.load_memory(asset("generic/wheels.txd"))
    wheel_images={t.name.lower():np.frombuffer(t.to_rgba(0),dtype=np.uint8).reshape(t.height,t.width,4) for t in wd.native_textures}

def geometry(model, images, car, detail=1550, preserve=True, shell=False, emergency=False):
    roster = detail>300 and not emergency
    transforms = []
    for frame in model.frame_list:
        transform = np.eye(4)
        transform[:3, :3] = np.asarray(frame.rotation_matrix).T
        transform[:3, 3] = frame.position
        transforms.append(transforms[frame.parent] @ transform if frame.parent >= 0 else transform)
    atoms = [a for a in model.atomic_list if not any(tag in model.frame_list[a.frame].name.lower()
             for tag in ("_vlo","_dam","extra","wheel"))]
    if shell:
        atoms = [a for a in model.atomic_list if model.frame_list[a.frame].name.endswith("_vlo")]
        if not atoms:
            return None
    patrol = emergency and car["model"]=="police"
    if emergency and not patrol:
        exterior = [a for a in model.atomic_list if model.frame_list[a.frame].name.endswith("_vlo")]
        if exterior:
            atoms = exterior
    if not atoms:
        atoms = list(model.atomic_list)
    pieces = []
    panels=set()
    for atom in atoms:
        g = model.geometry_list[atom.geometry]
        coords = np.asarray(g.vertices) @ transforms[atom.frame][:3,:3].T + transforms[atom.frame][:3,3]
        pieces.append((g,coords))
        if model.frame_list[atom.frame].name.startswith(("door_","bonnet_","boot_","wing_","bump_","windscreen_")):
            panels.add(id(coords))
    wheel=rims.get(wheel_names.get(car["wheel"],"")+("_l0" if roster or patrol else "_l1"))
    images.update(wheel_images)
    anchors={}
    if wheel is not None:
        for frame,transform in zip(model.frame_list,transforms):
            if frame.name in ("wheel_lf_dummy","wheel_rf_dummy","wheel_lb_dummy","wheel_rb_dummy"):
                flip=-1 if frame.name.startswith("wheel_l") else 1
                coords=np.asarray(wheel.vertices)*[flip,flip,1]*car["scale"]+transform[:3,3]
                anchors[id(coords)]=tuple(np.rint(transform[:3,3]*64).astype(int))
                pieces.append((wheel,coords))
    if patrol:
        if len(anchors)!=4:
            raise ValueError("Patrol model requires four retail wheel anchors")
        pieces.sort(key=lambda part:part[0] is not wheel)
    total=sum(len(g.triangles) for g,_ in pieces)
    emitted=set()
    ranges=[]
    atlas = np.zeros((32,64), dtype="<u2")
    slots = detailed_slots[-1].copy() if shell else {}
    points, faces = {}, bytearray()
    for g,coords in pieces:
        verts=[tuple(v) for v in np.rint(coords*64).astype(int)]
        if not len(g.triangles):continue
        panel=128 if id(coords) in panels else 0
        start=len(points)
        budget=max(4,round(detail*len(g.triangles)/total))
        if shell:
            limit=12 if g is wheel else 180
            triangles=g.triangles if len(g.triangles)<=limit else reduce_panel(g,coords,limit)
        elif patrol and g is not wheel and len(g.triangles)>budget:
            # A door badge, its painted panel and its window occupy nearly
            # the same plane. Simplify each material independently so that
            # no collapsed triangle can bridge those surfaces.
            triangles=[]
            for material in sorted({t.material for t in g.triangles}):
                part=[t for t in g.triangles if t.material==material]
                mat=g.materials[material]
                name=mat.textures[0].name.lower() if mat.textures else ""
                keep=max(2,round(budget*len(part)/len(g.triangles)))
                if len(part)<=keep or name in ("policedecals64","vcpdbadge4bit64") or mat.color[3]<240:
                    triangles.extend(part)
                else:
                    triangles.extend(reduce_panel(SimpleNamespace(triangles=part),coords,keep))
        elif g is wheel or total<=detail or (preserve and roster and total<=2200):
            triangles=g.triangles
        else:
            triangles=reduce_panel(g,coords,budget)
        for t in triangles:
            tri=tuple(sorted((verts[t.a],verts[t.b],verts[t.c])))
            if len(set(tri))<3:continue
            if patrol:
                tri=(tri,g.materials[t.material].textures[0].name if g.materials[t.material].textures else tuple(g.materials[t.material].color))
            if tri in emitted:continue
            emitted.add(tri)
            ids=[points.setdefault((verts[i],start if g is wheel else -1),len(points)) for i in (t.a,t.b,t.c)]
            mat = g.materials[t.material]
            rgb = mat.color[:3]
            # Retail glass has per-material alpha. Carry it through both car LODs.
            texture_name = mat.textures[0].name.lower() if mat.textures else ""
            if texture_name in ("white128a", "whitea128") or (0 < mat.color[3] < 240 and ("glass" in texture_name or not texture_name)):
                faces.extend(struct.pack("<3H8B",*ids,20,29,35,0,0 if shell else 231,0,253,panel))
                continue
            paint = {(60,255,0):1, (255,0,175):2}.get(tuple(rgb),0)
            if paint:
                pair = car["colors"][0] if car["colors"] else (1,1)
                rgb = (255,255,255) if roster or shell else catalog["palette"][pair[paint-1]]
            img = images.get(mat.textures[0].name.lower()) if mat.textures else None
            if img is not None and g.uv_layers and all(np.isfinite(g.uv_layers[0][i]).all() for i in (t.a,t.b,t.c)):
                uv = np.mean([g.uv_layers[0][i] for i in (t.a,t.b,t.c)], axis=0) % 1
                pixel = img[int(uv[1]*img.shape[0]),int(uv[0]*img.shape[1]),:3]
                rgb = np.asarray(rgb)*pixel/255
            normal = np.cross(coords[t.b]-coords[t.a], coords[t.c]-coords[t.a])
            normal /= max(np.linalg.norm(normal), 1e-8)
            light = .72 + .25*abs(normal[2]) + .05*normal[0]
            if img is not None and g.uv_layers and all(np.isfinite(g.uv_layers[0][i]).all() for i in (t.a,t.b,t.c)):
                key = (mat.textures[0].name,tuple(mat.color))
                if not shell and key not in slots and len(slots)<8:
                    slot = slots[key] = len(slots)
                    tint = mat.color[:3]
                    if tint in ((60,255,0),(255,0,175)):
                        tint = (255,255,255) if roster or shell else catalog["palette"][pair[paint-1]]
                    pixels=(np.array([[img[y*img.shape[0]//16:max(y*img.shape[0]//16+1,(y+1)*img.shape[0]//16),x*img.shape[1]//16:max(x*img.shape[1]//16+1,(x+1)*img.shape[1]//16),:3].mean(axis=(0,1)) for x in range(16)] for y in range(16)]).astype(int)*tint//255)>>3
                    ox,oy = (slot%4)*16,(slot//4)*16
                    tile = 32768 | pixels[:,:,0] | pixels[:,:,1]<<5 | pixels[:,:,2]<<10
                    if emergency:
                        # Preserve transparent areas around the livery decals.
                        alpha=img[np.arange(16)*img.shape[0]//16][:,np.arange(16)*img.shape[1]//16,3]
                        tile=np.where(alpha<96,0,tile)
                    atlas[oy:oy+16,ox:ox+16] = tile
                if key in slots:
                    slot = slots[key]
                    uv = np.array([g.uv_layers[0][i] for i in (t.a,t.b,t.c)])
                    uv = np.clip(uv-np.floor(uv.min(axis=0)+1e-6),0,1)
                    uv = np.rint(uv*15).astype(int)+[(slot%4)*16,224+(slot//4)*16]
                    faces.extend(struct.pack("<3H8B",*ids,*uv.flatten(),112,min(127,round(light*128))|panel))
                    continue
            rgb = np.clip(np.rint(np.asarray(rgb)*light),0,255).astype(int)
            faces.extend(struct.pack("<3H8B",*ids,*rgb,paint,0,0,253,panel))
        if g is wheel:ranges.append((*anchors[id(coords)],start,len(points)-start))
    if roster and preserve and (len(points)>1400 or 8+8*len(points)+len(faces)>20*2048):
        return geometry(model,images,car,detail,False)
    if roster:
        detailed_slots.append(slots)
        lamps={f.name:tuple(np.rint(m[:3,3]*64).astype(int)) for f,m in zip(model.frame_list,transforms)}
        tile_paints=[0]*8
        for (_,color),slot in slots.items():
            tile_paints[slot]={(60,255,0):1,(255,0,175):2}.get(color[:3],0)
        tile_meta.append(tile_paints)
        lift_meta.append(-min(p[2] for p,group in points))
        wheel_meta.append(ranges if len(ranges)==4 else [])
        light_meta.append([lamps.get(name,(0,0,0)) for name in ("headlights","taillights")])
    if shell:
        return list(points),faces,ranges
    assert points and faces
    return (struct.pack("<2I",len(points),len(faces)//14)
            + b"".join(struct.pack("<4h",*p,0) for p,group in points) + faces),atlas.tobytes()


with (archive/"gta3.img").open("rb") as source, (out/"CARS.BIN").open("wb") as bank, (out/"traffic-shells.bin").open("wb") as shells:
    index = []
    tile_meta=[]
    detailed_slots=[]
    lift_meta=[]
    wheel_meta=[]
    light_meta=[]
    for car in catalog["cars"]:
        offset, size = entries[car["model"]+".dff"]
        source.seek(offset*2048)
        model = dff()
        model.load_memory(source.read(size*2048))
        images = {}
        entry = entries.get(car["txd"]+".txd")
        if entry:
            source.seek(entry[0]*2048)
            dic = txd()
            dic.load_memory(source.read(entry[1]*2048))
            for tex in dic.native_textures:
                images[tex.name.lower()] = np.frombuffer(tex.to_rgba(0),dtype=np.uint8).reshape(tex.height,tex.width,4)
        record, atlas = geometry(model.clumps[0],images,car)
        shell=geometry(model.clumps[0],images,car,255,shell=True)
        payload=bytearray()
        if shell:
            points,faces,ranges=shell
            if len(points)<=240 and len(faces)<=320*14:
                source_count=struct.unpack_from("<I",record)[0]
                source_xyz=np.frombuffer(record,"<i2",count=source_count*4,offset=8).reshape(-1,4)[:,:3].astype(int)
                wheels=wheel_meta[-1]
                body_end=wheels[0][3] if wheels else source_count
                payload.extend(struct.pack("<2H",len(points),len(faces)//14))
                for pos,group in points:
                    bounds=next(((w[3],w[3]+w[4]) for r,w in zip(ranges,wheels) if group==r[3]),(0,body_end))
                    start,end=bounds
                    delta=source_xyz[start:end]-pos
                    source_id=start+int((delta*delta).sum(axis=1).argmin())
                    payload.extend(struct.pack("<3hH",*pos,source_id))
                payload.extend(faces)
        shells.write(struct.pack("<I",len(payload))+payload)
        if car["model"] in ("police","ambulan"):
            emer,skin=geometry(model.clumps[0],images,car,650 if car["model"]=="police" else 355,emergency=True)
            (out/(car["model"]+"-emergency.bin")).write_bytes(emer+skin)
        sectors = (len(record)+2047)//2048
        index.append((car["model"],bank.tell()//2048,sectors))
        bank.write(record)
        bank.write(bytes(sectors*2048-len(record)))
        bank.write(atlas)
(out/"car_index.h").write_text('static const struct {char name[12]; unsigned short sector,count;} car_index[]={\n'
    + ''.join('{"%s",%d,%d},\n'%entry for entry in index) + '};\n')
def rows(values):
    return "{"+",".join("{"+",".join(map(str,v))+"}" for v in values)+"}"
with (out/"roster_parts.h").open("w") as parts:
    def array(name,values):
        print("static const unsigned char "+name+"="+rows(values)+";",file=parts)
    array("roster_tile_paints[][8]",tile_meta)
    array("retail_palette[][3]",catalog["palette"])
    combinations=[]
    spans=[]
    for car in catalog["cars"]:
        pairs=car["colors"] or [(1,1)]
        spans.append((len(combinations),len(pairs)))
        combinations.extend(pairs)
    print("static const unsigned short paint_spans[][2]="+rows(spans)+";",file=parts)
    array("paint_pairs[][2]",combinations)
    print("static const short roster_lift[]={"+",".join(map(str,lift_meta))+"};",file=parts)
    print("static const struct Wheel roster_wheels[][4]={",file=parts)
    for group in wheel_meta:print(rows(group or [(0,0,0,0,0)])+",",file=parts)
    print("};\nstatic const struct Point roster_bulbs[][2]={",file=parts)
    for group in light_meta:print(rows(group)+",",file=parts)
    print("};",file=parts)
print(len(index),"vehicle meshes packed,", (out/"CARS.BIN").stat().st_size,"bytes")
with (out/"roster_specs.h").open("w") as header:
    print("static const struct CarSpec {short width,length,top,accel,brake,steer;unsigned char gears,boost;} car_specs[]={",file=header)
    for car in catalog["cars"]:
        h=car["handling"]
        values=[round(float(h[1])*32),round(float(h[2])*32),round(float(h[12])*52/240),round(float(h[13])*256/29),
                max(1,round(float(h[16])*5/11)),round(float(h[19])*256/30)]
        values.extend((int(h[11]),int(h[29],16)&3))
        assert 1<=values[-2]<=5
        print("{"+",".join(map(str,values))+"},",file=header)
    print("};",file=header)
# Keep one patrol mesh resident so dispatch does not interrupt car selection.
for vehicle, label in (("police","patrol"),("ambulan","ambulance")):
    name, sector, count = next(row for row in index if row[0]==vehicle)
    emergency=(out/(vehicle+"-emergency.bin")).read_bytes()
    record,bank_atlas=emergency[:-4096],emergency[-4096:]
    np_,nf=struct.unpack_from("<II",record)
    with (out/(label+"_mesh.h")).open("w") as h:
        lift=-min(p[2] for p in struct.iter_unpack("<4h",record[8:8+8*np_]))
        print(f"enum {{ {label}_ground_lift={lift} }};",file=h)
        print("static const struct Point "+label+"_points[]={",file=h)
        for p in struct.iter_unpack("<4h",record[8:8+8*np_]):
            print("{%d,%d,%d,%d},"%p,file=h)
        print("};\nstatic const struct Face "+label+"_faces[]={",file=h)
        for a,b,c,r,g,bv,v1,u2,v2,tex,shade in struct.iter_unpack("<3H8B",record[8+8*np_:8+8*np_+14*nf]):
            if tex==112:
                offset=0 if vehicle=="police" else 32
                uv=(r,g-224+offset,bv,v1-224+offset,u2,v2-224+offset)
                tex=40
            else:
                uv=(r,g,bv,0,0,0)
            print("{{%d,%d,%d},{%s},%d,%d},"%(a,b,c,",".join(map(str,uv)),tex,shade),file=h)
        print("};",file=h)

# Both responders stay resident. Share a single indexed page for their liveries.
pixels=np.concatenate([np.frombuffer((out/(v+"-emergency.bin")).read_bytes()[-4096:],"<u2")
                       for v in ("police","ambulan")])
rgb=np.stack([(pixels>>shift)&31 for shift in (0,5,10)],axis=1).astype(int)
groups=[np.arange(len(rgb))]
while len(groups)<15:
    k=max(range(len(groups)),key=lambda j:len(groups[j])*rgb[groups[j]].var(axis=0).max())
    indices=groups.pop(k)
    axis=rgb[indices].var(axis=0).argmax()
    groups.extend(np.array_split(indices[np.argsort(rgb[indices,axis])],2))
palette=np.array([rgb[g].mean(axis=0).round().astype(int) for g in groups])
colors=palette[((rgb[:,None]-palette)**2).sum(axis=2).argmin(axis=1)]
np.where(pixels==0,0,0x8000|colors[:,0]|colors[:,1]<<5|colors[:,2]<<10).astype("<u2").tofile(out/"emergency-skins.raw")
