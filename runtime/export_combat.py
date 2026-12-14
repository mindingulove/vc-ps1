"""Import Vice City combat tuning, HUD icons, and held models from the installed game."""
from pathlib import Path
import re
import struct
import sys

root = Path(__file__).resolve().parents[1]
sys.path.insert(0,str(root/".deps/DragonFF"))
from gtaLib.dff import dff
from gtaLib.txd import txd

game = Path(sys.argv[1])
out = root/"build/disc"
models = game/"models"
index = {name.partition(b'\0')[0].decode().lower():(sector,count)
         for sector,count,name in struct.iter_unpack('<II24s',(models/'gta3.dir').read_bytes())}

def asset(name):
    offset,count = index[name]
    with (models/'gta3.img').open('rb') as f:
        f.seek(2048*offset)
        return f.read(2048*count)

def rows(name):
    data = (game/'data'/name).read_text(encoding='cp1252')
    return {r[0]:r for line in data.splitlines() if (r:=line.partition('#')[0].split())}

def texture(raw,name):
    dictionary=txd()
    dictionary.load_memory(raw)
    return next(t for t in dictionary.native_textures if t.name.lower()==name)

def icon(t):
    rgba=t.to_rgba(0)
    result=[]
    for y in range(64):
        for x in range(64):
            k=4*((y*t.height//64)*t.width+x*t.width//64)
            r,g,b,a=rgba[k:k+4]
            result.append(((r>>3 | (g>>3)<<5 | (b>>3)<<10) or 0x8000) if a>=128 else 0)
    return struct.pack('<4096H',*result)

icons=bytearray(icon(texture((models/'hud.txd').read_bytes(),'fist')))
radio_src=(models/'hud.txd').read_bytes()
radio_names=('rflash','rvrock','rfever','rwave','rwildstyle','remotion','respantoso','rkchat','rvcpr')
(out/'radio-icons.raw').write_bytes(b''.join(icon(texture(radio_src,n)) for n in radio_names))
weapons=rows('weapon.dat')
fights=rows('fistfite.dat')
clips=re.findall(r'^\{"([^"]+)","([^"]+)",\d+,(\d+),\d+\}',(out/'clip_list.h').read_text(),re.M)
def clip(package,name):
    return next(i for i,(p,n,frames) in enumerate(clips) if p==package and n.lower()==name.lower() and int(frames))

with (out/'combat_data.h').open('w') as f:
    print('static const struct Attack attacks[]={',file=f)
    for move in ('Jab','LongKick'):
        r=fights[move]
        print('{%d,%d,%d,%d,%d,0,0},'%(clip('ped',r[7]),2*int(r[1]),2*int(r[2]),
                                 round((float(r[4])+float(r[5]))*64),int(r[8])),file=f)
    for weapon in ('Colt45','Shotgun'):
        r=weapons[weapon]
        print('{%d,%d,%d,%d,%d,%d,%d},'%(clip(r[14],r[14]+'_fire'),2*int(r[17]),2*int(r[17]),
                 round(float(r[2])*64),int(r[6]),int(r[5]),round(int(r[4])*0.06)),file=f)
    print('};',file=f)
    for name in ('colt45','chromegun'):
        obj=dff();obj.load_memory(asset(name+'.dff'))
        g=obj.clumps[0].geometry_list[0]
        tx=asset(name+'.txd')
        icons+=icon(texture(tx,name))
        mat=g.materials[0]
        skin=texture(tx,mat.textures[0].name.lower())
        rgba=skin.to_rgba(0)
        verts=[];indices={}
        for v in g.vertices:
            point=tuple(round(64*c) for c in (-v.y,v.x,v.z))
            verts.append(indices.setdefault(point,len(indices)))
        print('static const struct Point '+name+'_points[]={',file=f)
        for v in indices: print('{%d,%d,%d},'%v,file=f)
        print('};\nstatic const struct Face '+name+'_faces[]={',file=f)
        for tri in g.triangles:
            ids=[tri.a,tri.b,tri.c]
            a,b,c=[verts[i] for i in ids]
            if len({a,b,c})<3:continue
            rgb=[0,0,0]
            for i in ids:
                uv=g.uv_layers[0][i]
                x=int(uv.u*skin.width)%skin.width;y=int(uv.v*skin.height)%skin.height
                for k in range(3):rgb[k]+=rgba[4*(y*skin.width+x)+k]
            print('{{%d,%d,%d},{%d,%d,%d},253,0},'%(a,b,c,*(v//3 for v in rgb)),file=f)
        print('};',file=f)
    print('static const struct Mesh weapon_meshes[]={',file=f)
    for n in ('colt45','chromegun'):
        print(f'{{{n}_points,{n}_faces,COUNT({n}_points),COUNT({n}_faces)}},',file=f)
    print('};',file=f)
(out/'hud-icons.raw').write_bytes(icons)

# Same SDT sample IDs used by reVC's firearm and melee audio events.
entries=list(struct.iter_unpack("<IIIii",(game/"Audio/sfx.SDT").read_bytes()))
bank=bytearray()
with (game/"Audio/sfx.RAW").open("rb") as raw,(out/"combat_audio.h").open("w") as h:
    for name,num in [('JAB',167),('KICK',168),('COLT',50),('SHOTGUN',66)]:
        off,n,rate,_,_=entries[num]
        raw.seek(off)
        pcm=[v for v, in struct.iter_unpack("<h",raw.read(n))]
        print(f'#define SND_{name} (0x1040+SOUND_BYTES+{len(bank)}), {rate}',file=h)
        for i in range(0,len(pcm),28):
            part=pcm[i:i+28];part+= [0]*(28-len(part))
            shift=next((s for s in range(12,-1,-1) if max(part)<=7*(1<<(12-s)) and min(part)>=-8*(1<<(12-s))),0)
            nib=[min(7,max(-8,round(v/(1<<(12-shift)))))&15 for v in part]
            bank.extend([shift,int(i+28>=len(pcm))]+[a|(b<<4) for a,b in zip(nib[::2],nib[1::2])])
        bank.extend(bytes(-len(bank)%64))
(out/'combat.spu').write_bytes(bank)

# CFont::FindNewCharacter maps the heading digits into the second half of
# font1. The wanted badge uses the standard face and the same source atlas.
font=texture((models/'fonts.txd').read_bytes(),'font1')
rgba=font.to_rgba(0)
glyphs=[*range(144,154),154,93,91,30,13]
sheet=[0]*4096
for i,glyph in enumerate(glyphs):
    x0=(glyph%16)*32;y0=(glyph//16)*40
    pixels=[(x,y) for y in range(1,39) for x in range(32)
            if rgba[4*((y0+y)*font.width+x0+x)+3]>=80]
    left=min(x for x,y in pixels);right=max(x for x,y in pixels)
    top=min(y for x,y in pixels);bottom=max(y for x,y in pixels)
    for y in range(16):
        sy=top+(2*y+1)*(bottom-top+1)//32
        for x in range(16):
            sx=left+(2*x+1)*(right-left+1)//32
            offset=4*((y0+sy)*font.width+x0+sx)
            alpha=rgba[offset+3]
            if alpha>=80:
                val=max(1,round(rgba[offset]*31/255))
                sheet[(i//4*16+y)*64+i%4*16+x]=val*1057
(out/'hud-glyphs.raw').write_bytes(struct.pack('<4096H',*sheet))
