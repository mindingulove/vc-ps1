"""Split exposed walls at nearby sidewalk and lawn elevations before packing."""
import numpy as np
import shapely


class WallGrades:
    def __init__(self, surfaces):
        # Sloping decks have their own plane-aware pier clipping pass. Only use
        # a level surface as a horizontal cutting plane when all corners agree.
        level = np.ptp(surfaces[:,:,2],axis=1) < .025
        tri = surfaces[level]
        self.footprints = shapely.polygons(tri[:,:,:2])
        self.index = shapely.STRtree(self.footprints)
        self.grades = np.rint(tri[:,:,2].mean(1)*64).astype(int)
        self.count = 0

    def split(self, faces):
        p = faces['p']
        normal = np.cross(p[:,1]-p[:,0],p[:,2]-p[:,0])
        walls = np.flatnonzero((abs(normal[:,2]) < .2*np.linalg.norm(normal[:,:2],axis=1)) &
                               (np.ptp(p[:,:,2],axis=1)>.10))
        if not len(walls):
            return faces
        low, high = p[walls].min(1), p[walls].max(1)
        boxes = shapely.box(low[:,0]-.5,low[:,1]-.5,high[:,0]+.5,high[:,1]+.5)
        a,b = self.index.query(boxes)
        g = self.grades[b]
        hit = (g>low[a,2]*64+2)&(g<high[a,2]*64-2)
        if not np.any(hit):
            return faces
        a,b,g = a[hit],b[hit],g[hit]
        # Use the actual horizontal projection, including a line for an
        # upright wall. A neighboring block's grade must not cut this wall.
        shapes = shapely.convex_hull(shapely.polygons(p[walls,:,:2]))
        hit = shapely.distance(shapes[a],self.footprints[b]) <= .5
        levels = {}
        for i,h in set(zip(walls[a[hit]].tolist(),g[hit].tolist())):
            levels.setdefault(i,[]).append(h/64)
        if not levels:
            return faces
        result = []
        for i,face in enumerate(faces):
            cuts = levels.get(i)
            if not cuts:
                result.append(face)
                continue
            polygon = [np.r_[v.astype(float),uv] for v,uv in zip(face['p'],face['uv'])]
            pieces = []
            for height in sorted(cuts):
                lower, upper = [], []
                for j,q in enumerate(polygon):
                    prev = polygon[j-1]
                    if (q[2]<height<prev[2]) or (prev[2]<height<q[2]):
                        cross = prev+(q-prev)*((height-prev[2])/(q[2]-prev[2]))
                        cross[2] = height
                        lower.append(cross)
                        upper.append(cross)
                    if q[2]<=height: lower.append(q)
                    if q[2]>=height: upper.append(q)
                pieces.append(lower)
                polygon = upper
            pieces.append(polygon)
            for piece in pieces:
                for j in range(2,len(piece)):
                    corners = np.asarray([piece[0],piece[j-1],piece[j]])
                    new = face.copy()
                    new['p'],new['uv'] = corners[:,:3],corners[:,3:]
                    result.append(new)
            self.count += 1
        return np.asarray(result,dtype=faces.dtype)
