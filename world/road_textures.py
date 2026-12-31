# /// script
# dependencies=["numpy","Pillow>=10,<13"]
# ///
"""Pack the most used retail road and sidewalk materials as repeating 64px textures."""
from pathlib import Path
from bridge_materials import terrain_masonry
import hashlib,json,struct
import numpy as np
from PIL import Image
root=Path(__file__).resolve().parents[1];world=root/'build/world';disc=root/'build/disc'
paths=json.loads((world/'city-images.json').read_text())
refs=np.memmap(world/'city-material.raw',dtype=[('uv','<f4',(3,2)),('img','<u4')],mode='r')
counts=np.bincount(refs['img']);groups={}
# These deck and curb textures identify street geometry that must survive cell simplification.
pier_asphalt = {"tar_1line256hv", "tar_2line128"}
sign_panels = {"bridgesign1_256","bridgesign3_256"}
extra_tiles = pier_asphalt | sign_panels | {"paveb256"}
deck_materials = {"new road", "plane road", "bridgewalkway", "drain", "newpavement", "pinkpave",
                  "pavegrass256", "roosveltbridgetarmac", "pavegrey128", "golf_path1", "woodfloor1",
                  "lh_bridge2", "concretemanky", "ws_alley_conc1", "runway_64", "pavea256",
                  "dockpave_256", "bow_church_grass_gen", "bow_church_dirt_to_wall", "kbpavementgrass256"}
for i,name in enumerate(paths):
    p=Path(name);s=p.stem
    if s not in extra_tiles and (s not in deck_materials and s not in {"whitesand_256","grass_128hv","kbseawall_test","kbpath_test","bow_sidewalk_alt","conc_slabgrey_256128","dockwall2"} and not any(k in s for k in ('road','tarmac','pave','concretenew','parking')) or 'sign' in s):continue
    key=hashlib.sha256(p.read_bytes()).digest()
    groups.setdefault(key,[]).append(i)
def rank(ids):
    stem=Path(paths[ids[0]]).stem
    return (stem in {'road2_256','dt_road','road2w_pkg_256 copy','dt_pavement','pavebsand256','concretenew256','kbpavement_testconc','whiteroadline_32','whitesand_256','grass_128hv','kbseawall_test','kbpath_test'},sum(counts[i] for i in ids))
ids_by_slot=sorted(groups.values(),key=rank,reverse=True)[:19]
ids_by_slot.extend(ids for ids in groups.values() if ids not in ids_by_slot and
                   any(Path(paths[i]).stem in deck_materials | {'kbpavement_test','bow_sidewalk_alt','conc_slabgrey_256128','dockwall2'} for i in ids))
ids_by_slot.extend(ids for ids in groups.values() if ids not in ids_by_slot and
                   any(Path(paths[i]).stem in extra_tiles for i in ids))
with (world/'asphalt-ids.txt').open('w') as asphalt:
    for ids in ids_by_slot:
        if Path(paths[ids[0]]).stem in pier_asphalt | {'new road','plane road','roosveltbridgetarmac','road2_256','road2w_pkg_256 copy','dt_road','whiteroadline_32','ap_tarmac'}:
            for i in ids:print(i,file=asphalt)
with (world/'bridge-material-ids.txt').open('w') as bridge:
    for i,name in enumerate(paths):
        path = Path(name)
        # Airport approach curbs use a narrow tarmac riser between the road and apron.
        if "bridg" in path.parent.name or path.stem.startswith("bridgeconc") or path.stem=="ap_tarmac" or terrain_masonry(path):
            print(i, file=bridge)
# Keep entrance steps and alley floors intact when terrain cells shed detail.
with (world/'pavement-detail-ids.txt').open('w') as detail:
    for i,name in enumerate(paths):
        p=Path(name)
        if (p.parent.name=='wash_hosp' and p.stem=='concretebigb2_256128') or p.stem.startswith('ws_alley_conc'):
            print(i,file=detail)
