# /// script
# dependencies = ["numpy"]
# ///
"""Bake six cutout views of a leaf-only placement into its unused page atlas."""
from pathlib import Path
import json
import struct

import numpy as np

TILE_W, TILE_H = 21, 32
SAMPLES = 3
FACE = np.dtype([("ids", "<u2", 3), ("uv", "u1", (3, 2)), ("tex", "u1"), ("shade", "u1")])


def bake(points, faces, texture):
    # Preserve the resident leaf tile's exact PS1 colours and transparent zero.
    palette, texels = np.unique(texture, return_inverse=True)
    if len(palette) < 2 or len(palette) > 16 or palette[0] != 0:
        return None
    texels = texels.reshape(64, 64)
    bottom, top = map(int, (points[:, 2].min(), points[:, 2].max()))
    if top <= bottom:
        return None
    atlas = np.zeros((64, 64), dtype="u1")
    spans = []
    width, height = TILE_W*SAMPLES, TILE_H*SAMPLES
    row, col = np.indices((height, width))
    py = top - (row + 0.5)*(top-bottom)/height
    for view in range(6):
        angle = view*np.pi/3
        c, s = np.cos(angle), np.sin(angle)
        x = points[:, 0]*c - points[:, 1]*s
        depth = points[:, 0]*s + points[:, 1]*c
        left, right = int(np.floor(x.min())), int(np.ceil(x.max()))
        if right <= left:
            return None
        spans.extend((left, right))
        px = left + (col + 0.5)*(right-left)/width
        nearest = np.full((height, width), np.inf)
        pixels = np.zeros((height, width), dtype="u1")
        for face in faces:
            ids = face["ids"] & 1023
            ax, bx, cx = x[ids]
            ay, by, cy = points[ids, 2]
            determinant = (bx-ax)*(cy-ay) - (cx-ax)*(by-ay)
            if abs(determinant) < 0.001:
                continue
            b = ((px-ax)*(cy-ay) - (cx-ax)*(py-ay))/determinant
            c_weight = ((bx-ax)*(py-ay) - (px-ax)*(by-ay))/determinant
            a = 1-b-c_weight
            z = a*depth[ids[0]] + b*depth[ids[1]] + c_weight*depth[ids[2]]
            uv = face["uv"]
            u = np.floor(a*uv[0, 0]+b*uv[1, 0]+c_weight*uv[2, 0]).astype(int) % 64
            v = np.floor(a*uv[0, 1]+b*uv[1, 1]+c_weight*uv[2, 1]).astype(int) % 64
            color = texels[v, u]
            inside = (a >= 0) & (b >= 0) & (c_weight >= 0) & (color != 0) & (z < nearest)
            pixels[inside] = color[inside]
            nearest[inside] = z[inside]
        samples = pixels.reshape(TILE_H, SAMPLES, TILE_W, SAMPLES)
        votes = np.stack([(samples == i).sum(axis=(1, 3)) for i in range(1, len(palette))])
        tile = np.where(votes.sum(0) >= 5, votes.argmax(0)+1, 0)
        if not tile.any():
            return None
        x0, y0 = view % 3*TILE_W, view // 3*TILE_H
        atlas[y0:y0+TILE_H, x0:x0+TILE_W] = tile
    packed = atlas[:, ::2] | (atlas[:, 1::2] << 4)
    meta = struct.pack("<4s14h", b"BSH1", bottom, top, *spans)
    return palette.astype("<u2").tobytes().ljust(32, b"\0"), packed.tobytes(), meta


def main():
    out = Path(__file__).resolve().parents[1]/"build/disc"
    names = json.loads((out.parent/"world/near-building.json").read_text())
    textures = np.fromfile(out/"leaf-textures.raw", dtype="<u2").reshape(-1, 64, 64)
    count = 0
    with (out/"BLDNEAR.BIN").open("rb") as source, (out/"building-drive.bin").open("r+b") as bank:
        while header := source.read(8):
            n, f, placement, flags = struct.unpack("<4H", header)
            start = source.tell()-8
            length = (2600+8*n+14*f+64*bool(flags & 0x8000)+2047) & ~2047
            source.seek(start+length)
            if names[placement][0] != "new_bushtest" or (flags & 0x03ff) != 1:
                continue
            bank.seek(start)
            page = bank.read(length)
            flags = struct.unpack_from("<H", page, 6)[0]
            if (flags & 0x3800) != 0x3000 or flags & 0x8000:
                continue
            points = np.frombuffer(page, "<i2", 4*n, 2600).reshape(-1, 4)[:, :3].astype(float)
            faces = np.frombuffer(page, FACE, f, 2600+8*n)
            materials = np.unique(faces["tex"])
            if len(materials) != 1 or not 32 <= materials[0] < 32+len(textures):
                continue
            result = bake(points, faces, textures[int(materials[0])-32])
            if result is not None:
                palette, atlas, meta = result
                bank.seek(start+8)
                bank.write(palette+atlas+meta)
                count += 1
    print(f"Baked six distant cutouts for {count} bush pages")


if __name__ == "__main__":
    main()
