"""Find separate building footprints when a distant proxy spans an open road."""
import numpy as np
from shapely import LineString, STRtree, buffer, intersects_xy, polygons, union_all


class RoadCrossings:
    def __init__(self, world, names):
        materials = np.memmap(world / "city-material.raw", mode="r",
                              dtype=[("uv", "<f4", (3, 2)), ("image", "<u4")])
        city = np.memmap(world / "city-mesh.raw", mode="r",
                         dtype=[("points", "<f4", (3, 3)), ("color", "u1", 4)])
        asphalt = np.loadtxt(world / "asphalt-ids.txt", dtype=int)
        road = city["points"][np.isin(materials["image"], asphalt)]
        # Ignore shared curb edges and roads on another storey.
        self.roads = buffer(polygons(road[:, :, :2]), -0.15)
        self.index = STRtree(self.roads)
        self.low = road[:, :, 2].min(axis=1) - 4
        self.high = road[:, :, 2].max(axis=1) + 4
        self.offsets = np.cumsum([0] + [n for _, n in names])
        self.mesh = np.memmap(world / "near-building.raw", mode="r",
                              dtype=[("points", "<f4", (3, 3)), ("uv", "<f4", (3, 2)),
                                     ("image", "<u4"), ("color", "u1", 4)])

    def crosses(self, box, *, opposite_only=False):
        # A street entering and leaving at the same corner intersects adjacent
        # sides. Its two crossings create a false facade just like a through road.
        crossed = 0
        for side, (a, b) in enumerate(((0, 2), (1, 3), (0, 1), (2, 3))):
            edge = LineString([box[a, :2], box[b, :2]])
            candidates = self.index.query(edge, predicate="intersects")
            hits = candidates[(self.low[candidates] <= box[a, 2]) &
                              (self.high[candidates] >= box[a, 2])]
            if union_all(self.roads[hits]).intersection(edge).length >= 5:
                if crossed & (1 << (side ^ 1)) or (crossed and not opposite_only):
                    return True
                crossed |= 1 << side
        return False

    def parts(self, placement, box, *, opposite_only=False, with_roof=False):
        """Return fractional u/v bounds of elevated, connected geometry."""
        start, end = self.offsets[placement:placement + 2]
        points = self.mesh["points"][start:end]
        upper = points[points[:, :, 2].min(axis=1) > box[0, 2] + 3]
        footprint = union_all(buffer(polygons(upper[:, :, :2]), 0.15))
        axes = box[[1, 2], :2] - box[0, :2]
        transform = (axes / (axes * axes).sum(axis=1)[:, None]).T
        for part in getattr(footprint, "geoms", [footprint]):
            if part.area < 12:
                continue
            local = np.clip((np.asarray(part.exterior.coords) - box[0, :2]) @ transform, 0, 1)
            lo, hi = local.min(axis=0), local.max(axis=0)
            clipped = box[:4].copy()
            clipped[:, :2] = box[0, :2] + np.array([lo, [hi[0], lo[1]], [lo[0], hi[1]], hi]) @ axes
            if not self.crosses(clipped, opposite_only=opposite_only):
                if with_roof:
                    vertices = upper.reshape(-1, 3)
                    inside = intersects_xy(part, vertices[:, 0], vertices[:, 1])
                    yield lo, hi, vertices[inside, 2].max()
                else:
                    yield lo, hi
