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
    # Pick shared reference poses by the bytes their deltas save. Each
    # frame still needs at most one decode, including nonsequential seeks.
    raw=[b"".join(struct.pack("<3b",*point) for point in frame) for frame in zip(*tracks)]
    def encode_delta(frame, base):
        delta=bytes((a-b)&255 for a,b in zip(frame,base))
        return lz4.block.compress(delta,mode="high_compression",store_size=False)
    costs=[[len(encode_delta(frame,base)) for base in raw] for frame in raw]
    refs=list(range(len(raw)))
    keys=set()
    sizes=[len(frame) for frame in raw]
    while True:
        gains=[sum(max(0,sizes[i]-costs[i][j]) for i in range(len(raw)) if i not in keys and i!=j)
               - (len(raw[j])-sizes[j]) if j not in keys else -1 for j in range(len(raw))]
        key=gains.index(max(gains))
        if gains[key]<=0:break
        keys.add(key)
        refs[key]=key
        sizes[key]=len(raw[key])
        for i in range(len(raw)):
            if i not in keys and costs[i][key]<sizes[i]:
                refs[i]=key
                sizes[i]=costs[i][key]
    assert len(refs)<=256
    print("static const unsigned char pose_reference[]={"+",".join(map(str,refs))+"};",file=f)
    data=bytearray()
    offsets=[]
    for i,frame in enumerate(raw):
        offsets.append(len(data))
        if refs[i]==i:
            data.extend(frame)
        else:
            base=raw[refs[i]]
            assert refs[refs[i]]==refs[i]
            packed=encode_delta(frame,base)
            delta=lz4.block.decompress(packed,uncompressed_size=len(frame))
            assert bytes((x+y)&255 for x,y in zip(delta,base))==frame
            data.extend(packed)
    offsets.append(len(data))
    print(f"#define POSE_TRACKS {len(tracks)}",file=f)
    print("static const unsigned int pose_offsets[]={"+",".join(map(str,offsets))+"};",file=f)
    print("static const unsigned char pose_data[]={",file=f)
    for i in range(0,len(data),32):
        print(",".join(map(str,data[i:i+32]))+",",file=f)
    print("};", header[end:], file=f)
