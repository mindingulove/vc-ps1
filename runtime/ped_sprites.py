"""Bake four orthographic views of each sidewalk walk pose into a 4-bit sheet."""
from collections import Counter
import math
import re
import struct

WIDTH, HEIGHT = 12, 16
SCALE = 8  # World units per texel. The foot origin is bottom center.


def numbers(row):
    return tuple(map(int, row.split(",")))


def render_pose(points, faces, skin, forward):
    # Take four samples per texel so thin limbs survive the reduction.
    width, height = 2 * WIDTH, 2 * HEIGHT
    fx, fy = forward
    vertices = [((x*fy-y*fx)*2/SCALE + width/2, height-z*2/SCALE, x*fx+y*fy)
                for x, y, z, _ in points]
    depth = [math.inf] * (width*height)
    colors = [0] * len(depth)
    for (ia, ib, ic), uv in faces:
        ax, ay, az = vertices[ia]
        bx, by, bz = vertices[ib]
        cx, cy, cz = vertices[ic]
        area = (bx-ax)*(cy-ay) - (by-ay)*(cx-ax)
        if not area:
            continue
        for y in range(max(0, math.floor(min(ay,by,cy))), min(height, math.ceil(max(ay,by,cy)))):
            for x in range(max(0, math.floor(min(ax,bx,cx))), min(width, math.ceil(max(ax,bx,cx)))):
                dx, dy = x+.5-ax, y+.5-ay
                b = (dx*(cy-ay)-dy*(cx-ax))/area
                c = ((bx-ax)*dy-(by-ay)*dx)/area
                a = 1-b-c
                if min(a,b,c) < 0:
                    continue
                z = a*az+b*bz+c*cz
                offset = y*width+x
                if z < depth[offset]:
                    u = int(a*uv[0]+b*uv[2]+c*uv[4]) % 64
                    v = int(a*uv[1]+b*uv[3]+c*uv[5]) % 64
                    color = skin[v*64+u]
                    if color:
                        depth[offset], colors[offset] = z, color
    pixels = []
    for y in range(0, height, 2):
        for x in range(0, width, 2):
            samples = [colors[(y+j)*width+x+i] for i,j in ((0,0),(1,0),(0,1),(1,1))]
            solid = [c for c in samples if c]
            if len(solid) < 2:
                pixels.append(0)
            else:
                color = sum((sum((c>>shift)&31 for c in solid)//len(solid))<<shift for shift in (0,5,10))
                pixels.append(color or 0x8000)
    return pixels


def sprite_sheet(header, name, skin):
    poses = header.split(name+"_poses[][", 1)[1].split("};", 1)[0]
    faces = header.split(name+"_tris[]={", 1)[1].split("};", 1)[0]
    triangles = [(numbers(ids), numbers(uv)) for ids,uv in re.findall(r"\{\{([\d,]+)\},\{([\d,]+)\}", faces)]
    frames = poses.splitlines()[1:]
    assert len(frames) == 4 and triangles
    stride = WIDTH*8
    sheet = [0]*(stride*HEIGHT*2)
    for pose, frame in enumerate(frames):
        points = [numbers(row) for row in re.findall(r"\{([-\d,]+)\}", frame)]
        for view, forward in enumerate(((0,1),(1,0),(0,-1),(-1,0))):
            pixels = render_pose(points, triangles, skin, forward)
            assert any(pixels), (name, pose, view)
            left = WIDTH*(view+4*(pose%2))
            for y in range(HEIGHT):
                start = (HEIGHT*(pose//2)+y)*stride+left
                sheet[start:start+WIDTH] = pixels[y*WIDTH:(y+1)*WIDTH]

    # Spend palette entries on the largest remaining weighted color error.
    counts = Counter(c for c in sheet if c)
    palette = [0]
    candidate = counts.most_common(1)[0][0]
    error = dict.fromkeys(counts, math.inf)
    lookup = {0: 0}
    for index in range(1, min(15,len(counts))+1):
        palette.append(candidate)
        for color in counts:
            distance = sum((((color>>s)&31)-((candidate>>s)&31))**2 for s in (0,5,10))
            if distance < error[color]:
                error[color], lookup[color] = distance, index
        candidate = max(counts, key=lambda c: error[c]*counts[c])
    indices = [lookup[c] for c in sheet]
    packed = bytes(a | b<<4 for a,b in zip(indices[::2],indices[1::2]))
    return packed, struct.pack("<16H", *(palette+[0]*(16-len(palette))))
