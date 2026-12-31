"""Build the coarse land underlay and keep it below the roads it supports."""
import math
import statistics
import struct

import numpy as np


def write_land(path, cells, bounds, asphalt):
    # Each grid vertex supports triangles up to a cell away. A road next to
    # a tower must constrain the neighboring samples as well as its own cell.
    road_limit = {}
    for tri in asphalt:
        normal = np.cross(tri[1]-tri[0], tri[2]-tri[0])
        if abs(normal[2]) <= 2*max(abs(normal[0]), abs(normal[1]), .001):
            continue
        grid = tri[:, :2]/64 - .5
        low = np.floor(grid.min(0)).astype(int)
        high = np.ceil(grid.max(0)).astype(int)
        for y in range(low[1], high[1]+1):
            for x in range(low[0], high[0]+1):
                limit = math.floor(float(tri[:, 2].min())*64)-32
                road_limit[x,y] = min(road_limit.get((x,y),limit),limit)
    changed = 0
    xmin, xmax, ymin, ymax = bounds
    with path.open('w') as out:
        print('static const short land_height[CITY_H][CITY_W]={', file=out)
        for y in range(ymin, ymax+1):
            row = []
            for x in range(xmin, xmax+1):
                cell = cells.get((x,y))
                height = -32768
                if cell:
                    roads = [face[2] for face in struct.iter_unpack('<9hH', cell.with_suffix('.road').read_bytes())]
                    lows = [lo for lo,hi,mask,pad in struct.iter_unpack('<hhBB',cell.read_bytes()[8:6152]) if lo!=-32768]
                    if roads or len(lows)>80:
                        height = round(statistics.median(roads or lows))-32
                        limit = road_limit.get((x,y),height)
                        changed += height>limit
                        height = min(height,limit)
                row.append(str(height))
            print('{'+','.join(row)+'},', file=out)
        print('};', file=out)
    print(f'Lowered {changed} distant terrain samples to road grade')
