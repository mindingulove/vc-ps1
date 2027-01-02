"""Bake PS1 face groups and camera height bounds in unused city sector padding."""
import struct

FACE = struct.Struct("<3H8B")
BOUNDS = struct.Struct("<6h2H")


def prepare_cell(raw, links):
    np, nf, nn, _ = struct.unpack_from("<4I", raw)
    groups = (nf + 23) // 24
    point_start = 16 + 2080 + 6144
    face_start = point_start + 8 * np
    road_start = ((face_start + 14 * nf + 3) & ~3) + nn * (8 + 4 * links) + 2080
    nr, = struct.unpack_from("<I", raw, road_start)
    row_start = road_start + 4 + nr * 20
    rows = struct.unpack_from("<129H", raw, row_start)
    walls = row_start + 2 * (129 + rows[64])
    wall_count, = struct.unpack_from("<H", raw, walls + 128)
    end = walls + 2 * (65 + wall_count)
    meta = len(raw) - groups * 17 - 128
    if meta < end:
        return raw

    points = list(struct.iter_unpack("<4h", raw[point_start:face_start]))
    faces = list(FACE.iter_unpack(raw[face_start:face_start + 14 * nf]))
    data = bytearray(raw)
    # Spatially sorted face groups should also occupy nearby vertex ranges.
    # Shared positions keep one ID, including positions on group boundaries.
    ordered = dict.fromkeys(v for face in faces for v in face[:3])
    ordered.update(dict.fromkeys(range(np)))
    order = list(ordered)
    ids = {v:i for i,v in enumerate(order)}
    points = [points[v] for v in order]
    faces = [tuple(ids[v] for v in face[:3])+face[3:] for face in faces]
    for i,point in enumerate(points):
        struct.pack_into("<4h",data,point_start+8*i,*point)
    # Keep the road, shoreline, and cell borders exact across LOD boundaries.
    # Cluster small decorative triangles onto existing placed vertices.
    locked={v for face in faces if face[9] in (45,54,58,59,250,252) or
            (face[9]==251 and face[10]&96) or (face[9]==253 and face[10] in (121,122,123,127)) for v in face[:3]}
    clusters={}
    representatives=[]
    for i,(x,y,z,_) in enumerate(points):
        if i in locked or x in (0,4096) or y in (0,4096):
            representative=i
        else:
            key=((x+32)//64,(y+32)//64,(z+16)//32)
            representative=clusters.setdefault(key,i)
        representatives.append(representative)
        struct.pack_into("<H",data,point_start+8*i+6,representative)
    for g in range(groups):
        first = 24 * g
        near, far = [], []
        for i in range(first, min(first + 24, nf)):
            ids=[representatives[v] for v in faces[i][:3]]
            (near if len(set(ids))<3 else far).append(faces[i])
        group = far + near
        ids = [v for face in group for v in face[:3]]
        ids+= [representatives[v] for v in ids]
        axes = list(zip(*(points[v] for v in ids)))
        bounds = [n for a in axes[:3] for n in (min(a), max(a))]
        BOUNDS.pack_into(data, meta + g * 16, *bounds, min(ids), max(ids))
        # Bit 7 means every surviving corner keeps its original position.
        # Older cells have this bit clear and use the vertex remap as usual.
        identity = all(representatives[v] == v for face in far for v in face[:3])
        # These opaque road, verge and wall materials share the simple distant pass.
        street = all(face[9] in (252, 59) or
                     (face[9] == 251 and not face[10] & 0x70) for face in group)
        data[meta + groups * 16 + g] = len(far) | (0x80 if identity else 0) | (0x40 if street else 0)
        for i, face in enumerate(group, first):
            FACE.pack_into(data, face_start + i * 14, *face)

    floors = list(struct.iter_unpack("<hhBB", raw[2096:point_start]))
    for tile in range(64):
        base = (tile // 8) * 128 + (tile % 8) * 4
        top = max(max(floors[base + y*32 + x][:2]) for y in range(4) for x in range(4))
        for j in range(rows[65 + tile], rows[tile+1]):
            idx, = struct.unpack_from("<H", raw, row_start + 258 + 2*j)
            heights = struct.unpack_from("<9h", raw, road_start + 4 + idx*20)[2::3]
            top = max(top, *heights)
        struct.pack_into("<h", data, meta + groups * 17 + 2*tile, top)
    struct.pack_into("<I", data, 0, np | 0x80000000)
    return bytes(data)
