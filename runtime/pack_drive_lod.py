# /// script
# dependencies = ["numpy", "Pillow>=10,<13"]
# ///
"""Build distant traffic meshes and corridor landmark textures."""
import ctypes
import json
import struct
from pathlib import Path
import re

from PIL import Image
import numpy as np

out = Path(__file__).resolve().parents[1] / "build/disc"

# Keep both meshes in one sequential CD read. Each low-detail point indexes
# the live full-detail mesh, so impact deformation carries over at distance.
face_type = struct.Struct("<3H8B")
car_index = re.findall(r'\{"[^"]+",(\d+),(\d+)\}', (out / "car_index.h").read_text())
wheel_table = (out / "roster_parts.h").read_text().split("roster_wheels[][4]={",1)[1].split("};",1)[0]
wheel_sets = [[list(map(int, r.split(","))) for r in re.findall(r"\{([-\d,]+)\}", line)]
              for line in wheel_table.splitlines() if "{" in line]
assert len(wheel_sets) == len(car_index)
max_sectors = max(16, int(re.search(r"#define CITY_SECTORS \((\d+)\)", (out / "city_index.h").read_text())[1]))
lod_index = []
traffic_bounds = []
max_lod_points = max_lod_faces = 0
with (out / "CARS.BIN").open("rb") as original, (out / "cars-drive.bin").open("wb") as bank, (out / "traffic-shells.bin").open("rb") as shells:
    for sector, sectors in car_index:
        sectors = int(sectors)
        original.seek(int(sector) * 2048)
        record = original.read((sectors + 2) * 2048)
        np_, nf = struct.unpack_from("<2I", record)
        xyz = np.frombuffer(record, "<i2", count=np_*4, offset=8).reshape(-1, 4)[:, :3]
        low, high = int(xyz[:, 1].min()), int(xyz[:, 1].max())
        # Four world units per stored step. Round outward around the quantized centre.
        center = (low + high + 4) // 8
        width = (int(np.abs(xyz[:, 0]).max()) + 5) // 4
        length = (max(high - 4*center, 4*center - low) + 5) // 4
        assert width <= 255 and length <= 255 and -128 <= center <= 127
        traffic_bounds.append((width, length, center))
        start = 8 + np_*8
        mesh = list(face_type.iter_unpack(record[start:start + nf*14]))
        length, = struct.unpack("<I",shells.read(4))
        payload = shells.read(length)
        assert len(payload) == length
        if not payload:
            # Special vehicles without a compact authored shell use the source mesh.
            # Preserve a real surface vertex in every cluster. Retain the
            # original material and UVs of each surviving triangle.
            parts = np.zeros(np_, dtype=int)
            for wheel, row in enumerate(wheel_sets[len(lod_index)]):
                if len(row)==5:
                    parts[row[3]:row[3]+row[4]]=wheel+1
            cell = 18
            while True:
                keys = np.column_stack((parts,(xyz.astype(int) + cell//2)//cell))
                voxels, groups = np.unique(keys, axis=0, return_inverse=True)
                groups = groups.ravel()
                ids = []
                for j in range(len(voxels)):
                    members = np.flatnonzero(groups == j)
                    delta = xyz[members] - xyz[members].mean(axis=0)
                    ids.append(int(members[(delta*delta).sum(axis=1).argmin()]))
                tris = []
                seen = set()
                for face in mesh:
                    a, b, c = (int(groups[k]) for k in face[:3])
                    key = min((a,b,c), (b,c,a), (c,a,b))
                    if len({a,b,c}) < 3 or key in seen:
                        continue
                    seen.add(key)
                    tris.append((a,b,c,*face[3:]))
                if len(ids) <= 240 and len(tris) <= 320:
                    break
                cell += 2
            assert ids and tris
            payload = struct.pack("<2H", len(ids), len(tris)) + b"".join(struct.pack("<3hH", *xyz[k], k) for k in ids)
            payload += b"".join(face_type.pack(*f) for f in tris)
        points, faces = struct.unpack_from("<2H", payload)
        max_lod_points = max(max_lod_points, points)
        max_lod_faces = max(max_lod_faces, faces)
        lod_sectors = (len(payload)+2047)//2048
        assert sectors + 2 + lod_sectors <= max_sectors
        lod_index.append((bank.tell()//2048, lod_sectors))
        bank.write(record + payload + bytes(lod_sectors*2048-len(payload)))
with (out / "car_lod_index.h").open("w") as h:
    print(f"enum {{ TRAFFIC_LOD_POINTS={max_lod_points}, TRAFFIC_LOD_FACES={max_lod_faces} }};", file=h)
    print("static const struct {unsigned short sector, extra;} car_lod_index[]={", file=h)
    for row in lod_index:
        print("{%d,%d}," % row, file=h)
    print("};", file=h)
    print("static const struct TrafficBounds {unsigned char width,length; signed char center;} traffic_bounds[]={", file=h)
    for row in traffic_bounds:
        print("{%d,%d,%d}," % row, file=h)
    print("};", file=h)

# The detailed corridor and the streamed city include the same four buildings.
# Reduce the placed landmark meshes offline and project their baked wall views
# onto the surviving surfaces. Both geometry and roof heights stay in world space.
world = out.parent / "world"
names = json.loads((world / "near-building.json").read_text())
view_ids = list(map(int, (world / "building-view-ids.txt").read_text().split()))
views = np.memmap(world / "building-views.raw", dtype=[("box", "<f4", (8, 3)),
                  ("rgba", "u1", (5, 32, 32, 4))], mode="r")
landmarks = ("od_clevelander_dy", "od_newscafe_dy", "xod_starlite_dy", "xod_tides_dy", "od_bighotel_dy")
triangles = np.memmap(world / "near-building.raw", mode="r",
    dtype=[("p","<f4",(3,3)),("uv","<f4",(3,2)),("img","<u4"),("rgb","u1",4)])
starts = np.cumsum([0] + [n for _,n in names])
assert starts[-1] == len(triangles)
simplify = ctypes.CDLL(str(out / "meshopt.dylib")).meshopt_simplify
ptr, size = ctypes.c_void_p, ctypes.c_size_t
simplify.argtypes = [ptr, ptr, size, ptr, size, size, size, ctypes.c_float, ctypes.c_uint, ptr]
simplify.restype = size

def landmark_mesh(placement, box, texture):
    source = triangles["p"][starts[placement]:starts[placement+1]]
    points, indices = np.unique(np.rint(source.reshape(-1,3)*64),axis=0,return_inverse=True)
    points = np.ascontiguousarray(points, dtype=np.float32)
    indices = np.ascontiguousarray(indices.ravel(), dtype=np.uint32)
    result = np.empty_like(indices)
    count = simplify(result.ctypes.data, indices.ctypes.data, indices.size, points.ctypes.data,
                     len(points), 12, 3*48, .10, 40, None)
    used, faces = np.unique(result[:count],return_inverse=True)
    xyz = points[used]
    assert len(xyz)
    axes = box[[1,2,4]]-box[0]
    local = (xyz-box[0]) @ axes.T / (axes*axes).sum(axis=1)
    basis = axes / np.linalg.norm(axes,axis=1)[:,None]
    packed = []
    for face in faces.reshape(-1,3):
        a,b,c = xyz[face]
        normal = basis @ np.cross(b-a,c-a)
        axis = np.argmax(np.abs(normal))
        side = 4 if axis==2 else 2*axis+int(normal[axis]>0)
        u = local[face,1 if axis==0 else 0]
        v = 1-local[face,1 if axis==2 else 2]
        uv = np.rint(np.clip(np.column_stack((u,v)),0,1)*[31,19]).astype(int)
        uv += [side%2*32,side//2*20]
        packed.append("{{%s},{%s},%d,128}" % (",".join(map(str,face)),",".join(map(str,uv.ravel())),texture))
    return xyz.astype(int), packed

with (out / "landmarks.h").open("w") as h, (out / "landmark-textures.raw").open("wb") as tex:
    records = []
    for name in landmarks:
        matches = [(i, k) for i,k in enumerate(view_ids) if names[k][0] == name]
        i, placement = min(matches,key=lambda pair: np.linalg.norm(views[pair[0]]["box"].mean(axis=0)[:2]))
        box = np.rint(views[i]["box"]*64).astype(int)
        origin=box.mean(axis=0).astype(int) if name=="od_bighotel_dy" else np.zeros(3,dtype=int)
        bounds = [*box[:, :2].min(axis=0), *box[:, :2].max(axis=0)]
        k = len(records)
        points, faces = landmark_mesh(placement,box,115+k)
        points=points-origin
        assert np.abs(points).max() <= 32767
        print(f"static const struct Point landmark_points_{k}[]={{" +
              ",".join("{%d,%d,%d,0}" % tuple(v) for v in points) + "};",file=h)
        print(f"static const struct Face landmark_faces_{k}[]={{" + ",".join(faces) + "};",file=h)
        records.append(f"{{{{landmark_points_{k},landmark_faces_{k},{len(points)},{len(faces)}}}," +
                       ",".join(map(str,[placement,*bounds,*origin])) + "}")
        print(name,len(faces),"LOD triangles")
        sheet = Image.new("RGBA", (64,64))
        for side, rgba in enumerate(views[i]["rgba"]):
            face = Image.fromarray(rgba).resize((32,20),Image.Resampling.BOX)
            # The mesh supplies the silhouette. Transparent background from a
            # baked view would cut holes through solid, obliquely mapped walls.
            pixels = np.array(face)
            solid = pixels[:,:,3]>=96
            if solid.any() and not solid.all():
                empty = np.argwhere(~solid)
                filled = np.argwhere(solid)
                nearest = filled[((empty[:,None]-filled)**2).sum(axis=2).argmin(axis=1)]
                pixels[~solid] = pixels[nearest[:,0],nearest[:,1]]
                face = Image.fromarray(pixels)
            sheet.paste(face,(side%2*32,side//2*20))
        rgb = np.asarray(sheet.convert("RGB").quantize(15).convert("RGB"),dtype=np.uint16) >> 3
        colors = 32768 | rgb[:,:,0] | rgb[:,:,1]<<5 | rgb[:,:,2]<<10
        tex.write(np.where(np.asarray(sheet)[:,:,3]>=96, colors, 0).astype("<u2").tobytes())
    print("static const struct {struct Mesh mesh;int placement,x0,y0,x1,y1,ox,oy,oz;} landmarks[]={",
          ",".join(records),"};",file=h)
