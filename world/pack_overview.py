# /// script
# dependencies = ["Pillow>=10,<13","numpy"]
# ///
"""Pack the registered reference road lines into native PS1 map tiles."""
from pathlib import Path
from PIL import Image, ImageDraw
import numpy as np
import struct
root=Path(__file__).resolve().parents[1]
# Project drivable triangles into the same north-up coordinates as map_coord.
world=root/"build/world"
materials=np.memmap(world/"city-material.raw",mode="r",dtype=[("uv","<f4",(3,2)),("image","<u4")])
mesh=np.memmap(world/"city-mesh.raw",mode="r",dtype=[("xyz","<f4",(3,3)),("color","u1",4)])
asphalt=list(map(int,(world/"asphalt-ids.txt").read_text().split()))
mask=Image.new("L",(2048,2048))
draw=ImageDraw.Draw(mask)
for tri in mesh["xyz"][np.isin(materials["image"],asphalt)]:
    draw.polygon([((2897+x)*2048/4500,(3415-y)*2048/4500) for x,y,z in tri.tolist()],fill=255)
indexed=mask.resize((512,512),Image.Resampling.LANCZOS).point(lambda v:round(v/17)).convert("P")
background=(255,255,255)
road=(0,0,0)
indexed.putpalette([round(a+(b-a)*i/15) for i in range(16) for a,b in zip(background,road)]+[0]*720)
palette=indexed.getpalette()
with (root/"build/disc/city-map.bin").open("wb") as f:
    for i in range(256):
        r,g,b=palette[3*i:3*i+3]
        value=(r>>3)|((g>>3)<<5)|((b>>3)<<10)
        f.write(struct.pack("<H",value or 0x8000))
    for y in [0,256]:
        for x in [0,256]:f.write(indexed.crop((x,y,x+256,y+256)).tobytes())
