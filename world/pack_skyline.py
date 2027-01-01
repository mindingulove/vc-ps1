# /// script
# dependencies = ["numpy", "pillow", "shapely>=2,<3"]
# ///
"""Keep small orthographic building views resident across CD page changes."""
from pathlib import Path
from bisect import bisect_left, bisect_right
import json
import math
import struct
import sqlite3
import sys
import numpy as np
from PIL import Image
from foliage import is_foliage
from skyline_footprints import RoadCrossings

world = Path(__file__).resolve().parents[1] / "build/world"
out = world.parent / "disc"
names = json.loads((world / "near-building.json").read_text())
placement_ids = list(map(int, (world / "building-view-ids.txt").read_text().split()))
views = np.memmap(world / "building-views.raw", mode="r",
                  dtype=[("box", "<f4", (8, 3)), ("rgba", "u1", (5, 32, 32, 4))])
assert len(views) == len(placement_ids)
# Keep both street and rear elevations of these adjoining Ocean Drive hotels.
hotel_names = ("xod_macalpin_dy", "od_tides3_dy", "deco_buildkb09", "od_colony_dy")
hotel_boxes = []
hotel_tiles = []
sprites = []
records = []
regions = []
models = {}
crossings = RoadCrossings(world, names)
def corner_clearance(roof, width, depth):
    # The elevation texture cannot describe empty space behind a rectangle's
    # front edge. Measure that error in metres using the occupied plan view.
    y, x = np.nonzero(roof[:, :, 3] >= 96)
    if not len(x):
        return 0
    error = max(np.hypot((x-u)*width/32, (y-v)*depth/32).min()
                for u in (0, 31) for v in (0, 31))
    # At 170 px focal length this limits the apparent offset to about 20 px.
    # Detailed building pages stream within 128 m. Beyond that keep the skyline.
    return min(128, math.ceil(error * 8.5)) if error > 2 else 0


