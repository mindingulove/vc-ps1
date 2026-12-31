"""Export independently animated PCJ parts and the retail sport-bike rider poses."""
import re
from pathlib import Path
import numpy as np
from PIL import Image
from gtaLib.txd import txd


def row(values):
    return "{" + ",".join(map(str, values)) + "}"


def export_bike(out, model, matrices, texture_bytes, build, wheel_diameter):
    dictionary = txd()
    dictionary.load_memory(texture_bytes)
    textures = {t.name.lower(): Image.frombytes("RGBA", (t.width, t.height), t.to_rgba(0))
                for t in dictionary.native_textures}
    frames = {f.name: mat for f, mat in zip(model.frame_list, matrices)}
    atlas = []
    tiles = {}
    for part in ("body", "wheel_front", "wheel_rear"):
        axle = np.zeros(3) if part == "body" else frames[part][:3, 3]
        vertices, faces = {}, []
        for atom in model.atomic_list:
            name = model.frame_list[atom.frame].name
            if "_vlo" in name or (name if name.startswith("wheel_") else "body") != part:
                continue
            geo = model.geometry_list[atom.geometry]
            mat = matrices[atom.frame]
            xyz = np.rint((np.array(geo.vertices) @ mat[:3, :3].T + mat[:3, 3] - axle) * 64).astype(int)
            if name == "handlebars":
                ends = xyz[np.abs(xyz[:,0]) >= np.max(np.abs(xyz[:,0])) * .93]
                grip = np.rint(np.mean(ends,axis=0)).astype(int)
                print("static const struct Point bike_grips="+row((*grip,0))+";",file=out)
            for triangle in geo.triangles:
                corners = [triangle.a, triangle.b, triangle.c]
                material = geo.materials[triangle.material]
                texture = material.textures[0].name.lower() if material.textures else ""
                rgb = material.color[:3]
                if rgb == (60, 255, 0):
                    rgb = (191, 46, 52)
                key = (texture, tuple(rgb), material.color[3])
                if key not in tiles:
                    img = textures.get(texture, Image.new("RGBA", (1, 1), "white"))
                    rgba = np.asarray(img.resize((32, 32), Image.Resampling.BOX)).astype(int)
                    color = (rgba[:, :, :3] * rgb // 255) >> 3
                    pixel = color[:,:,0] | color[:,:,1]<<5 | color[:,:,2]<<10
                    atlas.append(np.where(rgba[:,:,3] < 96, 0, pixel | 0x8000).astype("<u2"))
                    tiles[key] = len(atlas)-1
                slot = tiles[key]
                uv = np.array([geo.uv_layers[0][i] for i in corners]) if geo.uv_layers else np.zeros((3,2))
                uv = np.clip(uv - np.floor(uv.min(axis=0)+1e-5), 0, 1)
                uv = np.rint(uv*31).astype(int) + [32*(slot%2), 224]
                ids = [vertices.setdefault(tuple(xyz[i]),len(vertices)) for i in corners]
                if len(set(ids)) == 3:
                    faces.append("{"+row(ids)+","+row(uv.ravel())+f",{slot//2},128"+"}")
        print(f"static const struct Point bike_{part}_v[]="+row(row((*v,0)) for v in vertices)+";",file=out)
        print(f"static const struct Face bike_{part}_f[]="+row(faces)+";",file=out)
        if part != "body":
            print(f"static const struct Point bike_{part}_axle="+row((*np.rint(axle*64).astype(int),0))+";",file=out)
    assert 0<len(atlas)<=10
    image = np.zeros((32, 32*len(atlas)),dtype="<u2")
    for i,tile in enumerate(atlas):
        image[:,i*32:i*32+32]=tile
    image.tofile(build/"bike-pixels.bin")
    print(f"enum {{ BIKE_PIXELS_W={image.shape[1]}, BIKE_RADIUS_Q8={round(wheel_diameter*128)} }};",file=out)
    print("static const struct Point bike_seat="+row((*np.rint(frames["ped_frontseat"][:3,3]*64).astype(int),0))+";",file=out)

    disc=build.parent/"disc"
    header=(disc/"clip_list.h").read_text()
    count=int(re.search(r"player_poses\[\]\[(\d+)\]", (disc/"player.h").read_text())[1])
    with (disc/"POSES.BIN").open("rb") as bank:
        for clip in ("Ride","Fwd"):
            sector,frames_count=map(int,re.search(r'\{"bikes","BIKEs_'+clip+r'",(\d+),(\d+),',header).groups())
            bank.seek(sector*2048+(frames_count-1)*count*6)
            pose=np.frombuffer(bank.read(count*6),"<i2").reshape(count,3)
            assert abs(pose).max()<128
            print(f"static const signed char rider_{clip.lower()}[][3]="+row(row(v) for v in pose)+";",file=out)
