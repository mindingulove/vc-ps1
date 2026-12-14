"""Pack Vice City vehicle rev loops and dispatch sirens from retail mono PCM."""
import json
import struct
from retail_path import retail_dir
from pathlib import Path

root = Path(__file__).resolve().parents[1]
out = root / "build/disc"
audio = retail_dir(root,"vehicle-source") / "Audio"
# reVC aVehicleSettings, keyed by retail vehicle model name.
samples = {
    "landstal": 277,
    "idaho": 278,
    "stinger": 269,
    "linerun": 272,
    "peren": 278,
    "sentinel": 271,
    "firetruk": 272,
    "trash": 272,
    "stretch": 278,
    "manana": 278,
    "infernus": 274,
    "voodoo": 276,
    "pony": 270,
    "mule": 270,
    "cheetah": 269,
    "ambulan": 270,
    "fbicar": 271,
    "moonbeam": 278,
    "esperant": 278,
    "taxi": 277,
    "washing": 271,
    "bobcat": 277,
    "mrwhoop": 270,
    "bfinject": 273,
    "hunter": 453,
    "police": 271,
    "enforcer": 270,
    "securica": 270,
    "banshee": 274,
    "bus": 272,
    "rhino": 272,
    "barracks": 272,
    "cuban": 273,
    "coach": 272,
    "cabbie": 278,
    "stallion": 278,
    "rumpo": 270,
    "rcbandit": 423,
    "romero": 278,
    "packer": 272,
    "sentxs": 268,
    "admiral": 271,
    "seaspar": 268,
    "gangbur": 274,
    "flatbed": 272,
    "yankee": 270,
    "caddy": 279,
    "zebra": 268,
    "topfun": 275,
    "rcbaron": 423,
    "rcraider": 425,
    "glendale": 276,
    "oceanic": 276,
    "sparrow": 268,
    "patriot": 270,
    "lovefist": 274,
    "hermes": 276,
    "sabre": 268,
    "sabretur": 273,
    "pheonix": 274,
    "walton": 278,
    "regina": 275,
    "comet": 269,
    "deluxo": 274,
    "burrito": 275,
    "spand": 270,
    "baggage": 275,
    "kaufman": 275,
    "maverick": 268,
    "vcnmav": 268,
    "rancher": 277,
    "fbiranch": 268,
    "virgo": 271,
    "greenwoo": 275,
    "hotring": 274,
    "sandking": 273,
    "blistac": 277,
    "polmav": 268,
    "boxville": 270,
    "benson": 277,
    "mesa": 268,
    "rcgoblin": 425,
    "hotrina": 273,
    "hotrinb": 274,
    "bloodra": 268,
    "bloodrb": 276,
    "vicechee": 269,
}

cars = json.loads((out / "vehicle-catalog.json").read_text())["cars"]
engines = [samples[c["model"]] for c in cars]
ids = sorted(set(engines))
sirens = [27, 29]
entries = list(struct.iter_unpack("<IIIii", (audio / "sfx.SDT").read_bytes()))
bank = bytearray()
base = 0x20000
with (audio / "sfx.RAW").open("rb") as raw, (out / "vehicle_audio.h").open("w") as header:
    print("static const struct EngineSample {int address,rate;} vehicle_samples[]={", file=header)
    for sample in ids + sirens + [25, 26]:
        offset, size, rate, first, last = entries[sample]
        raw.seek(offset)
        pcm = [x for x, in struct.iter_unpack("<h", raw.read(size))]
        if last > first >= 0:
            pcm = pcm[first//2:last//2+1]
        pcm = [(a+b)//2 for a,b in zip(pcm[::2],pcm[1::2])]
        print("{%d,%d}," % (base+len(bank),rate//2), file=header)
        for i in range(0,len(pcm),28):
            block = pcm[i:i+28]
            block += [0]*(28-len(block))
            shift = next((s for s in range(12,-1,-1) if max(block)<=7*(1<<(12-s)) and min(block)>=-8*(1<<(12-s))),0)
            nib = [max(-8,min(7,round(v/(1<<(12-shift))))) & 15 for v in block]
            bank.extend([shift,(4 if i==0 else 0) | (3 if i+28>=len(pcm) else 0)])
            bank.extend(a | (b<<4) for a,b in zip(nib[::2],nib[1::2]))
        bank.extend(bytes(-len(bank)%64))
    print("};", file=header)
    print("static const unsigned char vehicle_sample_ids[]={"+",".join(str(ids.index(i)) for i in engines)+"};",file=header)
    print("enum { POLICE_SAMPLE=%d, AMBULANCE_SAMPLE=%d, SKID_SAMPLE=%d, LOOSE_SKID_SAMPLE=%d };" % (len(ids),len(ids)+1,len(ids)+2,len(ids)+3),file=header)
assert base+len(bank)<=0x4ff00
(out/"MOTORS.BIN").write_bytes(bank)
