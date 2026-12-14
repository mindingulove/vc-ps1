"""Check each packaged payload against the sectors in the finished Mode 2 disc."""
from pathlib import Path
import hashlib,json,struct
import xml.etree.ElementTree as ET
out=Path(__file__).resolve().parents[1]/"build/disc"

def digest(data):return hashlib.sha256(data).hexdigest()
def check_components(catalog,bank):
    with bank.open("rb") as f:
        for entry in catalog:
            f.seek(entry["offset"]);data=f.read(entry["size"])
            if digest(data)!=entry["sha256"]:raise ValueError(entry)

animations=json.loads((out/"animations.json").read_text())
actors=json.loads((out/"actors.json").read_text())
check_components(animations["packages"],out/"ANIMS.BIN")
check_components(actors["files"].values(),out/"ACTORS.BIN")
check_components(json.loads((out/"campaign.json").read_text()),out/"campaign.scm")
with (out/"ocean.bin").open("rb") as disc:
    def sector(lba):
        disc.seek(lba*2352+24);return disc.read(2048)
    pvd=sector(16);assert pvd[1:6]==b"CD001"
    directory=sector(struct.unpack_from("<I",pvd,158)[0])
    pos=0;entries={}
    while directory[pos]:
        r=directory[pos:pos+directory[pos]]
        name=r[33:33+r[32]].split(b";")[0].decode("ascii")
        entries[name]=struct.unpack_from("<I",r,2)[0],struct.unpack_from("<I",r,10)[0]
        pos+=len(r)
    for item in ET.parse(out/"disc.xml").iter("file"):
        discname,filename=item.attrib["name"],item.attrib["source"]
        lba,length=entries[discname];source=out/filename
        assert source.stat().st_size==length
        sha=hashlib.sha256()
        for i in range(0,length,2048):sha.update(sector(lba+i//2048)[:min(2048,length-i)])
        assert sha.hexdigest()==digest(source.read_bytes()),discname
print("Verified animation packages, actor assets and ISO payloads against their packed bytes.")
