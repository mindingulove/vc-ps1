"""Recreate the four resident Blender assets from classic PC archives."""
from pathlib import Path
import json
import sqlite3
import shutil
import subprocess
import sys
import tempfile

root = Path(__file__).resolve().parents[1]
out = root / "build/ocean-drive"
out.mkdir(exist_ok=True)
game, blender = sys.argv[1:]
disc = root / "build/disc"
catalog = json.loads((disc / "actors.json").read_text())["files"]

def convert(script, *args, scene=None):
    subprocess.run([blender, "-b", *([scene] if scene else ["--factory-startup"]),
                    "--python-exit-code", "1", "-P", script, "--", *args], check=True)

with tempfile.TemporaryDirectory(dir=out) as scratch, sqlite3.connect(root/"build/world/vice-city.db") as db, (disc/"ACTORS.BIN").open("rb") as actors:
    tmp = Path(scratch)
    for name in ("infernus.dff","infernus.txd","generic/wheels.dff","generic/wheels.txd"):
        entry = catalog[name]
        actors.seek(entry["offset"])
        (tmp/Path(name).name).write_bytes(actors.read(entry["size"]))
    for name in ("oceanrda05_dy.dff","od_clevelander_dy.dff","veg_palmkb5.dff","generic.txd","od_hotels1.txd"):
        (tmp/name).write_bytes(db.execute("SELECT data FROM assets WHERE name=?",(name,)).fetchone()[0])
    for txd in ("generic","od_hotels1","infernus","wheels"):
        subprocess.run(["uv", "run", "--script", "textures.py", tmp/(txd+".txd"), tmp/txd],check=True)
    subprocess.run(["uv","run","--script","textures.py",Path(game)/"models/generic.txd",tmp/"shared"],check=True)
    shutil.copytree(tmp/"shared",tmp/"generic",dirs_exist_ok=True)
    for model,tex,blend in (("oceanrda05_dy","generic","road"),("veg_palmkb5","generic","palm"),
                            ("od_clevelander_dy","od_hotels1","od_clevelander_dy-planar"),
                            ("infernus","infernus","infernus-planar"),("wheels","wheels","wheels")):
        reduction = ["--ratio","1"] if blend=="road" else ["--planar"]
        convert("models.py",tmp/(model+".dff"),tmp/(blend+".blend"),"--textures",tmp/tex,*reduction)
    convert("runtime/assemble_car.py",tmp/"wheels.blend",tmp/"infernus-assembled.blend",scene=tmp/"infernus-planar.blend")
    for name in ("road","palm","od_clevelander_dy-planar","infernus-assembled"):
        (tmp/(name+".blend")).replace(out/(name+".blend"))
