"""Build a model/texture bank for every retail IDE vehicle and pedestrian slot."""
from pathlib import Path
import hashlib,json,struct,sys

def export(game,out):
    base=game/"models";entries={}
    for s,n,field in struct.iter_unpack("<II24s",(base/"gta3.dir").read_bytes()):
        entries[field.partition(b"\0")[0].decode("cp1252").lower()]=(s,n)
    files={};actors=[];specials=[]
    with (base/"gta3.img").open("rb") as src,(out/"ACTORS.BIN").open("wb") as bank:
        def add(name):
            if name in files:return
            if name in entries:
                s,n=entries[name];src.seek(s*2048);data=src.read(n*2048)
                length=12+struct.unpack_from("<I",data,4)[0]
                if length>len(data):raise ValueError(name)
                data=data[:length]
            else:data=(base/name).read_bytes()
            files[name]=dict(offset=bank.tell(),size=len(data),sha256=hashlib.sha256(data).hexdigest())
            bank.write(data);bank.write(bytes(-len(data)%4))
        default=(game/"data/default.ide").read_text(encoding="cp1252");section=""
        for line in default.splitlines():
            line=line.partition("#")[0].strip()
            if not line:continue
            if "," not in line:section=line.lower();continue
            if section not in ("peds","cars"):continue
            r=[v.strip() for v in line.split(",")];name,txd=[v.lower() for v in r[1:3]]
            if name=="null":name=txd="player"
            if name.startswith("special") and name+".dff" not in entries:
                specials.append(r);continue
            add(name+".dff");add(txd+".txd")
            actors.append(dict(section=section,id=int(r[0]),name=name,txd=txd,fields=r))
        for name in ("generic/wheels.dff","generic/wheels.txd","generic.txd"):add(name)
        # Mission scripts assign named character meshes to special slots.
        # Keep additional skinned character DFFs and matching dictionaries.
        extra=[]
        for name,(sector,size) in entries.items():
            if not name.endswith(".dff") or name in files:continue
            src.seek(sector*2048);blob=src.read(size*2048)
            if b"pelvis" not in blob.lower() and not name.startswith(("ig","cs")):continue
            add(name);txd=name[:-4]+".txd"
            if txd in entries:add(txd)
            extra.append(name)
    catalog=dict(actors=actors,dynamic_slots=specials,additional_character_models=extra,files=files)
    (out/"actors.json").write_text(json.dumps(catalog,separators=(",",":")))
    print("Vehicles",sum(a["section"]=="cars" for a in actors),"pedestrians",sum(a["section"]=="peds" for a in actors),"mission slots",len(specials),"additional models",len(extra))
if __name__=="__main__":export(Path(sys.argv[1]),Path(sys.argv[2]))
