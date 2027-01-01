# /// script
# dependencies = ["lz4"]
# ///
"""Place the first street facades in the same disc read as their region index."""
from pathlib import Path
import sys
import re
import struct
from functools import lru_cache

import lz4.block

out = Path(__file__).resolve().parents[1] / "build/disc"
header = (out / "building_index.h").read_text()
def define(name):
    return int(re.search(r"#define REGION_" + name + r"\s+(-?\d+)", header)[1])

xmin, ymin, width = map(define, ("X", "Y", "W"))
regions = [(int(a), int(b)) for a,b in re.findall(r"\{(\d+),(\d+)\}", header)]
# The first 12 sectors of page_input stay free to unpack one facade.
city_limits = (out / "city_cd.h").read_text()
city_sectors = int(re.search(r"#define CITY_SECTORS \((\d+)\)", city_limits)[1])
read_sectors = max(city_sectors, 16) - 12
new_index = []
bundled = 0
with (out/"BLDFAR.BIN").open("rb") as directory, (out/(sys.argv[1] if len(sys.argv)>1 else "BLDNEAR.BIN")).open("rb") as meshes, (out/"BLDSTART.BIN").open("wb") as dest:
    @lru_cache(maxsize=512)
    def pack_mesh(sector, count):
        meshes.seek(sector * 2048)
        data = meshes.read(count * 2048)
        if len(data) != count * 2048:
            raise ValueError(f"Truncated building page at sector {sector}")
        return lz4.block.compress(data, mode="high_compression", compression=9, store_size=False)

    for i,(sector,count) in enumerate(regions):
        if not count:
            new_index.append((0,0))
            continue
        directory.seek(sector*2048)
        size, compressed = struct.unpack("<II", directory.read(8))
        payload = directory.read(compressed or size)
        raw = lz4.block.decompress(payload, uncompressed_size=size) if compressed else payload
        _, offset, n, _ = struct.unpack_from("<4I", raw)
        refs = list(struct.iter_unpack("<I7hH", raw[offset:offset+n*20]))
        x,y = (xmin+i%width)*128, (ymin+i//width)*128
        # Choose pages covering different approaches inside the 128 m region.
        chosen = []
        for u,v in [(64,64),(32,32),(96,96),(96,32),(32,96),(64,16),(112,64),(64,112),(16,64)]:
            def score(j):
                _,ox,oy,oz,left,bottom,right,top,_ = refs[j]
                dx=max(0,left-x-u,x+u-right)
                dy=max(0,bottom-y-v,y+v-top)
                return dx*dx+dy*dy+(max(oz-12,0)**2)//5, (ox-x-u)**2+(oy-y-v)**2
            if refs:
                candidate=min(range(n),key=score)
                if candidate not in chosen:
                    chosen.append(candidate)
        # A smaller index leaves room for more complete facades in the first read.
        packed_index = lz4.block.compress(raw, mode="high_compression", compression=9, store_size=False)
        if len(packed_index) < len(payload):
            payload, compressed = packed_index, len(packed_index)
        record = bytearray(struct.pack("<II",size,compressed)+payload)
        record.extend(bytes(-len(record)%4))
        count_offset = len(record)
        record.extend(bytes(4))
        if len(record) > read_sectors * 2048:
            raise ValueError(f"Region {i} directory exceeds the runtime read buffer")
        selected = set()

        for j in chosen:
            sector, sectors = refs[j][0], refs[j][-1]
            if sector in selected or not 0 < sectors <= 12:
                continue
            packed = pack_mesh(sector, sectors)
            if len(record) + 8 + ((len(packed)+3) & ~3) > read_sectors * 2048:
                continue
            record.extend(struct.pack("<II",j,len(packed))+packed)
            record.extend(bytes(-len(record)%4))
            selected.add(sector)

        struct.pack_into("<I", record, count_offset, len(selected))
        bundled += len(selected)
        start = dest.tell()//2048
        dest.write(record)
        dest.write(bytes(-len(record)%2048))
        new_index.append((start,dest.tell()//2048-start))
assert all(s < 1<<24 and n < 256 for s,n in new_index)
with (out/"building_start_index.h").open("w") as h:
    h.write(f"#define BUILDING_START_READ_SECTORS {read_sectors}\n")
    h.write("static const struct RegionEntry building_starts[]={\n")
    for i in range(0,len(new_index),width):
        h.write(",".join("{%d,%d}" % entry for entry in new_index[i:i+width])+",\n")
    h.write("};\n")
print(f"Bundled {bundled} complete facades. Largest region read: {max(n for _,n in new_index)} sectors.")
