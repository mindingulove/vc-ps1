"""Compile the playable block's matching RenderWare collision dictionaries."""
from retail_path import retail_dir
from pathlib import Path
import math
import struct
import sys
from itertools import product
from mathutils import Vector
from mathutils.geometry import closest_point_on_tri
from mathutils.bvhtree import BVHTree

def models(root):
    sys.path.insert(0,str(root/".deps/DragonFF"))
    from gtaLib.col import coll
    base=retail_dir(root)/"models"
    index=base/"gta3.dir"
    sector,length=next((s,n) for s,n,k in struct.iter_unpack("<II24s",index.read_bytes())
                       if k.split(b"\0")[0].lower()==b"oceandrv.col")
    district=coll()
    with index.with_suffix(".img").open("rb") as img:
        img.seek(2048*sector)
        district.load_memory(img.read(length*2048))
    loaded={m.model_name:m for m in district.models}
    for name in ("generic","vehicles"):
        c=coll();c.load_file(base/"coll"/(name+".col"))
        loaded.update({m.model_name:m for m in c.models})
    return loaded

def polygons(model, transform):
    points=[transform @ Vector(v) for v in model.mesh_verts]
    polys=[(f.a,f.b,f.c) for f in model.mesh_faces]
    for box in model.boxes:
        start=len(points)
        points.extend(transform @ Vector(v) for v in product(*zip(box.min,box.max)))
        for a,b,c,d in [(0,1,3,2),(4,6,7,5),(0,4,5,1),(2,3,7,6),(0,2,6,4),(1,5,7,3)]:
            polys.extend([(start+a,start+b,start+c),(start+a,start+c,start+d)])
    return points,polys

def export(out, vehicle, solids):
    # A small XY bin contains only faces close enough to contact a moving body.
    # The PS1 tests their actual 3D geometry within the bin.
    bins={}; faces=[]; trunks=[]
    for kind,points,polys in solids:
        if kind>=3:
            # A retail trunk is one placed oriented box; retain it as a box.
            assert len(points)==8 and len(polys)==12
            center=sum(points,Vector((0,0,0)))/8
            edges=[points[k]-points[0] for k in (4,2,1)]
            trunks.append((center,edges,kind))
            continue
        for indices in polys:
            tri=[points[i] for i in indices]
            normal=(tri[1]-tri[0]).cross(tri[2]-tri[0])
            if normal.length < 0.001:continue
            normal.normalize()
            if max(p.z for p in tri)<0.45 or min(p.z for p in tri)>4.5:continue
            if abs(normal.z)>.8 and max(p.z for p in tri)<.75:continue
            coords=[[round(v*64) for v in p] for p in tri]
            axis=max(range(3),key=lambda i:abs(normal[i]))
            index=len(faces)
            faces.append((coords,[round(v*4096) for v in normal],axis,kind))
            # Bin centers represent a 2 m square. Include the car's swept hull
            # radius and half the bin diagonal in the distance bound.
            for x in range(math.floor((min(p.x for p in tri)-3.7)/2),math.floor((max(p.x for p in tri)+3.7)/2)+1):
                for y in range(math.floor((min(p.y for p in tri)-3.7)/2),math.floor((max(p.y for p in tri)+3.7)/2)+1):
                    center=Vector((2*x+1,2*y+1,.8))
                    if (center-closest_point_on_tri(center,*tri)).length<=5.1:
                        bins.setdefault((x,y),[]).append(index)
    xmin=min(x for x,y in bins);xmax=max(x for x,y in bins)
    ymin=min(y for x,y in bins);ymax=max(y for x,y in bins)
    def vec(values):return "{"+",".join(map(str,values))+"}"
    probes=[(*s.center,s.radius) for s in vehicle.spheres]
    # Supplement the retail spheres on upper body panels and hood with probes
    # generated from the remaining retail triangle surfaces.
    samples=set()
    def sample(a,b,c):
        longest,i=max(((v-u).length,i) for i,(u,v) in enumerate(((a,b),(b,c),(c,a))))
        if longest>.85:
            v=[a,b,c];p,q,r=v[i],v[(i+1)%3],v[(i+2)%3];mid=(p+q)/2
            sample(p,mid,r);sample(mid,q,r);return
        center=(a+b+c)/3
        if not any((center-Vector(s.center)).length < s.radius for s in vehicle.spheres):
            samples.add(tuple(round(n*64) for n in center))
    for face in vehicle.mesh_faces:
        sample(*(Vector(vehicle.mesh_verts[i]) for i in (face.a,face.b,face.c)))
    with out.open("w") as f:
        f.write(f"#define BIN_X ({xmin})\n#define BIN_Y ({ymin})\n#define BIN_W {xmax-xmin+1}\n#define BIN_H {ymax-ymin+1}\n")
        f.write("static const struct Trunk trunks[]={\n")
        for center,edges,kind in trunks:
            f.write("{"+",".join((vec([round(n*64) for n in center]),
                vec([vec([round(n*4096) for n in e.normalized()]) for e in edges]),
                vec([round(e.length*32) for e in edges]),str(kind)))+"},\n")
        f.write("};\n")
        f.write("static const struct HullProbe hull[]={\n")
        for s in probes:f.write(vec([round(v*64) for v in s])+",\n")
        for xyz in sorted(samples):f.write(vec((*xyz,19))+",\n")
        f.write("};\nstatic const struct SolidFace solids[]={\n")
        for coords,n,axis,kind in faces:f.write("{"+",".join([vec([vec(p) for p in coords]),vec(n),vec([min(p[i] for p in coords) for i in range(3)]),vec([max(p[i] for p in coords) for i in range(3)]),str(axis),str(kind)])+"},\n")
        f.write("};\n")
        entries=[];ranges=[]
        for y in range(ymin,ymax+1):
            for x in range(xmin,xmax+1):
                ids=bins.get((x,y),[])
                ranges.append((len(entries),len(ids)));entries+=ids
        f.write("static const unsigned short bin_ids[]="+vec(entries)+";\n")
        f.write("static const struct Bin bins[]="+vec([vec(r) for r in ranges])+";\n")
    print(f"COL: {len(faces)} world faces in contact range; {len(probes)} car spheres, {len(samples)} panel probes")
