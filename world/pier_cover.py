"""Remove portions of scenery inside the closed shafts of bridge piers."""
from collections import defaultdict

import numpy as np
from shapely import LineString, Polygon, get_parts, polygonize
from shapely.geometry.polygon import orient

from building_shade import FACE, shaded_pieces


def pier_solids(source, masonry):
    rings = defaultdict(list)
    for tri in source["p"][np.isin(source["img"], masonry)]:
        corners = np.rint(tri * 64).astype(int)
        a, b, c = corners[np.argsort(corners[:, 2])]
        if c[2]-b[2] < 6*64 or b[2]-a[2] > 4:
            continue
        if min(np.linalg.norm(v[:2]-c[:2]) for v in (a,b)) > 2:
            continue
        edge = tuple(sorted((tuple(a[:2]), tuple(b[:2]))))
        if edge[0] != edge[1]:
            rings[edge].append((b[2], c[2]))
    piers = []
    for shape in get_parts(polygonize([LineString(edge) for edge in rings])):
        shape = orient(shape, sign=1)
        if len(shape.exterior.coords)!=5 or not shape.equals(shape.convex_hull):
            continue
        ring = np.array(shape.exterior.coords, dtype=int)
        heights = [pair for a,b in zip(ring,ring[1:]) for pair in rings[tuple(sorted((tuple(a),tuple(b))))]]
        bottom, top = max(v[0] for v in heights)/64, min(v[1] for v in heights)/64
        if top-bottom<6:
            continue
        xy = ring/64
        edges = np.diff(xy,axis=0)
        normals = np.column_stack((-edges[:,1],edges[:,0],np.zeros(4)))
        offsets = (normals[:,:2]*xy[:-1]).sum(axis=1)
        normals = np.vstack((normals,[0,0,1],[0,0,-1]))
        offsets = np.r_[offsets,bottom,-top]
        piers.append((np.r_[xy.min(0),bottom],np.r_[xy.max(0),top],normals,offsets))
    return piers


def outside_piers(faces, piers, masonry):
    points = faces["p"]
    low, high = points.min(axis=1), points.max(axis=1)
    bounds = low.min(axis=0), high.max(axis=0)
    solid = ~np.isin(faces["img"], masonry)
    cuts = {}
    for base,cap,normals,offsets in piers:
        if (bounds[0]>cap).any() or (bounds[1]<base).any():
            continue
        nearby = solid & (low<=cap).all(1) & (high>=base).all(1)
        for i in np.flatnonzero(nearby):
            # Clip in triangle coordinates. Vertical walls retain their area
            # here, and new vertices interpolate the original material UVs.
            distance = points[i] @ normals.T - offsets
            polygon = [(np.array(uv),ds) for uv,ds in zip(((0.,0.),(1.,0.),(0.,1.)),distance)]
            for plane in range(6):
                clipped = []
                for j,(uv,ds) in enumerate(polygon):
                    prev,dp = polygon[j-1]
                    if (ds[plane]>=0) != (dp[plane]>=0):
                        t = dp[plane]/(dp[plane]-ds[plane])
                        clipped.append((prev+t*(uv-prev),dp+t*(ds-dp)))
                    if ds[plane]>=0:
                        clipped.append((uv,ds))
                polygon = clipped
                if len(polygon)<3:
                    break
            if len(polygon)>=3:
                cut = Polygon([uv for uv,_ in polygon])
                if cut.area>1e-7:
                    cuts[i]=cuts.get(i,FACE).difference(cut)
    if not cuts:
        return faces
    pieces=[]
    for i,face in enumerate(faces):
        if i in cuts:
            pieces.extend(shaded_pieces(face,cuts[i],face["rgb"][3]))
        else:
            pieces.append(face)
    return np.asarray(pieces,dtype=faces.dtype)


def split_pier_frontage(faces, piers, materials):
    """Keep depth-sorted pieces local where landscaping meets a bridge shaft."""
    if not len(faces) or not piers:
        return faces
    eligible = np.isin(faces["img"], materials)
    if not eligible.any():
        return faces
    points = faces["p"]
    low, high = points.min(axis=1), points.max(axis=1)
    bounds = [(base[:2]-6, cap[:2]+6) for base, cap, _, _ in piers]
    near = np.zeros(len(faces), dtype=bool)
    for left, right in bounds:
        near |= (low[:, :2] <= right).all(1) & (high[:, :2] >= left).all(1)
    if not (eligible & near).any():
        return faces
    pieces = []
    for i, face in enumerate(faces):
        if not (eligible[i] and near[i]):
            pieces.append(face)
            continue
        pending = [face]
        while pending:
            tri = pending.pop()
            xyz = tri["p"]
            left, right = xyz[:, :2].min(0), xyz[:, :2].max(0)
            edges = np.roll(xyz, -1, axis=0) - xyz
            lengths = np.sum(edges*edges, axis=1)
            a = lengths.argmax()
            if lengths[a] <= 16 or not any((left <= hi).all() and (right >= lo).all() for lo, hi in bounds):
                pieces.append(tri)
                continue
            b = (a+1) % 3
            first, second = tri.copy(), tri.copy()
            for key in ("p", "uv"):
                middle = (tri[key][a]+tri[key][b])*.5
                first[key][b] = middle
                second[key][a] = middle
            pending.extend((second, first))
    return np.array(pieces, dtype=faces.dtype)
