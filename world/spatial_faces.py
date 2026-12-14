"""Group adjacent triangles in batches matching the runtime frustum tests."""
import struct

def group_faces(faces, points):
    records = [faces[i:i+14] for i in range(0,len(faces),14)]
    centers = []
    for face in records:
        a,b,c = struct.unpack_from('<3H',face)
        centers.append(tuple(int(points[a][k])+int(points[b][k])+int(points[c][k]) for k in range(3)))
    def split(ids):
        if len(ids)<=24:
            return ids
        bounds = list(zip(*(centers[i] for i in ids)))
        axis = max(range(3),key=lambda k:max(bounds[k])-min(bounds[k]))
        ids.sort(key=lambda i:centers[i][axis])
        half = 24*((len(ids)+23)//24//2)
        return split(ids[:half])+split(ids[half:])
    return bytearray().join(records[i] for i in split(list(range(len(records)))))
