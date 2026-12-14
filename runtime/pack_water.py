# /// script
# dependencies = ["Pillow>=10,<13"]
# ///
"""Pack Vice City's fine water-sector mask and original particle water tile."""
from pathlib import Path
import sqlite3
import struct
import sys

from PIL import Image

root = Path(__file__).resolve().parents[1]
out = root/"build/disc"
sys.path.insert(0,str(root/".deps/DragonFF"))
from gtaLib.txd import txd

db = sqlite3.connect(root/"build/world/vice-city.db")
data, = db.execute("select data from sources where lower(path)='data/waterpro.dat'").fetchone()
count, level = struct.unpack_from("<If",data)
fine = data[4+48*20+64*64:]
assert count == 1 and len(fine)==128**2 and set(fine)=={0,128}
with (out/"water.h").open("w") as h:
    print("#define SEA_HEIGHT",round((level-.5-9.697433472)*64),file=h)
    print("#define SEA_X0",round((-2048-400-216.6577148)*64),file=h)
    print("#define SEA_Y0",round((-2048+1275.393677)*64),file=h)
    print("static const unsigned char water_sectors[128][16]={",file=h)
    for x in range(128):
        bits=[sum((fine[x*128+y+i]==0)<<i for i in range(8)) for y in range(0,128,8)]
        print("{"+",".join(map(str,bits))+"},",file=h)
    print("};",file=h)
dictionary=txd()
dictionary.load_memory((out/"PARTICLE.TXD").read_bytes())
texture=next(t for t in dictionary.native_textures if t.name.lower()=="waterclear256")
image=Image.frombytes("RGBA",(texture.width,texture.height),bytes(texture.to_rgba(0)))
image=image.convert("L").resize((64,64),Image.Resampling.LANCZOS).quantize(16).convert("L")
colors=[max(1,v//5>>3) | (min(255,64+v//2)>>3)<<5 | (min(255,85+v//2)>>3)<<10 for v in image.getdata()]
(out/"water-tile.raw").write_bytes(struct.pack("<4096H",*colors))
