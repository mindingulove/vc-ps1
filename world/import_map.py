"""Import the classic PC Vice City map, preserving its assets and placement records."""
import argparse
import math
from pathlib import Path
import sqlite3
import struct
import tempfile

def import_map(game, output):
    files = {p.relative_to(game).as_posix().lower():p for folder in ("data","models")
             for p in (game/folder).rglob("*") if p.is_file()}
    def source(path):
        return files[path.replace("\\","/").lower()]
    image=source("models/gta3.img")
    archive={}
    for start,size,name in struct.iter_unpack("<II24s",source("models/gta3.dir").read_bytes()):
        name=name.partition(b"\0")[0].decode("ascii").lower()
        if (start+size)*2048>image.stat().st_size:raise ValueError(name)
        archive[name]=start*2048,size*2048
    def records(path):
        section=None
        for line in path.read_text(encoding="cp1252").splitlines():
            row=line.partition("#")[0].strip()
            if not row:continue
            if section is None:section=row.lower()
            elif row.lower()=="end":section=None
            else:yield section,[v.strip() for v in row.split(",")]
    output.parent.mkdir(parents=True,exist_ok=True)
    with tempfile.TemporaryDirectory(dir=output.parent) as tmp, image.open("rb") as stream:
        target=Path(tmp)/"city.db"
        db=sqlite3.connect(target)
        db.executescript("""
        create table sources(path text primary key,data blob not null);
        create table assets(name text primary key,data blob not null);
        create table definitions(id integer primary key, name text, txd text, section text, params text, source text);
        create table placements(seq integer primary key, district text, model_id integer, model text,
          interior integer,x real,y real,z real,sx real,sy real,sz real,qx real,qy real,qz real,qw real);
        create table collision(model text, dictionary text, offset integer, size integer);
        create index collision_name on collision(model);
        create index placement_model on placements(model_id);
        """)
        def save_source(path):
            db.execute("insert or ignore into sources values(?,?)",(path.relative_to(game).as_posix(),path.read_bytes()))
        def save_asset(name):
            if db.execute("select 1 from assets where name=?",(name,)).fetchone():return
            if name in archive:
                off,size=archive[name];stream.seek(off);data=stream.read(size)
                if name.endswith((".dff",".txd")):
                    n=12+struct.unpack_from("<I",data,4)[0]
                    if n>len(data):raise ValueError(name)
                    data=data[:n]
            else:
                data=(files.get("models/"+name) or source("models/generic/"+name)).read_bytes()
            db.execute("insert into assets values(?,?)",(name,data))
        for manifest in ("data/default.dat","data/gta_vc.dat"):
            dat=source(manifest);save_source(dat)
            for line in dat.read_text(encoding="cp1252").splitlines():
                words=line.partition("#")[0].split()
                if not words or words[0] not in ("IDE","IPL"):continue
                path=source(words[1]);save_source(path)
                for section,row in records(path):
                    if words[0]=="IDE" and section in ("objs","tobj","hier","anim"):
                        db.execute("insert or replace into definitions values(?,?,?,?,?,?)",
                                   (int(row[0]),row[1].lower(),row[2].lower(),section,",".join(row[3:]),path.stem.lower()))
                    if words[0]=="IPL" and section=="inst":
                        if len(row)!=13:raise ValueError((path,row))
                        db.execute("insert into placements values(NULL,"+",".join("?"*14)+")",
                                   (path.stem.lower(),int(row[0]),row[1].lower(),int(row[2]),*map(float,row[3:])))
        for path in files.values():
            if path.suffix.lower()==".col":
                name=path.name.lower()
                if db.execute("select 1 from assets where name=?",(name,)).fetchone():continue
                data=path.read_bytes();db.execute("insert into assets values(?,?)",(name,data))
                pos=0
                while pos+32<=len(data) and data[pos:pos+3]==b"COL":
                    size=8+struct.unpack_from("<I",data,pos+4)[0]
                    if size<32 or pos+size>len(data):raise ValueError(name)
                    model=data[pos+8:pos+30].partition(b"\0")[0].decode("cp1252").lower()
                    db.execute("insert into collision values(?,?,?,?)",(model,name,pos,size))
                    pos+=size
        for name in ("data/water.dat","data/waterpro.dat"):save_source(source(name))
        unresolved=db.execute("select distinct model_id,model from placements left join definitions on id=model_id where id is null").fetchall()
        if unresolved:raise ValueError(("Missing definitions",unresolved))
        for name,txd in db.execute("select distinct d.name,d.txd from definitions d join placements p on d.id=p.model_id"):
            save_asset(name+".dff");save_asset(txd+".txd")
        save_asset("generic.txd")
        # The loose shared dictionary supplements the smaller one inside gta3.img.
        db.execute("insert into assets values(?,?)", ("generic-loose.txd", source("models/generic.txd").read_bytes()))
        for table in ("placements","definitions","assets","collision","sources"):
            print(table, db.execute("select count(*) from "+table).fetchone()[0])
        db.commit();db.close();target.replace(output)

if __name__=="__main__":
    cli=argparse.ArgumentParser(description=__doc__)
    cli.add_argument("game",type=Path);cli.add_argument("output",type=Path)
    args=cli.parse_args();import_map(args.game.resolve(),args.output.resolve())
