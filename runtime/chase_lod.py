"""Build a medium-detail chase view from the imported car and its wheel pivots."""
import ctypes
from itertools import product
from pathlib import Path

import numpy as np


def write_chase_lod(out, points, faces, wheel_offsets):
    library = ctypes.CDLL(str(Path(out) / "meshopt.dylib"))
    simplify = library.meshopt_simplifyWithAttributes
    ptr, size = ctypes.c_void_p, ctypes.c_size_t
    simplify.restype = size
    simplify.argtypes = [ptr, ptr, size, ptr, size, size, ptr, size, ptr, size,
                         ptr, size, ctypes.c_float, ctypes.c_uint, ptr]
    lod_faces = []
    point_ids = []
    wheel_ranges = []
    for start, end in zip([0, *wheel_offsets[:-1]], wheel_offsets):
        keys = {}
        indices = []
        for face in faces[start:end]:
            for i in range(3):
                u, v = face[3+2*i:5+2*i]
                key = (face[i], u, v, face[9])
                indices.append(keys.setdefault(key, len(keys)))
        vertices = list(keys)
        indices = np.array(indices, dtype=np.uint32)
        xyz = np.array([points[k][:3] for k, u, v, tex in vertices], dtype=np.float32)
        uv = np.array([(u/255, v/255) for k, u, v, tex in vertices], dtype=np.float32)
        weights = np.array([0.15, 0.15], dtype=np.float32)
        materials = {}
        for point, _, _, tex in vertices:
            materials.setdefault(tuple(points[point][:3]), set()).add(tex)
        locks = np.array([2 if len(materials[tuple(points[v][:3])]) > 1 else 0
                          for v, _, _, _ in vertices], dtype=np.uint8)
        result = np.empty_like(indices)
        # meshoptimizer keeps attribute seams paired. Original point indices
        # retain the suspension and wheel transforms used by the full mesh.
        count = simplify(result.ctypes.data, indices.ctypes.data, len(indices),
                         xyz.ctypes.data, len(xyz), xyz.strides[0], uv.ctypes.data,
                         uv.strides[0], weights.ctypes.data, 2, locks.ctypes.data,
                         3 * max(12, (end-start)//6), .065, 40, None)
        # Retain baked lighting from the closest original face in this material
        # with similar orientation. Shared painted seams have separate corners.
        source = indices.reshape(-1, 3)
        by_mat = np.array([faces[i][9] for i in range(start, end)])
        def geometry(tris):
            a, b, c = xyz[tris].transpose(1, 0, 2)
            normals = np.cross(b-a, c-a)
            normals /= np.maximum(np.linalg.norm(normals, axis=1, keepdims=True), 1)
            return (a+b+c)/3, normals
        centers, normals = geometry(source)
        tris = result[:count].reshape(-1, 3)
        mid, normal = geometry(tris)
        unchanged = {tuple(np.roll(ids, k)): faces[start+i][10]
                     for i, ids in enumerate(source) for k in range(3)}
        if start==wheel_offsets[0]:
            body_faces=len(lod_faces)
        original = sorted({vertices[i][0] for i in tris.flat})
        base = len(point_ids)
        remap = {v: base+i for i,v in enumerate(original)}
        point_ids.extend(original)
        if start:
            wheel_ranges.append((base, len(original)))
        for ids, center, n in zip(tris, mid, normal):
            corners = [vertices[i] for i in ids]
            tex = corners[0][3]
            assert all(v[3] == tex for v in corners)
            shade = unchanged.get(tuple(ids))
            if shade is None:
                choices = np.flatnonzero(by_mat == tex)
                error = np.sum((centers[choices]-center)**2, axis=1) + 4096*(1-normals[choices] @ n)
                shade = faces[start+choices[np.argmin(error)]][10]
            lod_faces.append(([remap[v[0]] for v in corners], [q for v in corners for q in v[1:3]], tex, shade))
    with (Path(out)/"chase_lod.h").open("w") as header:
        # In the ordinary rear camera, discard a body face only when the plane
        # faces away from every corner of the entire camera position box.
        positions = [points[i] for i in point_ids]
        front = []
        eyes = np.array(list(product((-128,128),(-600,-240),(20,360))))
        for i in range(body_faces):
            a,b,c = (np.asarray(positions[v][:3], dtype=int) for v in lod_faces[i][0])
            if np.any((eyes-a) @ np.cross(b-a,c-a) >= 0):
                front.append(i)
        front.extend(range(body_faces,len(lod_faces)))
        included = set(front)
        lod_faces = [lod_faces[i] for i in front] + [f for i,f in enumerate(lod_faces) if i not in included]
        print(f"enum {{ CHASE_REAR_FACES={len(front)} }};",file=header)
        print("static const struct Point chase_points[]={", file=header)
        for i in point_ids:
            print("{%d,%d,%d,0}," % tuple(points[i][:3]), file=header)
        print("};", file=header)
        print("static const unsigned short chase_wheel_ranges[][2]={", file=header)
        for first, count in wheel_ranges:
            print("{%d,%d}," % (first, count), file=header)
        print("};", file=header)
        print("static const struct Face chase_lod_faces[]={", file=header)
        for ids, uv, tex, shade in lod_faces:
            print("{{%s},{%s},%d,%d}," % (",".join(map(str,ids)), ",".join(map(str,uv)),tex,shade), file=header)
        print("};", file=header)
    print(f"Moving chase model: {len(faces)} -> {len(lod_faces)} triangles")