with (world/'coastal-ids.txt').open('w') as coast:
    for i,name in enumerate(paths):
        path=Path(name)
        quay=path.parent.name in {'lh_roads','sjmh1haitiroad','sjmroadhaitin'} and path.stem in {'newgrnd1brn_128','grass_concpath_128hv'}
        if quay or path.stem in {'kbpath_test','kbseawall_test','whitesand_256','grass_128hv'}:print(i,file=coast)
with (disc/'ROADTEX.BIN').open('wb') as out,(world/'road-ids.txt').open('w') as index:
    for slot,ids in enumerate(ids_by_slot):
        for i in ids:print(i,slot,file=index)
        original=Image.open(paths[ids[0]]).convert('RGBA')
        img=original.resize((64,64),Image.Resampling.LANCZOS)
        # A one-pixel painted line can disappear in a median-cut palette.
        # Reserve a color for the actual yellow paint in each asphalt TXD.
        src=np.asarray(original).astype('i2')
        r,g,b=src[:,:,0],src[:,:,1],src[:,:,2]
        paint=(r-b>55)&(g-b>30)&(r>=g)&(r>160)&(src[:,:,3]>128)
        marked=paint.any() and 'road' in Path(paths[ids[0]]).stem
        if marked:
            # Measure the stripe across the road before reducing to 64 texels.
            # Two half-covered neighbors must not both become solid paint.
            along=0 if paint.sum(axis=0).max()>paint.sum(axis=1).max() else 1
            cross=1-along
            profile=paint.mean(axis=along)
            stripe=np.flatnonzero(profile>profile.max()/4)
            lo,hi=stripe[0],stripe[-1]
            center=np.average(stripe+.5,weights=profile[stripe])*64/len(profile)
            samples=paint.sum(axis=cross)
            width=max(1,round(np.median(samples[samples>0])*64/len(profile)))
            start=int(np.floor(center-width/2+.5))
            asphalt=np.moveaxis(src.copy(),cross,0)
            asphalt[lo:hi+1]=(asphalt[(lo-1)%len(profile)]+asphalt[(hi+1)%len(profile)])//2
            img=Image.fromarray(np.moveaxis(asphalt,0,cross).astype('u1')).resize((64,64),Image.Resampling.LANCZOS)
        parking = Path(paths[ids[0]]).stem == 'road2w_pkg_256 copy'
        rgb=img.convert('RGB').quantize(15-int(marked)-int(parking))
        colors=(rgb.getpalette()+[0]*45)[:45]
        pixels=np.asarray(rgb).copy()+1
        if marked:
            ink=np.median(src[paint,:3],axis=0).astype(int)
            colors[42:45]=ink.tolist()
            coverage=Image.fromarray(paint.astype('u1')*255).resize((64,64),Image.Resampling.BOX)
            along_coverage=np.asarray(coverage).max(axis=cross)>=60
            band=np.moveaxis(pixels,cross,0)
            for row in range(start,start+width):
                band[row%64,along_coverage]=15
        if parking:
            # Preserve the narrow white stripe from the TXD at its projected
            # row. Averaging it with the adjoining asphalt washes it out.
            white=(src[:,:,:3].min(axis=2)>210)&(src[:,:,3]>128)
            row=int(white.sum(axis=1).argmax())
            if white[row].any():
                colors[39:42]=np.median(src[row,white[row],:3],axis=0).astype(int).tolist()
                pixels[row*64//len(src),:]=14
        clut=[0]+[((r>>3)|(g>>3)<<5|(b>>3)<<10) or 0x8000 for r,g,b in zip(colors[::3],colors[1::3],colors[2::3])]
        b=np.where(np.asarray(img)[:,:,3].ravel()<96,0,pixels.ravel())
        out.write(struct.pack('<16H',*clut)+(b[::2]|b[1::2]<<4).astype('u1').tobytes())
