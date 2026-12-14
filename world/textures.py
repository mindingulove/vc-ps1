# /// script
# dependencies = ["Pillow>=10,<13"]
# ///
"""Build a bounded-size texture cache for the whole-city authoring preview."""
import sqlite3,sys
from pathlib import Path
from PIL import Image
sys.path.insert(0,str(Path(__file__).resolve().parents[1]/".deps/DragonFF"))
from gtaLib.txd import txd

def export(db,out):
    for name,blob in db.execute("select name,data from assets where name like '%.txd' and name != 'generic-loose.txd' order by name"):
        export_dictionary(name,blob,out)
    loose=db.execute("SELECT data FROM assets WHERE name='generic-loose.txd'").fetchone()
    if loose:export_dictionary("generic.txd",loose[0],out)

def export_dictionary(name,blob,out):
    folder=out/Path(name).stem
    folder.mkdir(parents=True,exist_ok=True)
    dictionary=txd();dictionary.load_memory(blob)
    for t in dictionary.native_textures:
        # Decode a smaller authored mip level directly when available.
        level=0
        while level+1<t.num_levels and max(t.get_width(level),t.get_height(level))>128:
            level+=1
        image=Image.frombytes("RGBA",(t.get_width(level),t.get_height(level)),bytes(t.to_rgba(level)))
        image.thumbnail((128,128),Image.Resampling.LANCZOS)
        file=t.name.lower().replace("/","_").replace("\\","_")+".png"
        image.save(folder/file,compress_level=1)
if __name__=="__main__":
    export(sqlite3.connect(sys.argv[1]),Path(sys.argv[2]))
