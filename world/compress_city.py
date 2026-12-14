# /// script
# dependencies = ["lz4"]
# ///
"""Build the sector-addressed runtime bank. Arrival packs use the raw cells."""
from pathlib import Path
from itertools import accumulate, count as counter
import re
import struct

import lz4.block
from city_visibility import prepare_cell

out = Path(__file__).resolve().parents[1] / "build/disc"
header = (out / "city_index.h").read_text()
links = int(re.search(r"#define CITY_LINKS \((\d+)\)", header)[1])
with (out / "CITY.BIN").open("rb") as source, (out / "city-stream.bin").open("wb") as stream:
    max_points = 0
    slot_groups = [0]*9
    slot_bytes = [0]*9
    entries = counter()
    def field(name):
        return int(re.search(rf"#define CITY_{name} \((-?\d+)\)", header)[1])
    width,xmin,ymin=field("W"),field("XMIN"),field("YMIN")
    row_bytes=[[0]*3 for _ in range(field("H"))]
    row_groups=[[0]*3 for _ in row_bytes]
    def pack(match):
        global max_points
        index=next(entries)
        sector, count = map(int, match.groups())
        if not count:
            return "{0,0,0}"
        source.seek(sector * 2048)
        raw = source.read(count * 2048)
        assert len(raw) == count * 2048
        points,faces=struct.unpack_from("<II",raw)
        row=index//width
        col=(xmin+index%width)%3
        row_groups[row][col]=max(row_groups[row][col],(faces+23)//24)
        max_points=max(max_points,points)
        # Pixel uploads, baked bounds and sector padding do not occupy the resident cell.
        _, nf, nn, _ = struct.unpack_from("<4I", raw)
        nodes = (16+2080+6144+8*points+14*nf+3)&~3
        road = nodes+nn*(8+4*links)+2080
        rows = road+4+20*struct.unpack_from("<I",raw,road)[0]
        walls = rows+2*(129+struct.unpack_from("<H",raw,rows+128)[0])
        end = walls+2*(65+struct.unpack_from("<H",raw,walls+128)[0])
        row_bytes[row][col]=max(row_bytes[row][col],(end-16-2*2080+3)&~3)
        raw = prepare_cell(raw, links)
        data = lz4.block.compress(raw, store_size=False)
        assert lz4.block.decompress(data, uncompressed_size=len(raw)) == raw
        stored = struct.pack("<I", len(data)) + data
        stored += bytes(-len(stored) % 2048)
        if len(stored) >= len(raw):
            stored = raw
        start = stream.tell() // 2048
        assert start <= 65535 and count <= 255
        stream.write(stored)
        return f"{{{start},{count},{len(stored)//2048}}}"

    header = re.sub(r"\{(\d+),(\d+)\}", pack, header)
    print("City sectors:", source.seek(0, 2)//2048, "->", stream.tell()//2048)
# Three consecutive rows have distinct slot banks. Within each map row,
# assign the largest column to the same buffer so dense cells share capacity.
row_slots=[]
for row,sizes in enumerate(row_bytes):
    mapping=[0]*3
    for rank,col in enumerate(sorted(range(3),key=sizes.__getitem__)):
        slot=3*((ymin+row)%3)+rank
        mapping[col]=slot
        slot_bytes[slot]=max(slot_bytes[slot],sizes[col])
        slot_groups[slot]=max(slot_groups[slot],row_groups[row][col])
    row_slots.append("{"+",".join(map(str,mapping))+"}")
offsets=list(accumulate(slot_groups,initial=0))
pool=list(accumulate(slot_bytes,initial=0))
limits=("static const unsigned char city_row_slots[][3]={"+",".join(row_slots)+"};\n"
        +f"#define CITY_RESIDENT_BYTES {pool[-1]}\nstatic const unsigned int city_storage_offset[]={{"+",".join(map(str,pool))+"};\n"
        +f"#define CITY_MAX_POINTS {max_points}\n#define CITY_MAX_GROUPS {max(slot_groups)}\n"
        f"#define CITY_GROUP_STORAGE {offsets[-1]}\nstatic const unsigned short city_group_offsets[]={{"
        + ",".join(map(str,offsets))+"};\n")
(out / "city_cd.h").write_text(limits+header)
