"""Recover the North Beach bridge parapets from their original pavement seams."""
from pathlib import Path
import json
import numpy as np

out = Path(__file__).resolve().parents[1] / "build/disc"
world = out.parent / "world"
paths = [Path(p) for p in json.loads((world/"city-images.json").read_text())]
material = np.memmap(world/"city-material.raw",mode="r",dtype=[("uv","<f4",6),("img","<u4")])
triangles = np.memmap(world/"city-mesh.raw",mode="r",dtype=[("p","<f4",(3,3)),("color","u1",4)])
def placed(stems):
    ids = [i for i,p in enumerate(paths) if p.parent.name=="nbwbridge" and p.stem in stems]
    return np.rint(triangles["p"][np.isin(material["img"],ids)]*64).astype(int)

heights = {}
for tri in placed({"bigbrick"}):
    for x,y,z in tri:
        heights.setdefault((x,y),set()).add(z)
rails = set()
for tri in placed({"kbpavement_testconc","kbpavement_test"}):
    for a,b in zip(tri,np.roll(tri,1,axis=0)):
        def raised(p):
            return [h for h in heights.get(tuple(p[:2]),()) if 20<=h-p[2]<=46]
        ha,hb=raised(a),raised(b)
        if ha and hb and np.linalg.norm(a[:2]-b[:2])>=2*64:
            ends=sorted([(*a,max(ha)),(*b,max(hb))])
            rails.add(tuple(v for end in ends for v in end))
assert rails
# Store XY in local coordinates so map Y fits signed shorts.
origin=np.array(sorted(rails))[:,[0,1]].min(axis=0)
with (out/"bridge_rails.h").open("w") as f:
    print(f"#define RAIL_X {origin[0]}\n#define RAIL_Y {origin[1]}",file=f)
    extent=np.array(sorted(rails))[:,[0,1,4,5]].reshape(-1,2).max(axis=0)-origin
    print(f"#define RAIL_W {extent[0]}\n#define RAIL_H {extent[1]}",file=f)
    print("static const short bridge_rails[][8]={",file=f)
    for row in sorted(rails):
        v=np.array(row)-[*origin,0,0,*origin,0,0]
        assert abs(v).max()<32768
        print("{"+",".join(map(str,v))+"},",file=f)
    print("};",file=f)
    # Join the two continuous kerb lines at their authored grade changes.
    # This interior surface closes the deck underneath the textured sections.
    links = {}
    for row in rails:
        a, b = tuple(row[:3]), tuple(row[4:7])
        links.setdefault(a, set()).add(b)
        links.setdefault(b, set()).add(a)
    sides = []
    remaining = set(links)
    while remaining:
        side = {remaining.pop()}
        pending = list(side)
        while pending:
            neighbours = links[pending.pop()] & remaining
            remaining.difference_update(neighbours)
            side.update(neighbours)
            pending.extend(neighbours)
        sides.append(np.asarray(sorted(side, key=lambda p: p[1])))
    assert len(sides) == 2 and all(np.all(np.diff(side[:,1]) > 0) for side in sides)
    left, right = sorted(sides, key=lambda side: side[:,0].mean())
    low, high = max(left[0,1],right[0,1]), min(left[-1,1],right[-1,1])
    levels = sorted({y for x,y,z in links if low <= y <= high})
    print("static const short bridge_sections[][5]={",file=f)
    for y in levels:
        row=[y-origin[1]]
        for side in (left,right):
            x,z=(round(np.interp(y,side[:,1],side[:,k])) for k in (0,2))
            row.extend((x-origin[0],z-10))
        print("{"+",".join(map(str,row))+"},",file=f)
    print("};",file=f)
print(len(rails),"bridge parapet segments")
