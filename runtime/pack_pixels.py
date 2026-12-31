"""Build native PS1 texture pages, sharing exact pixel patterns and CLUTs."""
from collections import Counter
from pathlib import Path
import json
import re
import struct
from ped_sprites import sprite_sheet

out = Path(__file__).resolve().parents[1] / "build/disc"
uploads = []
palettes = {}
patterns = {}
# VRAM words. Only use rectangles previously owned by the block and overview.
rows = [[576, 1024, 0], [320, 1024, 64], [320, 512, 128]]
rows.append([320+9*16,1024,192])  # Above the map pages and below the building CLUT rows.
rows += [[320, 832, y] for y in range(256, 512, 64)]
rows.append([832,960,384])  # Adjacent to the streamed building mip pages and clear of the debug font.
rows.append([992,1008,384])  # One 4-bit page beside the debug font CLUT.
palette_cursor = 0


def upload(x, y, w, h, data):
    assert len(data) == w*h*2 and len(data) % 4 == 0
    uploads.append(((x, y, w, h), data))


def palette_id(data):
    global palette_cursor
    if data not in palettes:
        words = len(data)//2
        if palette_cursor % 256 + words > 256:
            palette_cursor = (palette_cursor+255)//256*256
        x, y = 320+palette_cursor%256, palette_cursor//256
        if y >= 64:
            raise ValueError("CLUT space exhausted")
        upload(x, y, words, 1, data)
        palettes[data] = (y << 6) | (x >> 4)
        palette_cursor += words
    return palettes[data]


def allocate(width):
    for row in rows:
        x, end, y = row
        x = (x+width-1)//width*width
        if x+width <= end:
            if x > row[0]:
                rows.append([row[0], x, y])
            row[0] = x+width
            return x, y
    raise ValueError("64x64 tile space exhausted")


