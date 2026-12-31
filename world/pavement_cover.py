"""Partition concrete backing where a lawn or sidewalk sits directly on it."""
import struct
import numpy as np
import shapely
from shapely import Polygon, STRtree

face_record = struct.Struct('<3H8B')


class PavementCover:
    def __init__(self, surfaces):
        normal = np.cross(surfaces[:,1]-surfaces[:,0], surfaces[:,2]-surfaces[:,0])
        top = normal[:,2] > 2*np.maximum(abs(normal[:,0]),abs(normal[:,1]))
        self.surfaces = surfaces[top]
        self.normal = normal[top]
        self.tree = STRtree(shapely.polygons(self.surfaces[:,:,:2]))

    def split(self, faces, vertices, cell, concrete_slots):
        output = bytearray()
        extra = bytearray()
        points = np.frombuffer(vertices,'<i2').reshape(-1,4)
        origin = np.array([cell[0]*64,cell[1]*64,0])
        added = {}

        for face in face_record.iter_unpack(faces):
            if face[9] != 252 or face[10] not in concrete_slots:
                output.extend(face_record.pack(*face))
                continue
            xyz = points[list(face[:3]),:3]/64 + origin
            base = Polygon(xyz[:,:2])
            masks = []
            if base.area>.001 and np.ptp(xyz[:,2])<.10:
                for i in self.tree.query(base,predicate='intersects'):
                    p = self.surfaces[i,0]
                    n = self.normal[i]
                    gap = p[2] - (xyz[:,:2]-p[:2])@n[:2]/n[2] - xyz[:,2]
                    if gap.min()>=-.04 and gap.max()<=.60:
                        masks.append(self.tree.geometries[i])
            covered = base.intersection(shapely.union_all(masks)) if masks else None
            if covered is None or covered.area<.005:
                output.extend(face_record.pack(*face))
                continue
            xy = xyz[:,:2]
            uv = np.array(face[3:9]).reshape(3,2)
            for region, buried in ((base.difference(covered),False),(covered,True)):
                for tri in shapely.get_parts(shapely.constrained_delaunay_triangles(region)):
                    coords = np.asarray(tri.exterior.coords)[:3]
                    if tri.exterior.is_ccw!=base.exterior.is_ccw:
                        coords=coords[::-1]
                    bary = np.linalg.solve((xy[1:]-xy[0]).T,(coords-xy[0]).T).T
                    weights = np.column_stack((1-bary.sum(1),bary))
                    pts = np.rint((weights@xyz-origin)*64).astype(int)
                    if len(set(map(tuple,pts)))<3:continue
                    ids = []
                    for pt in map(tuple,pts):
                        if pt not in added:
                            added[pt]=len(points)+len(extra)//8
                            extra.extend(struct.pack('<4h',*pt,0))
                        ids.append(added[pt])
                    texcoords=np.clip(np.rint(weights@uv),0,255).astype(int)
                    output.extend(face_record.pack(*ids,*texcoords.ravel(),59 if buried else 252,face[10]|(128 if buried else 0)))
        return output,vertices+extra
