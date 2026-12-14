# /// script
# dependencies = ["lz4"]
# ///
"""Pack resident retail locomotion poses and root-track movement rates."""
import lz4.block
import json
import re
import struct
from pathlib import Path

out = Path(__file__).resolve().parents[1] / "build/disc"
header = (out / "player.h").read_text()
start = header.index("static const struct Point player_poses")
end = header.index("};", start) + 2
source = header[start:end]
vertices = int(re.search(r"player_poses\[\]\[(\d+)\]", source)[1])
definitions = re.findall(r"^#define .*", source, re.M)
points = [tuple(map(int, p)) for p in re.findall(r"\{(-?\d+),(-?\d+),(-?\d+),0\}", source)]
assert points and len(points) % vertices == 0
poses = [points[i:i+vertices] for i in range(0, len(points), vertices)]

# Match the resident player topology to the retail clips already baked for
# the animation browser. Jumping needs no CD seek during gameplay.
clips = (out / "clip_list.h").read_text()
with (out / "POSES.BIN").open("rb") as bank:
    for label in ("launch", "glide", "land"):
        match = re.search(r'\{"ped","JUMP_' + label + r'",(\d+),(\d+),(\d+)\}', clips)
        sector, frames, ticks = map(int, match.groups())
        definitions.extend([f"#define ANIM_{label.upper()} {len(poses)}",
                            f"#define FRAMES_{label.upper()} {frames}",
                            f"#define TICKS_{label.upper()} {ticks}"])
        bank.seek(sector * 2048)
        for _ in range(frames):
            poses.append(list(struct.iter_unpack("<3h", bank.read(vertices * 6))))

catalog = json.loads((out / "animations.json").read_text())
labels = {"walk_player":"WALK", "run_player":"RUN", "walk_back":"BACK"}
with (out / "ANIMS.BIN").open("rb") as bank:
    for clip in catalog["clips"]:
        label = labels.get(clip["name"].lower())
        if not label or catalog["packages"][clip["package"]]["source"].lower() != "anim/ped.ifp":
            continue
        track = next(t for t in clip["tracks"] if t["bone"].lower() == "root")
        assert track["format"] == "KRT0"
        bank.seek(track["offset"])
        keys = list(struct.iter_unpack("<8f", bank.read(track["keys"] * 32)))
        travel = abs(keys[-1][5] - keys[0][5]) * 64
        rate = round(travel / (keys[-1][7] - keys[0][7]) * 256 / 60)
        definitions.extend([f"#define TRAVEL_{label} {round(travel)}", f"#define RATE_{label} {rate}"])

# UV seams can have identical skinned coordinates in every gameplay pose.
# Keep separate draw vertices and share only the baked animation tracks.
tracks = {}
remap = []
assert all(len(pose) == vertices for pose in poses)
for track in zip(*poses):
    remap.append(tracks.setdefault(track, len(tracks)))
with (out / "player_packed.h").open("w") as f:
    print(header[:start], *definitions, sep="\n", file=f)
    print("static const unsigned short pose_vertex[]={"+",".join(map(str,remap))+"};",file=f)
    print("struct PackedPosePoint {signed char x,y,z;};", file=f)
    # Store one original pose for each four-frame block and encode the other
    # poses relative to it. Any pose takes at most one decompression to seek.
    raw=[b"".join(struct.pack("<3b",*point) for point in frame) for frame in zip(*tracks)]
    data=bytearray()
    offsets=[]
    for i,frame in enumerate(raw):
        offsets.append(len(data))
        if i%4:
            base=raw[i-i%4]
            delta=bytes((a-b)&255 for a,b in zip(frame,base))
            packed=lz4.block.compress(delta,mode="high_compression",store_size=False)
            assert lz4.block.decompress(packed,uncompressed_size=len(frame))==delta
            data.extend(packed)
        else:data.extend(frame)
    offsets.append(len(data))
    print(f"#define POSE_TRACKS {len(tracks)}",file=f)
    print("static const unsigned int pose_offsets[]={"+",".join(map(str,offsets))+"};",file=f)
    print("static const unsigned char pose_data[]={",file=f)
    for i in range(0,len(data),32):
        print(",".join(map(str,data[i:i+32]))+",",file=f)
    print("};", header[end:], file=f)
