"""Deduplicate identical 4x4 patches while retaining every contact sample."""
from pathlib import Path
import re
out=Path(__file__).resolve().parents[1]/'build/disc'
text=(out/'contact.h').read_text()
defines,grid=text.split('static const struct Surface terrain',1)
grid,wheels=grid.split('};',1)
rows=[re.findall(r'\{-?\d+,\d+\}',line) for line in grid.splitlines() if line.startswith('{{')]
w,h=len(rows[0]),len(rows)
assert w%4==h%4==0 and all(len(r)==w for r in rows)
patches={};indices=[]
for y in range(0,h,4):
    for x in range(0,w,4):
        patch=tuple(v for row in rows[y:y+4] for v in row[x:x+4])
        indices.append(patches.setdefault(patch,len(patches)))
with (out/'compact_contact.h').open('w') as f:
    f.write(defines+'static const unsigned short contact_patch[]={'+','.join(map(str,indices))+'};\n')
    f.write('static const struct Surface contact_samples[][16]={\n')
    for patch in patches:f.write('{'+','.join(patch)+'},\n')
    f.write('};\n'+wheels)

# Each byte indexes an exact 32-layer camera occupancy mask.
camera = (out/"camera_collision.h").read_text()
masks = {}
def index_camera(match):
    values = [int(v) for v in re.findall(r"\d+",match[2])]
    encoded = [masks.setdefault(v,len(masks)) for v in values]
    return "static const unsigned char "+match[1]+"[]={"+",".join(map(str,encoded))+"};"
camera = re.sub(r"static const uint32_t (camera_cells_\d+)\[\]=\{([^}]*)\};",index_camera,camera)
assert 0 < len(masks) <= 256
(out/"camera_packed.h").write_text("static const uint32_t camera_masks[]={"+",".join(map(str,masks))+"};\n"+camera)
