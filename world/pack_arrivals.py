# /// script
# dependencies=["lz4"]
# ///
"""Place each destination's visible streets and building pages in one CD extent."""
from pathlib import Path
import sys
import lz4.block as lz
import re,math,struct
from city_visibility import prepare_cell
out=Path(__file__).resolve().parents[1]/'build/disc'
# Whole sectors available in the runtime's command arena during map travel.
ARRIVAL_READ_SECTORS = 72
def index(file,prefix):
    s=(out/file).read_text()
    def val(k):return int(re.search(r'#define '+prefix+'_'+k+r'\s+\(?(-?\d+)',s)[1])
    ox,oy,w=val('X' if prefix=='REGION' else 'XMIN'),val('Y' if prefix=='REGION' else 'YMIN'),val('W')
    return {(ox+i%w,oy+i//w):(int(a),int(b)) for i,(a,b) in enumerate(re.findall(r'\{(\d+),(\d+)\}',s)) if int(b)}
links=int(re.search(r"#define CITY_LINKS \((\d+)\)",(out/'city_index.h').read_text())[1])
city=index('city_index.h','CITY');regs=index('building_index.h','REGION')
dest=re.findall(r'\{"[^"]+",(-?\d+),(-?\d+),(\d+),-?\d+\}',(out/'destinations.h').read_text())
def read(f,loc):sec,n=loc;f.seek(sec*2048);return f.read(n*2048)
with (out/'CITY.BIN').open('rb') as c,(out/'BLDFAR.BIN').open('rb') as f,(out/(sys.argv[1] if len(sys.argv)>1 else "BLDNEAR.BIN")).open('rb') as n,(out/'ARRIVALS.BIN').open('wb') as bank,(out/'arrivals.h').open('w') as hdr:
    print(f'#define ARRIVAL_READ_SECTORS {ARRIVAL_READ_SECTORS}',file=hdr)
    print('static const struct RegionEntry arrivals[]={',file=hdr)
    for xx,yy,hh in dest:
        x,y,h=int(xx)/64,int(yy)/64,int(hh)*math.tau/4096
        tx,ty,rx,ry=math.floor(x/64),math.floor(y/64),math.floor(x/128),math.floor(y/128)
        items=[];bz=read(f,regs[rx,ry]);size,z=struct.unpack_from("<2I",bz);region=lz.decompress(bz[8:8+z],uncompressed_size=size) if z else bz[8:8+size];items.append((0,rx,ry,0,region))
        ahead=(x+32*math.sin(h),y+32*math.cos(h))
        cells=sorted(((tx+i,ty+j) for i in (-1,0,1) for j in (-1,0,1)),
                     key=lambda k:(k!=(tx,ty),(k[0]*64+32-ahead[0])**2+(k[1]*64+32-ahead[1])**2))
        for a,b in cells[:5]:
            if (a,b) in city:items.append((1,a,b,0,prepare_cell(read(c,city[a,b]),links)))
        _,off,nr,_=struct.unpack_from('<4I',region);refs=[]
        for i in range(nr):
            sec,ox,oy,oz,a,b,d,e,count=struct.unpack_from('<I7hH',region,off+i*20)
            dx=max(a-x,0,x-d);dy=max(b-y,0,y-e)
            front=(ox-x)*math.sin(h)+(oy-y)*math.cos(h)
            refs.append((dx*dx+dy*dy+(800 if front< -5 else 0),sec,count,i))
        for k,(_,sec,count,i) in enumerate(sorted(refs)[:10]):items.append((2,k,i,0,read(n,(sec,count))))
        record=bytearray(4)
        included=0
        for kind,a,b,_,raw in items:
            packed=lz.compress(raw,mode='high_compression',store_size=False)
            entry_size=20+((len(packed)+3)&~3)
            if len(record)+entry_size>ARRIVAL_READ_SECTORS*2048:
                if kind==0 or (kind==1 and (a,b)==(tx,ty)):
                    raise ValueError(f'Destination {tx},{ty} exceeds the arrival buffer')
                continue
            record.extend(struct.pack('<IiiII',kind,a,b,len(raw),len(packed))+packed);record.extend(bytes(-len(record)%4))
            included+=1
        struct.pack_into('<I',record,0,included)
        sector=bank.tell()//2048;bank.write(record);bank.write(bytes(-len(record)%2048))
        ns=(len(record)+2047)//2048
        assert sector < 1<<24 and ns < 256
        print('{%d,%d},'%(sector,ns),file=hdr)
        print('arrival',xx,yy,included,ns,'sectors')
    print('};',file=hdr)