def tile(raw, fallback=None):
    colors = struct.unpack("<4096H", raw)
    unique = list(dict.fromkeys(colors))
    clut = 0
    if len(unique) <= 256:
        depth = int(len(unique) > 16)
        if depth and fallback:
            palette, indices = fallback
        else:
            lookup = {c:i for i,c in enumerate(unique)}
            indices = bytes(lookup[c] for c in colors)
            palette = struct.pack(f"<{len(unique)}H", *unique).ljust(512 if depth else 32, b"\0")
        pixels = indices if depth else bytes(a | b<<4 for a,b in zip(indices[::2],indices[1::2]))
        # Decode the actual packed bytes and verify every colour and transparency bit.
        decoded = pixels if depth else [v for byte in pixels for v in (byte&15,byte>>4)]
        assert raw == b"".join(palette[2*i:2*i+2] for i in decoded)
        clut = palette_id(palette)
    else:
        depth, pixels = 2, raw
    width = 16 << depth
    key = depth, pixels
    if key not in patterns:
        x, y = allocate(width)
        patterns[key] = x, y
        upload(x, y, width, 64, pixels)
    x, y = patterns[key]
    return (x//64 | (y//256)<<4 | depth<<7, clut, (x%64)*(4>>depth), y%256)


def hud_tile(raw):
    # Reserve one 8-bit GPU tile per HUD icon, including the transparent texel.
    colors = struct.unpack("<4096H", raw)
    frequency = Counter(colors)
    if len(frequency) <= 256:
        return tile(raw)
    palette = [value for value, _ in frequency.most_common() if value][:255]
    lookup = {value:value for value in palette}
    lookup[0] = 0
    def distance(a, b):
        return sum((((a >> shift) & 31) - ((b >> shift) & 31))**2 for shift in (0,5,10))
    for value in frequency.keys() - lookup.keys():
        lookup[value] = min(palette, key=lambda other:distance(value,other))
    return tile(struct.pack("<4096H", *(lookup[value] for value in colors)))


styles = {}
def bind(ref, first, size=64, count=1):
    page, clut, u, v = ref
    for i in range(count):
        x, y = u+(i%(64//size))*size, v+(i//(64//size))*size
        mask = 32-size//8
        command = 0xe2000000 | mask | mask<<5 | (x//8)<<10 | (y//8)<<15
        assert first+i not in styles
        styles[first+i] = (command, page, clut)


def chunks(data, size):
    assert len(data)%size == 0
    return [data[i:i+size] for i in range(0,len(data),size)]


def skin(header, name):
    match = re.search(r'\b'+name+r'\[4096\][^=]*=\s*\{([^}]*)\}', header)
    return struct.pack("<4096H", *map(int, re.findall(r'\d+', match[1])))


for i, raw in enumerate(chunks((out/"BLOCKTEX.BIN").read_bytes(),8192)):
    bind(tile(raw),i)
grid = int(re.search(r'NORTH_GRID_SIZE (\d+)',(out/"north_limits.h").read_text())[1])
north = (out/"NORTH.BIN").read_bytes()
start = 4+grid
for i, raw in enumerate(chunks(north[start:start+7*8192],8192)):
    bind(tile(raw),128+16*i,16,16)
(out/"north-mesh.bin").write_bytes(north[:start]+north[start+7*8192:])
actors = (out/"street_actors.h").read_text()
for name, first, size in [('taxi',240,32),('sentinel',244,32),('bfybe',248,64),
                          ('bmybe',249,64),('taxi_near',80,16),('sentinel_near',96,16)]:
    bind(tile(skin(actors,name+'_skin')), first, size, (64//size)**2)
player_tile=tile(skin((out/"player.h").read_text(),"player_skin"))
assert player_tile[0]>>7==2, "Wardrobe swap expects the retail 16-bit Tommy texture"
bind(player_tile,255)
hud_icons=[hud_tile(raw) for raw in chunks((out/"hud-icons.raw").read_bytes(),8192)]
hud_font=tile((out/"hud-glyphs.raw").read_bytes())
radio_icons=[tile(raw) for raw in chunks((out/"radio-icons.raw").read_bytes(),8192)]
bind(tile((out/"water-tile.raw").read_bytes()),55)
assert 53 not in styles
bind(tile((out/"hotel-front-lod.raw").read_bytes()),53)
roads = []
for record in chunks((out/"ROADTEX.BIN").read_bytes(),2080):
    palette, packed = record[:32], record[32:]
    indices = [i for b in packed for i in (b&15,b>>4)]
    roads.append(tile(b''.join(palette[2*i:2*i+2] for i in indices)))
# Resident and northern road batches share the streamed street paint.
for bindings in ("block-road-bindings.txt","north-road-bindings.txt"):
    for line in (out/bindings).read_text().splitlines():
        texture, slot = map(int, line.split())
        page, clut, u, v = roads[slot]
        styles[texture] = (0xe2000000 | 24 | 24<<5 | (u//8)<<10 | (v//8)<<15, page, clut)
overview = (out/"city-map.bin").read_bytes()
map_palette = overview[:512]
map_tiles = []
radar_cluts = []
for y in range(8):
    for x in range(8):
        base = 512+65536*((y//4)*2+x//4)+(y%4)*64*256+(x%4)*64
        indices = b''.join(overview[base+i*256:base+i*256+64] for i in range(64))
        raw = b''.join(map_palette[2*i:2*i+2] for i in indices)
        map_tiles.append(tile(raw,(map_palette,indices)))
        colors=tuple(dict.fromkeys(struct.unpack("<4096H",raw)))
        assert len(colors)<=16
        # PS1 palette zero is transparent. Bit 15 alone is opaque black
        # on an opaque primitive. Share the pause map's texture indices.
        radar_cluts.append((palette_id(struct.pack("<16H",*[
            0x8000 if (color&31)<22 else 0 for color in colors
        ],*([0]*(16-len(colors))))),))

# Sprites share indexed shapes independently of their palette.
fx = (out/"fx-atlas.bin").read_bytes()
# Only the corona is sampled by the runtime. Street lights and engine blasts share it.
corona = int(re.search(r'^#define FX_TEX_CORONASTAR (\d+)', (out/"fx_data.h").read_text(), re.M)[1])
base = (corona//32)*4096+(corona//16%2)*16*128+(corona%16)*8
shape = b''.join(fx[base+y*128:base+y*128+8] for y in range(16))
upload(0,480,4,16,shape)
upload(256,480,16,1,fx[16384+corona*32:16416+corona*32])

# Two 96x32 indexed sheets between the corona and the first streamed car skin.
ped_tiles = []
for index, name in enumerate(("bfybe", "bmybe")):
    pixels, palette = sprite_sheet(actors, name, struct.unpack("<4096H", skin(actors, name+"_skin")))
    x = 4+index*24
    upload(x,480,24,32,pixels)
    ped_tiles.append((16,palette_id(palette),x*4,224))

# Five directional silhouettes share the 48x32 gap beside the pedestrian
# sheets. Drawn at a few screen pixels, with body paint supplied by the car.
traffic_sheet = bytearray(48*32)
for view in range(5):
    for y in range(16):
        for x in range(16):
            # Front, rear, side and two three-quarter views.
            end = view in (0, 1)
            cabin_left = (3 if end else 4) + max(0, 5-y)//2
            cabin_right = 15-cabin_left if end else 12-max(0, 6-y)//2
            color = 0
            if 1 <= y <= 7 and cabin_left <= x <= cabin_right:
                color = 4 if y < 3 or x in (cabin_left,cabin_right) else 2
            if 7 <= y <= 13:
                color = 4 if y < 10 else 3
                if y == 13:color = 2
                if view != 2 and y in (9,10):
                    lamps = (1,2,13,14) if end else (1,2,6)
                    if x in lamps:color = 5 if view in (0,3) else 6
            if y >= 13 and x in (1,2,3,12,13,14):color = 1
            traffic_sheet[(view//3*16+y)*48+view%3*16+x] = color
traffic_pixels = bytes(a | b<<4 for a,b in zip(traffic_sheet[::2],traffic_sheet[1::2]))
upload(52,480,12,32,traffic_pixels)
traffic_palette = palette_id(struct.pack('<16H',0,0x8842,0xa108,0xd6b5,0xffff,0xe7ff,0x909f,*([0]*9)))
traffic_tile = (16,traffic_palette,208,224)

# Sector-aligned batches reuse the streaming scratch buffer at boot.
for i, raw in enumerate(chunks((out/"landmark-textures.raw").read_bytes(),8192)):
    bind(tile(raw),115+i)

for i, raw in enumerate(chunks((out/"leaf-textures.raw").read_bytes(),8192)):
    bind(tile(raw),32+i)

bind(tile((out/"emergency-skins.raw").read_bytes()),40)

bind(tile((out/"ocean-hotels.raw").read_bytes()),120,32,4)

ground_tiles = [tile(raw) for raw in chunks((out/"ground-view.raw").read_bytes(),8192)]
skyline_tiles, skyline_palettes = [], []
for atlas in chunks((out/"skyline.raw").read_bytes(),256+2048):
    cluts = [palette_id(palette) for palette in chunks(atlas[:256],32)]
    x,y = allocate(16)
    upload(x,y,16,64,atlas[256:])
    skyline_tiles.append((x//64 | (y//256)<<4,cluts[0],(x%64)*4,y%256))
    skyline_palettes.append(cluts)

# Subtiles use a wrapping 32px texture window and additive blending.
neon_images, neon_materials = json.loads((out/"neon-materials.json").read_text())
neon_styles = []
# Last 32 scanlines, past the vehicle skins and corona CLUT on the
# left, and past the final two streamed building mips on the right.
neon_slots=iter([*range(272,320,8),*range(976,1024,8)])
neon_by_pixels={}
for raw in chunks((out/"neon-tiles.raw").read_bytes(),2048):
    if raw not in neon_by_pixels:
        x=next(neon_slots)
        colors=struct.unpack("<1024H",raw)
        palette=list(dict.fromkeys(colors))
        indices=[palette.index(c) for c in colors]
        packed=bytes(a|b<<4 for a,b in zip(indices[::2],indices[1::2]))
        upload(x,480,8,32,packed)
        clut=palette_id(struct.pack("<16H",*(palette+[0]*(16-len(palette)))))
        window=0xe2000000|28|28<<5|((x%64)//2)<<10|28<<15
        neon_by_pixels[raw]=(window,x//64|16|32,clut)
    neon_styles.append(neon_by_pixels[raw])

blob = bytearray()
records, batches = [], []
batch_start = first = 0
def finish():
    global batch_start,first
    blob.extend(bytes(-len(blob)%2048))
    batches.append((batch_start//2048,(len(blob)-batch_start)//2048,first,len(records)-first))
    batch_start,first = len(blob),len(records)

for rect, pixels in uploads:
    if len(blob)-batch_start+len(pixels)>65536:
        finish()
    records.append((*rect,(len(blob)-batch_start)//4))
    blob.extend(pixels)
finish()
(out/"pixels.bin").write_bytes(blob)
with (out/"pixels.h").open("w") as h:
    def table(decl, values):
        print('static const '+decl+'={',file=h)
        for value in values:
            print('{'+','.join(map(str,value))+'},',file=h)
        print('};',file=h)
    page,_,u,v=player_tile
    print("static const RECT suit_destination={%d,%d,64,64};"%((page&15)*64+u,((page>>4)&1)*256+v),file=h)
    print('#define PIXEL_VRAM_BYTES',sum(len(d) for _,d in uploads),file=h)
    print('#define PIXEL_FILE_BYTES',len(blob),file=h)
    table('struct RigidStyle rigid_styles[256]',[styles.get(i,(0,0,0)) for i in range(256)])
    table('struct RigidStyle neon_styles[]',neon_styles[:len(neon_images)])
    table('unsigned char neon_materials[][6]',neon_materials)
    table('struct TextureTile hud_icons[]',hud_icons)
    table('struct TextureTile hud_font[]',[hud_font])
    table('struct TextureTile radio_icons[]',radio_icons)
    table('struct TextureTile ped_tiles[]',ped_tiles)
    table('struct TextureTile traffic_tiles[]',[traffic_tile])
    table('struct RigidStyle road_styles[]',[(0xe2000000 | 24 | 24<<5 | (u//8)<<10 | (v//8)<<15,page,clut)
                                           for page,clut,u,v in roads])
    table('struct RigidStyle ground_styles[]',[(0xe2000000 | 24 | 24<<5 | (u//8)<<10 | (v//8)<<15,page,clut)
                                             for page,clut,u,v in ground_tiles])
    table('struct TextureTile skyline_tiles[]',skyline_tiles)
    table('unsigned short skyline_cluts[][8]',skyline_palettes)
    table('struct TextureTile map_tiles[]',map_tiles)
    print('static const unsigned short radar_cluts[]={'+','.join(str(c[0]) for c in radar_cluts)+'};',file=h)
    table('struct PixelUpload pixel_uploads[]',records)
    table('struct PixelBatch pixel_batches[]',batches)
print(f'Packed {len(patterns)} unique 64x64 images, {len(palettes)} CLUTs, '
      f'1 FX shape, 1 FX palette; {sum(len(d) for _,d in uploads)} VRAM bytes')
