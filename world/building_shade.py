"""Bake hotel shadow sheets into the receiving facade triangles."""
from collections import defaultdict
from pathlib import Path

import numpy as np
import shapely
from shapely.geometry import Polygon

FACE = Polygon([(0, 0), (1, 0), (0, 1)])


def shaded_pieces(face, region, shade):
    """Triangulate in barycentric coordinates to preserve source UVs and winding."""
    for tri in shapely.get_parts(shapely.constrained_delaunay_triangles(region)):
        coords = np.asarray(tri.exterior.coords)[:3]
        if not tri.exterior.is_ccw:
            coords = coords[::-1]
        weights = np.column_stack((1-coords.sum(axis=1), coords))
        piece = face.copy()
        piece['p'] = weights @ face['p']
        piece['uv'] = weights @ face['uv']
        piece['rgb'][3] = shade
        yield piece


def shade_hotels(faces, paths, hotel):
    if not hotel.lower().startswith(('xod_', 'od_', 'odn_')):
        return faces
    if hotel.lower().startswith('od_dirty'):
        faces['rgb'][:, 3] = 1
        return faces

    return bake_shadow_faces(faces, paths, len(faces))[0]


def bake_shadow_faces(faces, paths, solid_count):
    """Project shadows onto a receiver. Appended faces belong to another placement."""
    materials = faces['img'].copy()
    dark = np.isin(materials, [i for i in np.unique(materials) if Path(paths[i]).stem in ('black', 'black64')])
    if not dark.any():
        return faces[:solid_count], set()
    p = faces['p'].astype(float)
    u, v = p[:, 1]-p[:, 0], p[:, 2]-p[:, 0]
    normals = np.cross(u, v)
    magnitude = np.linalg.norm(normals, axis=1)
    normals /= np.maximum(magnitude[:, None], 1e-12)
    textured = np.array([bool(paths[i]) for i in materials]) & ~dark & (magnitude > .005)
    uu, uv, vv = (u*u).sum(1), (u*v).sum(1), (v*v).sum(1)
    det = np.maximum(uu*vv-uv*uv, 1e-12)
    masks = defaultdict(list)
    removed = set()

    for i in np.flatnonzero(dark):
        d = p[i].mean(axis=0)-p[:, 0]
        offset = np.abs((normals*d).sum(1))
        du, dv = (d*u).sum(1), (d*v).sum(1)
        b, c = (vv*du-uv*dv)/det, (uu*dv-uv*du)/det
        matches = np.flatnonzero(textured & (np.abs(normals@normals[i]) > .96) & (offset < .55)
                                 & (np.minimum(np.minimum(b, c), 1-b-c) > -.015))
        if len(matches):
            receiver = matches[offset[matches].argmin()]
            same_plane = np.abs((p[:, 0]-p[receiver, 0])@normals[receiver]) < .025
            for j in np.flatnonzero(textured & same_plane & (normals@normals[receiver] > .9995)):
                delta = p[i]-p[j, 0]
                du, dv = delta@u[j], delta@v[j]
                corners = np.column_stack(((vv[j]*du-uv[j]*dv)/det[j], (uu[j]*dv-uv[j]*du)/det[j]))
                if not np.isfinite(corners).all():
                    continue
                patch = FACE.intersection(Polygon(corners))
                if patch.area > 1e-6:
                    masks[j].append(patch)
                    removed.add(i)
        if i < solid_count and i not in removed:
            # An exposed soffit with no receiving surface is solid geometry.
            faces['img'][i] = paths.index('')
            faces['rgb'][i] = [98, 94, 91, 0]
    result = []
    for j, face in enumerate(faces[:solid_count]):
        if j in masks:
            shade = shapely.union_all(masks[j], grid_size=1e-7)
            result.extend(shaded_pieces(face, FACE.difference(shade), 0))
            result.extend(shaded_pieces(face, shade, 2))
        elif j not in removed:
            result.append(face)
    return np.asarray(result, dtype=faces.dtype), {i-solid_count for i in removed if i >= solid_count}


def bake_detached_shadows(source, names, paths):
    """Join separately placed shadow sheets to the hotel surfaces they cover."""
    overlays = {}
    hotels = {}
    offset = 0
    for index, (name, count) in enumerate(names):
        faces = source[offset:offset+count]
        offset += count
        if name.startswith('od_dirty'):
            overlays[index] = faces
        elif name.startswith(('od_', 'xod_', 'odn_')):
            hotels[index] = faces

    baked = {}
    for overlay, sheets in overlays.items():
        # black64 carries uniform transparency. black128 carries a varying
        # grime mask, which still needs its texture and its original UVs.
        solid = np.array([Path(paths[i]).stem == 'black64' for i in sheets['img']])
        low = sheets['p'].min(axis=1)
        high = sheets['p'].max(axis=1)
        consumed = np.zeros(len(sheets), dtype=bool)
        for index, hotel in hotels.items():
            p = hotel['p']
            nearby = (high >= p.min(axis=(0,1))-.55).all(1) & (low <= p.max(axis=(0,1))+.55).all(1)
            indices = np.flatnonzero(solid & nearby)
            if not len(indices):
                continue
            faces = baked.get(index, hotel)
            joined = np.concatenate((faces, sheets[indices]))
            result, mapped = bake_shadow_faces(joined, paths, len(faces))
            if mapped:
                baked[index] = result
                consumed[indices[sorted(mapped)]] = True
        if consumed.any():
            baked[overlay] = sheets[~consumed].copy()
    return baked


def trim_window_backing(faces, windows):
    """Cut wall material directly behind opaque glazing, preserving wall UVs."""
    glass = np.isin(faces['img'], windows)
    if not glass.any():
        return faces
    points = faces['p'].astype(float)
    edges = points[:, 1:] - points[:, :1]
    normals = np.cross(edges[:, 0], edges[:, 1])
    normals /= np.maximum(np.linalg.norm(normals, axis=1)[:, None], 1e-12)
    low, high = points.min(1), points.max(1)
    cuts = defaultdict(list)
    for panel in np.flatnonzero(glass):
        nearby = np.all(low <= high[panel] + .4, axis=1) & np.all(high >= low[panel] - .4, axis=1)
        for wall in np.flatnonzero(nearby & ~glass & (normals @ normals[panel] > .995)):
            delta = points[panel] - points[wall, 0]
            separation = delta @ normals[wall]
            if separation.min() < -.01 or separation.max() > .40:
                continue
            uv = np.linalg.lstsq(edges[wall].T, delta.T, rcond=None)[0].T
            overlap = FACE.intersection(Polygon(uv))
            if overlap.area > 1e-6:
                cuts[wall].append(overlap)
    if not cuts:
        return faces
    result = []
    for i, face in enumerate(faces):
        if i in cuts:
            visible = FACE.difference(shapely.union_all(cuts[i], grid_size=1e-7))
            result.extend(shaded_pieces(face, visible, face['rgb'][3]))
        else:
            result.append(face)
    return np.asarray(result, dtype=faces.dtype)
