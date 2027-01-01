# /// script
# dependencies = ["Pillow>=10,<13","numpy"]
# ///
"""Register distant ground textures to the same world coordinates as city cells."""
from pathlib import Path
import json
import numpy as np
import re
import struct
from PIL import Image, ImageDraw
from foliage import LEAF_IMAGES, FIRST_LEAF_TEXTURE

world = Path(__file__).resolve().parents[1] / "build/world"
out = world.parent / "disc"
header = (out / "city_index.h").read_text()
def dim(key):
    return int(re.search(r"#define CITY_" + key + r" \((-?\d+)\)", header)[1])

top = Image.open(world / "streets-top.png").convert("RGB")
scale = top.width / 4500
# Small lawns can disappear in the overview render. Use the placed retail
# surfaces for coverage and exclude paved surfaces crossing the same footprint.
paths = json.loads((world / "city-images.json").read_text())
grass = {i for i, name in enumerate(paths) if Path(name).stem == "grass_128hv"}
roads = {int(line.split()[0]) for line in (world / "road-ids.txt").read_text().splitlines()}
refs = np.memmap(world / "city-material.raw", dtype=[("uv", "<f4", (3, 2)), ("image", "<u4")], mode="r")
mesh = np.memmap(world / "city-mesh.raw", dtype=[("xyz", "<f4", (3, 3)), ("rgba", "u1", 4)], mode="r")
mask = Image.new("L", top.size)
draw = ImageDraw.Draw(mask)
for materials, value in ((grass, 255), (roads - grass, 0)):
    triangles = mesh["xyz"][np.isin(refs["image"], list(materials))]
    normals = np.cross(triangles[:, 1] - triangles[:, 0], triangles[:, 2] - triangles[:, 0])
    for tri in triangles[abs(normals[:, 2]) > np.maximum(abs(normals[:, 0]), abs(normals[:, 1]))]:
        draw.polygon([((216.6577148 + x + 2680)*scale, (2140 + 1275.393677 - y)*scale)
                      for x, y, _ in tri.tolist()], fill=value)
grass_color = Image.open(paths[min(grass)]).convert("RGB").resize((1, 1), Image.Resampling.BOX).getpixel((0, 0))
top.paste(grass_color, (0, 0, *top.size), mask)
cols = (dim("W") + 15) // 16
rows = (dim("H") + 15) // 16
with (out / "ground-view.raw").open("wb") as dest:
    def tile(x, y, cells):
        # Land vertices sit at cell centers. Pixel rows grow toward world north.
        left = (216.6577148 + x*64 + 32 + 2680)*scale
        bottom = (2140 + 1275.393677 - y*64 - 32)*scale
        image = top.transform((cells*64,cells*64), Image.Transform.AFFINE,
                           (scale,0,left,0,-scale,bottom), Image.Resampling.BILINEAR).resize((64,64), Image.Resampling.BOX)
        rgb = image.quantize(16, dither=Image.Dither.NONE).convert("RGB")
        dest.write(struct.pack("<4096H", *(0x8000 | (r>>3) | (g>>3)<<5 | (b>>3)<<10 for r,g,b in rgb.getdata())))
    for y in range(rows):
        for x in range(cols):
            tile(dim("XMIN")+16*x,dim("YMIN")+16*y,16)
    for y in (-4,0,4):
        for x in (-4,0):
            tile(x,y,4)

with (out / "ground-view.h").open("w") as h:
    print(f"enum {{ GROUND_COLS={cols}, GROUND_CITY_TILES={cols*rows} }};",file=h)

# The 64 m overview grid follows road grade. Preserve the raised bank at
# the west end of the northern boulevard until its detailed cells stream in.
bank = mesh["xyz"][np.isin(refs["image"], list(grass))]
bank = bank[(bank[:,:,0].min(1) < 12) & (bank[:,:,0].max(1) > -66) &
            (bank[:,:,1].min(1) < 2596) & (bank[:,:,1].max(1) > 2514)]
origin = np.array([-24, 2556, 0])
vertices, faces = np.unique(np.rint((bank-origin)*64).astype(int).reshape(-1,3),
                            axis=0, return_inverse=True)
assert len(vertices) < 256 and (abs(vertices) <= 32767).all()
with (out / "ground-view.h").open("a") as h:
    print("static const struct Point north_bank_points[]={", file=h)
    for x, y, z in vertices:
        print(f"{{{x},{y},{z},0}},", file=h)
    print("};\nstatic const unsigned char north_bank_faces[][3]={", file=h)
    for a, b, c in faces.reshape(-1,3):
        print(f"{{{a},{b},{c}}},", file=h)
    print("};", file=h)
    print("static const unsigned char north_bank_color[]={%d,%d,%d};" % grass_color, file=h)

with (out / "leaf-textures.raw").open("wb") as dest:
    for name in LEAF_IMAGES:
        rgba = Image.open(world/"textures/generic"/(name+".png")).convert("RGBA").resize((64,64),Image.Resampling.LANCZOS)
        colors = rgba.convert("RGB").quantize(15,dither=Image.Dither.NONE).convert("RGB")
        dest.write(struct.pack("<4096H", *(0 if a<96 else 0x8000 | (r>>3) | (g>>3)<<5 | (b>>3)<<10
                                          for (r,g,b),a in zip(colors.getdata(),rgba.getchannel("A").getdata()))))
    print(f"Packed {len(LEAF_IMAGES)} foliage textures starting at material {FIRST_LEAF_TEXTURE}")
