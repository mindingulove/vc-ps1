"""Pack classic Vice City's player model, skin and gameplay sounds for PS1."""
from pathlib import Path
import struct
import sys
import bpy

root=Path(__file__).resolve().parents[1]
sys.path.insert(0,str(root/".deps/DragonFF"))
sys.path.insert(0,str(root/"runtime"))
from player_animation import assign_skin, bake
from gtaLib.dff import dff
from gtaLib.txd import txd

game=Path(sys.argv[sys.argv.index("--")+1])
out=root/"build/disc"; out.mkdir(parents=True,exist_ok=True)
index={name.partition(b"\0")[0]:(off,size) for off,size,name in
       struct.iter_unpack("<II24s",(game/"models/gta3.dir").read_bytes())}
def asset(name):
    off,size=index[name]
    with (game/"models/gta3.img").open("rb") as f:
        f.seek(off*2048)
        return f.read(size*2048)

model=dff();model.load_memory(asset(b"player.dff"))
g=model.clumps[0].geometry_list[0]
mesh=bpy.data.meshes.new("Tommy")
mesh.from_pydata([tuple(p) for p in g.vertices],[],[(t.a,t.b,t.c) for t in g.triangles])
uv=mesh.uv_layers.new()
for loop in mesh.loops:
    uv.data[loop.index].uv=tuple(g.uv_layers[0][loop.vertex_index])
obj=bpy.data.objects.new("Tommy",mesh);bpy.context.collection.objects.link(obj)
assign_skin(obj,g)
mod=obj.modifiers.new("Gameplay LOD","DECIMATE");mod.ratio=.34
mesh=obj.evaluated_get(bpy.context.evaluated_depsgraph_get()).to_mesh()
mesh.calc_loop_triangles()
if "--combat-only" in sys.argv:
    from animation_previews import export
    rows=(game/"data/weapon.dat").read_text(encoding="cp1252").splitlines()
    aim_ticks={r[14]:int(r[15]) for line in rows if (r:=line.split()) and r[0] in ("Colt45","Shotgun")}
    export(out,model.clumps[0],mesh,combat=True,aim_ticks=aim_ticks)
    sys.exit(0)
dictionary=txd();dictionary.load_memory(asset(b"player.txd"))
skin=dictionary.native_textures[0]
rgba=skin.to_rgba(0)
with (out/"player.h").open("w") as f:
    print("static const uint16_t player_skin[4096] __attribute__((aligned(4)))={",file=f)
    for y in range(64):
        row=[]
        for x in range(64):
            i=4*((y*skin.height//64)*skin.width+x*skin.width//64)
            r,bg,b=rgba[i:i+3];row.append(str(((r>>3)|((bg>>3)<<5)|((b>>3)<<10)) or 32768))
        print(",".join(row)+",",file=f)
    print("};\nstatic const struct Face player_faces[]={",file=f)
    for t in mesh.loop_triangles:
        coords=[round(v*63)%64 for i in t.loops for v in mesh.uv_layers.active.data[i].uv]
        print("{{%s},{%s},255,120}," % (",".join(map(str,t.vertices)),",".join(map(str,coords))),file=f)
    print("};",file=f)
    bake(f,model.clumps[0],mesh,game/"anim/ped.ifp")

from animation_previews import export as export_previews
export_previews(out,model.clumps[0],mesh)

# Sample IDs from the Vice City eSfxSample enumeration. Each SDT row
# describes signed little-endian mono PCM, source rate and byte loop bounds.
entries=list(struct.iter_unpack("<IIIii",(game/"Audio/sfx.SDT").read_bytes()))
sounds=[("ENGINE",294,True),("HORN",1,True),("ACCEL",401,False),("CRUISE",402,True),("LIFT",403,False),("OPEN",17,False),("CLOSE",18,False),
        ("STEP1",42,False),("STEP2",43,False),("BUMP",33,False)]
bank=bytearray()
with (game/"Audio/sfx.RAW").open("rb") as raw,(out/"sounds.h").open("w") as f:
    for name,num,loop in sounds:
        off,n,rate,lo,hi=entries[num];raw.seek(off)
        pcm=[x for x, in struct.iter_unpack("<h",raw.read(n))]
        if loop and hi>lo>=0:pcm=pcm[lo//2:hi//2+1]
        if name in ("ACCEL","LIFT"):
            pcm=[(a+b)//2 for a,b in zip(pcm[::2],pcm[1::2])];rate//=2
        if name=="HORN":rate=12017
        print(f"#define SND_{name} 0x{0x1040+len(bank):x}, {rate}",file=f)
        blocks=(len(pcm)+27)//28
        for k in range(blocks):
            part=pcm[k*28:k*28+28];part+= [0]*(28-len(part))
            shift=next((s for s in range(12,-1,-1) if max(part)<=7*(1<<(12-s)) and min(part)>=-8*(1<<(12-s))),0)
            nib=[min(7,max(-8,round(v/(1<<(12-shift)))))&15 for v in part]
            flag=(4 if loop and k==0 else 0)|(3 if loop else 1) if k==blocks-1 else (4 if loop and k==0 else 0)
            bank.extend([shift,flag]+[a|(b<<4) for a,b in zip(nib[::2],nib[1::2])])
        bank.extend(bytes(-len(bank)%64))
    print("#define SOUND_BYTES",len(bank),file=f)
(out/"sounds.bin").write_bytes(bank)
print("Tommy",len(mesh.vertices),"vertices",len(mesh.loop_triangles),"faces; sound bank",len(bank))
