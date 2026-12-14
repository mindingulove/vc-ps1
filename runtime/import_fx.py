# /// script
# dependencies=["Pillow>=10,<13"]
# ///
"""Preserve retail effects and convert every particle texture into a PS1 sprite."""
from pathlib import Path
import json
import re
import struct
import sys
from PIL import Image

root=Path(__file__).resolve().parents[1]
sys.path.insert(0,str(root/".deps/DragonFF"))
from gtaLib.txd import txd

def export(game,out):
    out.mkdir(parents=True,exist_ok=True)
    cfg=(game/"data/particle.cfg").read_bytes()
    source=(game/"models/particle.txd").read_bytes()
    rows=[line.partition(";")[0].split() for line in cfg.decode("cp1252").splitlines()]
    params={}
    for row in filter(None,rows):
        if len(row)!=41:raise ValueError(row)
        params[row[0]]=[float(v) for v in row[1:]]
    dictionary=txd();dictionary.load_memory(source)
    sprites=[];pages=bytearray(4*4096);palettes=bytearray(4096)
    with (out/"fx_data.h").open("w") as h:
        for i,t in enumerate(dictionary.native_textures):
            if i>=128:raise ValueError("Sprite atlas full")
            image=Image.frombytes("RGBA",(t.width,t.height),bytes(t.to_rgba(0))).resize((16,16),Image.Resampling.LANCZOS)
            pal=image.convert("RGB").quantize(15)
            colors=pal.getpalette();alpha=list(image.getchannel("A").getdata())
            for j in range(min(15,len(colors)//3)):
                r,g,b=colors[j*3:j*3+3]
                struct.pack_into("<H",palettes,32*i+2*(j+1),0x8000|(r>>3)|((g>>3)<<5)|((b>>3)<<10))
            for j,v in enumerate(pal.getdata()):
                x=(i%16)*16+j%16;y=((i//16)%2)*16+j//16
                if alpha[j]>32:pages[(i//32)*4096+y*128+x//2]|=(1+v)<<((x%2)*4)
            sprites.append(t.name)
            print(f"#define FX_TEX_{re.sub('[^A-Za-z0-9_]', '_', t.name).upper()} {i}",file=h)
        for name in ("SPARK","RUBBER_SMOKE"):
            r=params[name]
            print(f"#define FX_{name}_RGB {int(r[0])},{int(r[1])},{int(r[2])}",file=h)
            print(f"#define FX_{name}_TICKS {max(1,round(r[28]*60/1000))}",file=h)
    (out/"fx-atlas.bin").write_bytes(pages+palettes)
    (out/"PARTICLE.TXD").write_bytes(source);(out/"PARTICLE.CFG").write_bytes(cfg)
    (out/"effects.json").write_text(json.dumps(dict(parameters=params,textures=sprites),indent=1))
    print(len(params),"particle definitions,",len(sprites),"sprites")
if __name__=="__main__":export(Path(sys.argv[1]),Path(sys.argv[2]))
