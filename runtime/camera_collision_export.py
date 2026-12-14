"""Bake camera clearance for every placed solid in the playable block."""
import math
from mathutils.bvhtree import BVHTree

def export(solids,out):
    grids=[]
    with out.open("w") as f:
        for kind,points,polys in solids:
            tree=BVHTree.FromPolygons(points,polys,all_triangles=True)
            x0=math.floor(min(p.x for p in points))-1
            y0=math.floor(min(p.y for p in points))-1
            width=2*(math.ceil(max(p.x for p in points))+1-x0)
            height=2*(math.ceil(max(p.y for p in points))+1-y0)
            f.write(f"static const uint32_t camera_cells_{kind}[]={{\n")
            for y in range(height):
                row=[]
                for x in range(width):
                    mask=0
                    for z in range(32):
                        center=(x0+(x+.5)/2,y0+(y+.5)/2,(z+.5)/4)
                        if tree.find_nearest(center,.575)[0] is not None:
                            mask|=1<<z
                    row.append(str(mask))
                f.write(",".join(row)+",\n")
            f.write("};\n")
            grids.append((kind,x0*64,y0*64,width,height))
            if kind!=1:print("Palm COL",kind,tuple(round(sum(p[i] for p in points)/len(points),2) for i in range(3)))
        f.write("static const struct CameraGrid camera_grids[]={\n")
        for kind,x,y,w,h in grids:
            f.write(f"{{camera_cells_{kind},{x},{y},{w},{h},{kind}}},\n")
        f.write("};\n")