for placement, view in zip(placement_ids, views):
    name = names[placement][0].lower()
    if name in {"od_bighotel_dy","buildingsite2","buildingground40","buildingground50","bldngst2mesh"}:continue  # Resident mesh retains the hotel wings and roof.
    if name.startswith("od_dirty"):continue  # Separate translucent grime overlay.
    if is_foliage(name) or any(s in name for s in ("bridg", "land0", "land1", "coast", "grass", "fence", "billbrd", "terrain", "jetty")):
        continue
    box = view["box"]
    if box[0,2] < -6 and box[4,2] < 4:
        continue  # Submerged seawalls cannot stand in for buildings.
    center = box[:4].mean(axis=0)
    axes = (box[1] - box[0], box[2] - box[0])
    width, depth = (np.linalg.norm(v[:2]) for v in axes)
    height = box[4, 2] - center[2]
    if height < 4 or min(width, depth) < 3 or max(width, depth) < 8:
        continue
    if name in hotel_names and -230 < center[1] < -70:
        sheet = Image.new("RGBA",(32,32))
        for side,rgba in enumerate(view["rgba"]):
            sheet.paste(Image.fromarray(rgba).resize((16,10),Image.Resampling.BOX),
                        ((side%2)*16,(side//2)*10))
        hotel_tiles.append(sheet)
        hotel_boxes.append(np.rint(box*64).astype(int))
        continue
    facades = []
    for axis in ((0, 1), (2, 3)):
        face = max(axis, key=lambda i: np.count_nonzero(view["rgba"][i, :, :, 3]))
        facades.append(Image.fromarray(view["rgba"][face]))
    sides = [face.resize((8, 8), Image.Resampling.BOX) for face in facades]
    if max(np.count_nonzero(np.asarray(side)[:, :, 3] > 120) for side in sides) < 18:
        continue
    angle = round(math.atan2(axes[0][1], axes[0][0]) * 256 / math.tau) % 256
    # Broad, low district meshes include streets and open courtyards.
    # A solid box cannot stand in for these from inside the district.
    owner = placement if height>=12 and not name.startswith("starblocks") else 0x7fff
    if crossings.crosses(box, opposite_only=True):
        # A district-sized rectangle can put a wall across a through street.
        # Crop the existing elevations to the occupied parts of the footprint.
        parts = list(crossings.parts(placement, box, opposite_only=True))
        if parts:
            atlas_sprite = len(sprites)
            sprites.append(sides)
        for lo, hi in parts:
            pos = box[0] + ((lo[0]+hi[0])*axes[0] + (lo[1]+hi[1])*axes[1])/2
            sprite = 0x4000 | len(regions)
            first = np.clip(np.floor(lo*8).astype(int), 0, 7)
            last = np.clip(np.ceil(hi*8).astype(int)-1, first, 7)
            regions.append((atlas_sprite, first[1], last[1], first[0], last[0], 0, 7))
            records.append((round(pos[0]), round(pos[1]), round(center[2]), sprite,
                            max(1, round(width*(hi[0]-lo[0])/2)),
                            max(1, round(depth*(hi[1]-lo[1])/2)),
                            round(height), owner&127, angle, owner>>7))
        continue
    # A corner street can separate several wings. Keep each occupied footprint
    # and its own roof height, reusing the same atlas slot as the original box.
    corner_parts = []
    if owner != 0x7fff and crossings.crosses(box):
        corner_parts = list(crossings.parts(placement, box, with_roof=True))
        if len(corner_parts) < 2:
            corner_parts = []

    def store_corner_parts(sprite):
        for lo, hi, roof in corner_parts:
            middle = (lo+hi)/2
            pos = box[0] + middle[0]*axes[0] + middle[1]*axes[1]
            uv0 = np.clip(np.floor(lo*8).astype(int), 0, 7)
            uv1 = np.clip(np.ceil(hi*8).astype(int)-1, 0, 7)
            upper = max(0, min(7, math.floor((box[4,2]-roof)*8/height)))
            region = 0x4000 | len(regions) | (sprite & 0x8000)
            regions.append((sprite & 0x7fff, uv0[1], uv1[1], uv0[0], uv1[0], upper, 7))
            records.append((round(pos[0]), round(pos[1]), round(center[2]), region,
                            max(1, round(width*(hi[0]-lo[0])/2)), max(1, round(depth*(hi[1]-lo[1])/2)),
                            max(1, round(roof)-round(center[2])), owner&127, angle, owner>>7))

    masks = [np.asarray(face)[:, :, 3] >= 96 for face in facades]
    # A penthouse on a medium-rise hotel can be as recessed as a tower.
    # Measure the upper silhouette in metres before choosing a flat box.
    def setback(mask, extent):
        upper = np.flatnonzero(mask[:8].any(axis=0))
        base = np.flatnonzero(mask[16:].any(axis=0))
        if not len(upper) or not len(base):
            return False
        lost = max(upper[0]-base[0],base[-1]-upper[-1])
        return lost>=8 and extent*lost/32>=10

    if height >= 80 or (height>=20 and any(setback(m,e) for m,e in zip(masks,(depth,width)))):
        # Follow the silhouette of each storey band in both orthographic views.
        # A setback must move the visible wall inward along the depth axis too.
        bands = []
        for top in range(0, 32, 4):
            bounds = [np.flatnonzero(mask[top:top+4].any(axis=0)) for mask in masks]
            if any(not len(span) for span in bounds):
                continue
            intervals = tuple(((int(span[0])//2)*2, (int(span[-1])//2+1)*2) for span in bounds)
            if bands and bands[-1][1] == top and bands[-1][2] == intervals:
                bands[-1] = bands[-1][0], top+4, intervals
            else:
                bands.append((top, top+4, intervals))
        atlas_sprite = len(sprites)
        sprites.append(sides)
        if corner_parts:
            store_corner_parts(atlas_sprite)
            continue
        # A facade pixel covers several metres on a tall building. A single
        # terrace rail in that pixel must not extrude the podium up to the
        # next whole band. Fit the transition to the placed vertex heights.
        first, end = crossings.offsets[placement:placement+2]
        vertices = crossings.mesh["points"][first:end].reshape(-1,3)
        xy = vertices[:,:2] - box[0,:2]
        local = [xy @ axis[:2] * (32 / extent**2) for axis, extent in zip(axes, (width, depth))]
        levels = {edge: round(center[2]+height*(32-edge)/32) for band in bands for edge in band[:2]}
        for upper, lower in zip(bands, bands[1:]):
            _, edge, (v, u) = upper
            lower_v, lower_u = lower[2]
            if (edge != lower[0] or lower_u[0] > u[0] or lower_u[1] < u[1]
                    or lower_v[0] > v[0] or lower_v[1] < v[1]):
                continue
            outside = ((local[0] < u[0]-.05) | (local[0] > u[1]+.05) |
                       (local[1] < v[0]-.05) | (local[1] > v[1]+.05))
            z = vertices[outside, 2]
            z = z[(z > levels[lower[1]]) & (z <= levels[edge])]
            if len(z):
                levels[edge] = math.ceil(float(z.max()))
        for top, bottom, (v, u) in bands:
            pos = box[0] + axes[0]*(sum(u)/64) + axes[1]*(sum(v)/64)
            base, roof = levels[bottom], levels[top]
            sprite = 0x4000 | len(regions)
            regions.append((atlas_sprite,v[0]//4,(v[1]-1)//4,u[0]//4,(u[1]-1)//4,top//4,(bottom-1)//4))
            records.append((round(pos[0]), round(pos[1]), base, sprite,
                            max(1,round(width*(u[1]-u[0])/64)),
                            max(1,round(depth*(v[1]-v[0])/64)), roof-base, owner&127, angle, owner>>7,
                            corner_clearance(view["rgba"][4], width, depth)))
        continue
    # Repeated placements of the same model share its facade art. The
    # local box axes can exchange places after rotation in world space.
    if name in models:
        sprite = models[name]
        reference = np.asarray([np.asarray(side) for side in sprites[sprite]], dtype=np.int32)
        current = np.asarray([np.asarray(side) for side in sides], dtype=np.int32)
        if np.sum((current-reference[::-1])**2) < np.sum((current-reference)**2):
            sprite |= 0x8000
    else:
        sprite = models[name] = len(sprites)
        sprites.append(sides)
    if corner_parts:
        store_corner_parts(sprite)
        continue
    records.append((round(center[0]), round(center[1]), round(center[2]), sprite,
                    round(width / 2), round(depth / 2), round(height), owner&127, angle, owner>>7,
                    corner_clearance(view["rgba"][4], width, depth)))
# The open construction floors, scaffold and excavated ground need a shared
# silhouette while their independently streamed high-detail pages arrive.
sys.path.insert(0,str(world.parents[1]/".deps/DragonFF"))
from gtaLib.dff import dff
site_points={}
site_faces=[]
site_textures={}
site_origin=np.array([-100,904,0])
world_origin=np.array([216.6577148,-1275.393677,9.697433472])
with sqlite3.connect(world/"vice-city.db") as db:
    for model in ("lodldingground40","lodldingground50","lodldingsite2","lodngst2mesh"):
        placement=db.execute("SELECT x,y,z,sx,sy,sz,qx,qy,qz,qw FROM placements WHERE model=?",(model,)).fetchone()
        assert placement[3:]==(1,1,1,0,0,0,1)
        pos=np.asarray(placement[:3])-world_origin-site_origin
        source=dff()
        source.load_memory(db.execute("SELECT data FROM assets WHERE name=?",(model+".dff",)).fetchone()[0])
        geometry=source.clumps[0].geometry_list[0]
        for face in geometry.triangles:
            texture=geometry.materials[face.material].textures[0].name.lower()
            if texture not in site_textures:
                files=sorted((world/"textures").glob("*/"+texture+".png"))
                path=next((p for p in files if p.parent.name=="lodnbchw"),files[0])
                with Image.open(path) as im:tile=im.convert("RGBA").resize((8,8),Image.Resampling.BOX)
                site_textures[texture]=len(sprites)
                sprites.append([tile,tile])
            ids=[];uv=[]
            for i in (face.a,face.b,face.c):
                pt=tuple(np.rint((pos+geometry.vertices[i])*64).astype(int))
                ids.append(site_points.setdefault(pt,len(site_points)))
                coord=geometry.uv_layers[0][i]
                uv.append([round(coord.u*8),round(coord.v*8)])
            uv=np.asarray(uv)
            uv-=8*(uv.min(axis=0)//8)
            site_faces.append((ids,uv.flatten()%256,list(site_textures).index(texture)))
with (out/"construction_lod.h").open("w") as f:
    print("static const struct Point site_points[]={",file=f)
    for x,y,z in site_points:print("{%d,%d,%d,0},"%(x,y,z),file=f)
    print("};\nstatic const struct Face site_faces[]={",file=f)
    for face_ids,uv,index in site_faces:
        print("{{%s},{%s},46,%d}," % (",".join(map(str,face_ids)),",".join(map(str,uv)),index),file=f)
    print("};\nstatic const unsigned short site_sprites[]={"+",".join(map(str,site_textures.values()))+"};",file=f)
    print("static const struct Mesh site_lod={site_points,site_faces,COUNT(site_points),COUNT(site_faces)};",file=f)
assert len(hotel_boxes)==len(hotel_names)
atlas=Image.new("RGBA",(64,64))
for i,sheet in enumerate(hotel_tiles):
    atlas.paste(sheet,((i%2)*32,(i//2)*32))
rgb=np.asarray(atlas.convert("RGB").quantize(15).convert("RGB"),dtype=np.uint16)>>3
words=rgb[:,:,0] | rgb[:,:,1]<<5 | rgb[:,:,2]<<10
(out/"ocean-hotels.raw").write_bytes(np.where(np.asarray(atlas)[:,:,3]<96,0,np.where(words,words,0x8000)).astype("<u2").tobytes())
records.sort(key=lambda r: r[1])
skyline_range, visibility_cell = 384, 16
ys = [r[1] for r in records]
# Bound the padded square before frustum rejection, including camera-cell corners.
width = 2 * skyline_range + visibility_cell
capacity = 1
for bottom in sorted(set(ys)):
    strip = records[bisect_left(ys, bottom):bisect_right(ys, bottom + width)]
    xs = sorted(record[0] for record in strip)
    capacity = max(capacity, max(bisect_right(xs, x + width) - i for i, x in enumerate(xs)))
# Only promote a skyline to driving LOD for a complete street-side building.
# Keep open roads, courtyards crossed by a road, and ground placements detailed.
owners = {r[7] | r[9] << 7 for r in records}
driving_bounds = {}
for placement, view in zip(placement_ids, views):
    name, count = names[placement]
    hotel = name.endswith("_dy") and name.startswith(("od_", "odn_", "xod_"))
    studio = name in {"ci_astage", "ci_bstage", "ci_cstage", "ci_industrial1",
                      "ci_mansion1", "ci_mansion2"}
    if placement not in owners or count < 128 or not (hotel or studio):
        continue
    box = view["box"]
    if crossings.crosses(box):
        continue
    low = np.floor(box.min(axis=0)).astype(int)
    high = np.ceil(box.max(axis=0)).astype(int)
    driving_bounds[placement] = (low[0], low[1], high[0], high[1], low[2], high[2])
assert len(driving_bounds) <= 255
with (out / "skyline.h").open("w") as f:
    print(f"enum {{ SKYLINE_RANGE={skyline_range}, VIS_CELL={visibility_cell}, SKYLINE_CAPACITY={capacity} }};", file=f)
    print("static const unsigned char driving_lod_index[]={0,",file=f)
    for index, owner in enumerate(driving_bounds, 1):
        print(f"[{owner}]={index},",file=f)
    print("};",file=f)
    print("static const struct {short x0,y0,x1,y1,base,roof;} driving_lods[]={{0},",file=f)
    for bounds in driving_bounds.values():
        print("{"+",".join(map(str,bounds))+"},",file=f)
    print("};",file=f)
    print("static const struct Point ocean_hotels[][8]={",file=f)
    for box in hotel_boxes:
        assert np.abs(box).max()<32768
        print("{"+",".join("{%d,%d,%d,0}"%tuple(p) for p in box)+"},",file=f)
    print("};",file=f)
    print("static const struct {unsigned short sprite; unsigned char uv[6];} skyline_regions[]={",file=f)
    for sprite,*uv in regions:
        print("{%d,{%s}}," % (sprite,",".join(map(str,uv))),file=f)
    print("};",file=f)
    sine = [round(math.sin(i*math.tau/256)*4096) for i in range(256)]
    print("static const short skyline_sine[256]={"+",".join(map(str,sine))+"};",file=f)
    print("static const struct SkylineBuilding skyline[]={", file=f)
    for r in records:
        print("{%s}," % ",".join(map(str,r)), file=f)
    print("};", file=f)
with (out / "skyline.raw").open("wb") as f:
    for first in range(0, len(sprites), 32):
        pixels = np.zeros((64,64), dtype="u1")
        for row in range(8):
            strip = Image.new("RGBA", (64,8))
            start = first + 4*row
            for j, sides in enumerate(sprites[start:start+4]):
                for i, side in enumerate(sides):
                    strip.paste(side, (16*j+8*i,0))
            # Four buildings share a palette, preserving local window and
            # wall colors. Entry zero cuts out the sky above each roofline.
            colors = strip.convert("RGB").quantize(15, dither=Image.Dither.NONE)
            palette = (colors.getpalette()+[0]*45)[:45]
            words = [((r>>3) | (g>>3)<<5 | (b>>3)<<10) or 0x8000
                     for r,g,b in zip(palette[::3],palette[1::3],palette[2::3])]
            f.write(struct.pack("<16H",0,*words))
            pixels[row*8:row*8+8] = np.where(np.asarray(strip.getchannel("A"))>=96,np.asarray(colors)+1,0)
        f.write((pixels[:,::2] | pixels[:,1::2]<<4).tobytes())
print(len(records), "resident skyline placements,", len(sprites), "distinct models")
