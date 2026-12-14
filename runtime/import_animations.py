"""Pack retail animation packages losslessly and index the original clips and tracks."""
import argparse
from pathlib import Path
import hashlib
import json
import struct

SECTOR=2048
KEY_SIZE={"KR00":20,"KRT0":32,"KRTS":44}

def chunks(data,start,end):
    while start<end:
        tag,size=struct.unpack_from("<4sI",data,start)
        pos=start+8
        if pos+size>end:raise ValueError(f"Invalid {tag!r} at {start}")
        yield tag,pos,size
        start=pos+((size+3)&~3)

def sources(game):
    paths=sorted(p for p in game.rglob("*") if p.is_file() and p.suffix.lower() in (".ifp",".dir"))
    for path in paths:
        source=path.relative_to(game).as_posix()
        if path.suffix.lower()==".ifp":
            yield source,path.read_bytes()
            continue
        with path.with_suffix(".img").open("rb") as archive:
            for sector,count,field in struct.iter_unpack("<II24s",path.read_bytes()):
                name=field.partition(b"\0")[0].decode("cp1252")
                if name.lower().endswith(".ifp"):
                    archive.seek(SECTOR*sector)
                    yield source[:-3]+"img/"+name,archive.read(SECTOR*count)

def pack(game,out):
    out.mkdir(exist_ok=True,parents=True)
    packages=[];clips=[]
    with (out/"ANIMS.BIN").open("wb") as bank:
        for src,raw in sources(game):
            tag,begin,size=next(chunks(raw,0,len(raw)))
            if tag!=b"ANPK":raise ValueError(src)
            data=raw[:begin+size]
            start=bank.tell(); bank.write(data);bank.write(bytes(-len(data)%SECTOR))
            pkg=dict(source=src,offset=start,size=len(data),sha256=hashlib.sha256(data).hexdigest())
            packages.append(pkg)
            count=0
            for tag,pos,n in chunks(data,begin,len(data)):
                if tag==b"INFO":expected=struct.unpack_from("<I",data,pos)[0]
                if tag==b"NAME":name=data[pos:pos+n].partition(b"\0")[0].decode("cp1252");namepos=pos-8
                if tag!=b"DGAN":continue
                tracks=[]
                for kind,p,s in chunks(data,pos,pos+n):
                    if kind==b"INFO":ntracks=struct.unpack_from("<I",data,p)[0];continue
                    if kind!=b"CPAN":raise ValueError(kind)
                    attrs,*keys=chunks(data,p,p+s)
                    _,a,_=attrs
                    bone=data[a:a+24].partition(b"\0")[0].decode("cp1252")
                    nk=struct.unpack_from("<I",data,a+28)[0]
                    row=dict(bone=bone,keys=nk)
                    if keys:
                        (kt,kp,ks),=keys
                        kt=kt.decode()
                        if ks!=nk*KEY_SIZE[kt]:raise ValueError((src,name,bone))
                        row.update(format=kt,offset=start+kp,end_seconds=struct.unpack_from("<f",data,kp+ks-4)[0])
                    elif nk:raise ValueError("Missing key data")
                    tracks.append(row)
                if ntracks!=len(tracks):raise ValueError((name,ntracks,len(tracks)))
                clips.append(dict(package=len(packages)-1,name=name,offset=start+namepos,
                                  size=pos+n-namepos,tracks=tracks))
                count+=1
            if expected!=count:raise ValueError(src)
    catalog=dict(packages=packages,clips=clips)
    (out/"animations.json").write_text(json.dumps(catalog,separators=(",",":")))
    print(len(packages),"packages,",len(clips),"clips,",sum(t["keys"] for c in clips for t in c["tracks"]),"keys")

def extract(out,index,dest):
    catalog=json.loads((out/"animations.json").read_text())
    clip=catalog["clips"][index]
    def chunk(tag,d):return struct.pack("<4sI",tag,len(d))+d+bytes(-len(d)%4)
    with (out/"ANIMS.BIN").open("rb") as bank:
        bank.seek(clip["offset"]);body=bank.read(clip["size"])
    internal=Path(catalog["packages"][clip["package"]]["source"]).stem.encode()+b"\0"
    dest.write_bytes(chunk(b"ANPK",chunk(b"INFO",struct.pack("<I",1)+internal)+body))

if __name__=="__main__":
    cli=argparse.ArgumentParser(description=__doc__)
    cmd=cli.add_subparsers(dest="command",required=True)
    p=cmd.add_parser("pack");p.add_argument("game",type=Path);p.add_argument("out",type=Path)
    e=cmd.add_parser("extract");e.add_argument("out",type=Path);e.add_argument("index",type=int);e.add_argument("dest",type=Path)
    a=cli.parse_args()
    if a.command=="pack":pack(a.game,a.out)
    else:extract(a.out,a.index,a.dest)
