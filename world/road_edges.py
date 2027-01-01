"""Anchor longitudinal markings to the mesh before PS1 affine interpolation."""
import struct

FACE = struct.Struct("<3H8B")
POINT = struct.Struct("<4h")

# Axis and cross-street texels in each repeating 64px tile. The two sides
# of the parking stripe stay parallel through a camera turn.
EDGE_ROWS = {
    "road2w_pkg_256 copy": (1, (40, 41)),
    "kbpavementgrass256": (0, (9,)),
}


PARKING_ROAD = "road2w_pkg_256 copy"
PARKING_BANDS = (1, (0, 1, 40, 41))
PARKING_PAINT = (0, 40)


def anchor_road_edges(faces, vertices, materials, *, texture_rows=None, paint_rows=None, select=None):
    points = [p[:3] for p in POINT.iter_unpack(vertices)]
    ids = {p: i for i, p in enumerate(points)}
    result = bytearray()

    for face in FACE.iter_unpack(faces):
        if texture_rows is None:
            style = materials.get(face[10]) if face[9] == 252 else None
        else:
            style = texture_rows.get(face[9])
        if style is None or (select and not select([points[i] for i in face[:3]])):
            result.extend(FACE.pack(*face))
            continue
        axis, rows = style
        ink = paint_rows.get(face[9], ()) if paint_rows else ()
        poly = [(points[v], face[3+2*i:5+2*i]) for i, v in enumerate(face[:3])]
        values = [uv[axis] for _, uv in poly]
        lo, hi = min(values), max(values)
        for repeat in range(lo // 64, hi // 64 + 1):
            for row in rows:
                cut = 64 * repeat + row
                if not lo < cut < hi:
                    continue
                lower, upper = [], []
                for i, b in enumerate(poly):
                    a = poly[i-1]
                    av, bv = a[1][axis], b[1][axis]
                    if min(av, bv) < cut < max(av, bv):
                        t = (cut-av) / (bv-av)
                        cross = tuple(tuple(x+t*(y-x) for x, y in zip(pa, pb)) for pa, pb in zip(a, b))
                        lower.append(cross)
                        upper.append(cross)
                    if bv <= cut:
                        lower.append(b)
                    if bv >= cut:
                        upper.append(b)
                emit_band(result, lower, face, points, ids, axis, ink)
                poly = upper
        emit_band(result, poly, face, points, ids, axis, ink)
    return result, b"".join(POINT.pack(*p, 0) for p in points)


def emit_band(result, polygon, face, points, ids, axis, ink):
    corners = []
    middle = sum(uv[axis] for _, uv in polygon) / len(polygon) if ink and polygon else 0
    for position, uv in polygon:
        # Each band owns its edge texels. An affine triangle on the asphalt
        # side must not interpolate back into the neighboring paint row.
        if ink:
            uv = list(uv)
            boundary = round(uv[axis])
            if abs(uv[axis]-boundary)<1e-6 and middle<boundary and (
                    boundary%64 in ink or (boundary-1)%64 in ink):
                uv[axis] = boundary-1
        xyz = tuple(round(x) for x in position)
        if xyz not in ids:
            ids[xyz] = len(points)
            points.append(xyz)
        corners.append((ids[xyz], tuple(round(x) for x in uv)))
    for j in range(2, len(corners)):
        tri = (corners[0], corners[j-1], corners[j])
        indices = [k for k, _ in tri]
        if len(set(indices)) == 3:
            result.extend(FACE.pack(*indices, *(v for _, uv in tri for v in uv), *face[9:]))
