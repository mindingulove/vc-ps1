"""Import Vice City's timed exterior neon atomics into streamed world cells."""
from collections import defaultdict
from pathlib import Path
import json
from PIL import Image
import sys

import numpy as np


def placed_neon(db, world, out, origin):
    sys.path.insert(0, str(world.parents[1]/".deps/DragonFF"))
    from gtaLib.dff import dff

    cells = defaultdict(list)
    styles = {}
    images = {}
    query = """select model,txd,params,x,y,z,sx,sy,sz,qx,qy,qz,qw,data
               from placements join definitions on model_id=id
               join assets on assets.name=model||'.dff'
               where interior in (0,-1,13) and section='tobj'
               and (model like '%neon%' or txd like '%neon%') order by seq"""
    count = 0
    for name,txd,params,x,y,z,sx,sy,sz,qx,qy,qz,qw,blob in db.execute(query):
        on,off = map(int,params.split(",")[-2:])
        if on <= off:
            continue
        rw = dff()
        rw.load_memory(blob)
        # IPL uses the conjugate of the RenderWare placement quaternion.
        axis = np.array([-qx,-qy,-qz])
        cross = np.cross(np.eye(3),axis)
        rotation = np.eye(3)+2*(qw*cross+cross@cross)/(axis@axis+qw*qw)
        offset = np.array([x,y,z])-origin
        seen = set()
        for clump in rw.clumps:
            frames = []
            for frame in clump.frame_list:
                local = np.eye(4)
                local[:3,:3] = np.array(frame.rotation_matrix).T
                local[:3,3] = frame.position
                frames.append(frames[frame.parent]@local if frame.parent>=0 else local)
            for atom in clump.atomic_list:
                g = clump.geometry_list[atom.geometry]
                frame = frames[atom.frame]
                local = np.array(g.vertices)@frame[:3,:3].T+frame[:3,3]
                xyz = np.rint(((local*[sx,sy,sz])@rotation.T+offset)*64).astype(int)
                for t in g.triangles:
                    mat = g.materials[t.material]
                    if not mat.textures:
                        continue
                    texture = mat.textures[0].name.lower()
                    path = world/"textures"/txd/(texture+".png")
                    if not path.exists():
                        path = next(iter(sorted((world/"textures").glob("*/"+texture+".png"))),None)
                    if path is None:
                        raise ValueError((name,texture))
                    ids = [t.a,t.b,t.c]
                    points = xyz[ids]
                    uvs = np.array([g.uv_layers[0][i] for i in ids])
                    # A PS1 texture window repeats every 32 texels. Translate
                    # the entire triangle together to retain wrap direction.
                    uv = np.rint((uvs-np.floor(uvs.min(axis=0)))*32).astype(int)
                    uv = np.clip(uv,0,255)
                    key = tuple(sorted(tuple((*v,*u)) for v,u in zip(points,uv)))
                    if (key,texture) in seen or not np.cross(points[1]-points[0],points[2]-points[0]).any():
                        continue
                    seen.add((key,texture))
                    rgb = np.mean([g.prelit_colors[i][:3] for i in ids],axis=0) if g.prelit_colors else np.full(3,255)
                    rgb = tuple((np.rint(rgb*np.array(mat.color[:3])/255/32)*32).clip(0,255).astype(int).tolist())
                    image = images.setdefault(str(path),len(images))
                    style = styles.setdefault((image,on,off,*rgb),len(styles))
                    cx,cy = np.floor(points.mean(axis=0)[:2]/4096).astype(int)
                    cells[cx,cy].append((points-[cx*4096,cy*4096,0],uv.flatten(),style))
        count += 1
    assert 0<len(styles)<=256
    # Each sign gets its own 4-bit palette. Store black and transparent
    # texels as zero so the PS1 blends only the illuminated parts.
    atlas = bytearray()
    for path in images:
        rgba = Image.open(path).convert("RGBA").resize((32,32),Image.Resampling.LANCZOS)
        tile = Image.new("RGB",(32,32))
        tile.paste(rgba,mask=rgba.getchannel("A"))
        rgb = np.asarray(tile.quantize(16).convert("RGB"),dtype=np.uint16)>>3
        words = rgb[:,:,0]|rgb[:,:,1]<<5|rgb[:,:,2]<<10
        words[words!=0] |= 0x8000
        atlas.extend(words.astype("<u2").tobytes())
    (out/"neon-tiles.raw").write_bytes(atlas)
    (out/"neon-materials.json").write_text(json.dumps([list(images),list(styles)]))
    print(f"Imported {count} timed neon placements, {sum(map(len,cells.values()))} triangles, {len(styles)} materials",flush=True)
    return cells
