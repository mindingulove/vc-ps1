"""Split structural faces at the local deck elevation before depth sorting."""
import numpy as np
from shapely import MultiPoint, STRtree, polygons


class BridgeDeck:
    def __init__(self, triangles):
        normals=np.cross(triangles[:,1]-triangles[:,0],triangles[:,2]-triangles[:,0])
        top=normals[:,2]>2*np.maximum(abs(normals[:,0]),abs(normals[:,1]))
        self.faces=triangles[top]
        self.normals=normals[top]
        self.tree=STRtree(polygons(self.faces[:,:,:2]))

    def partition(self, points):
        xy=MultiPoint(points[:,:2]).convex_hull
        best=None
        for k in self.tree.query(xy,predicate="dwithin",distance=.08):
            origin=self.faces[k,0]
            normal=self.normals[k]
            dz=(points-origin)@normal/normal[2]
            if dz.min()>=-.05 or dz.max()<=.05:continue
            # A shaft on the edge can touch several adjacent deck triangles.
            # Prefer the plane covering the longest segment of its footprint.
            overlap=self.tree.geometries[k].buffer(.08).intersection(xy)
            score=(overlap.area,overlap.length,-abs(dz.max()))
            if best is None or score>best[0]:
                best=(score,dz)
        if best is None:return None
        dz=best[1]
        parts=[]
        for sign in (1,-1):
            poly=[]
            for j,w in enumerate(np.eye(3)):
                a=(j-1)%3
                if (dz[a]>=0)!=(dz[j]>=0):
                    t=dz[a]/(dz[a]-dz[j])
                    prev=np.zeros(3);prev[a]=1
                    poly.append(prev+t*(w-prev))
                if sign*dz[j]>=0:poly.append(w)
            for j in range(2,len(poly)):
                parts.append((np.array([poly[0],poly[j-1],poly[j]]),sign<0))
        return parts
