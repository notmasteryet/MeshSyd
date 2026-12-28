#!/usr/bin/env python3
"""OpenStreetMap extract (.osm.pbf, e.g. from download.geofabrik.de) -> MeshSyd offline map (.msmap).

  meshsyd-osm2map oklahoma.osm.pbf oklahoma.msmap

The extract is ordered by object ID, so a small device can't look up "what is here" in it. This writes only what
the map draws, cut into tiles at three levels of detail, with an index: a view reads a few tiles.

Little endian. "MSM1", u32 levels, then per level u32 zoom, x0, y0, nx, ny, index offset. Index: nx*ny+1 u32 file
offsets, row by row (tile i = [i], [i+1]). Tile: features in drawing order, each u8 class, u8 name length, name,
varint point count, then zigzag varint dx, dy (the first from 0, 0), in 1/4096 of the tile; may reach outside it.
Map data (c) OpenStreetMap contributors, ODbL: the map shows this credit.
"""
import math, struct, sys, time
from array import array
from collections import defaultdict
import osmium

WATER, ISLAND, STREAM, RIVER, RAIL, STREET, SECOND, PRIMARY, MOTORWAY = range(1, 10)
CITY, TOWN, VILLAGE, HAMLET = range(20, 24)
ROADS = dict(motorway=MOTORWAY, trunk=MOTORWAY, primary=PRIMARY, secondary=SECOND, tertiary=SECOND, motorway_link=SECOND,
             trunk_link=SECOND, primary_link=SECOND, residential=STREET, unclassified=STREET, living_street=STREET)
PLACES = dict(city=CITY, town=TOWN, village=VILLAGE, suburb=VILLAGE, hamlet=HAMLET)
# zoom, classes, simplify by (units), smallest water (units), names on roads
LEVELS = [(8, {WATER, ISLAND, PRIMARY, MOTORWAY, CITY, TOWN}, 8, 60, False),
          (11, {WATER, ISLAND, RIVER, RAIL, SECOND, PRIMARY, MOTORWAY, CITY, TOWN, VILLAGE}, 8, 50, True),
          (13, set(range(1, 24)), 4, 30, True)]
U = 4096


def simplify(p, tol):   # Douglas-Peucker
    n = len(p)
    if n < 3: return p
    keep = bytearray(n); keep[0] = keep[-1] = 1
    stack = [(0, n - 1)]; t2 = tol * tol
    while stack:
        a, b = stack.pop()
        ax, ay = p[a]; dx = p[b][0] - ax; dy = p[b][1] - ay; d2 = dx * dx + dy * dy
        best = t2; k = 0
        for i in range(a + 1, b):
            x = p[i][0] - ax; y = p[i][1] - ay
            if d2:
                c = dx * y - dy * x; e = c * c / d2
                t = dx * x + dy * y
                if t < 0: e = x * x + y * y
                elif t > d2: e = (x - dx) ** 2 + (y - dy) ** 2
            else: e = x * x + y * y
            if e > best: best = e; k = i
        if k: keep[k] = 1; stack.append((a, k)); stack.append((k, b))
    return [q for q, f in zip(p, keep) if f]


def clip(poly, axis, lim, above):   # Sutherland-Hodgman, one side
    out = []
    prev = poly[-1]; pin = (prev[axis] >= lim) == above
    for q in poly:
        qin = (q[axis] >= lim) == above
        if qin != pin:
            t = (lim - prev[axis]) / (q[axis] - prev[axis])
            o = round(prev[1 - axis] + t * (q[1 - axis] - prev[1 - axis]))
            out.append((lim, o) if axis == 0 else (o, lim))
        if qin: out.append(q)
        prev, pin = q, qin
    return out


def varint(b, v):
    while v > 127: b.append(v & 127 | 128); v >>= 7
    b.append(v)


class Level:
    def __init__(self, z, classes, tol, small, names):
        self.z, self.classes, self.tol, self.small, self.names = z, classes, tol, small, names
        self.only = None   # the tiles wanted (None: all)
        self.tiles = defaultdict(list); self.size = U << z; self.max = 1 << z

    def put(self, tx, ty, cls, name, pts):
        if not (0 <= tx < self.max and 0 <= ty < self.max) or (self.only is not None and (tx, ty) not in self.only): return
        b = bytearray((cls, len(name))); b += name; varint(b, len(pts))
        px, py = tx * U, ty * U
        for x, y in pts:
            d = x - px; varint(b, d * 2 if d >= 0 else -d * 2 - 1)
            d = y - py; varint(b, d * 2 if d >= 0 else -d * 2 - 1)
            px, py = x, y
        self.tiles[(tx, ty)].append((cls, bytes(b)))

    def add(self, cls, name, merc):
        if cls not in self.classes: return
        s = self.size
        p = [(round(x * s), round(y * s)) for x, y in merc]
        if len(p) == 1: return self.put(p[0][0] // U, p[0][1] // U, cls, name, p)
        poly = cls in (WATER, ISLAND)
        x0 = min(q[0] for q in p); x1 = max(q[0] for q in p); y0 = min(q[1] for q in p); y1 = max(q[1] for q in p)
        if max(x1 - x0, y1 - y0) < (self.small if poly else 1): return   # short road pieces stay: gaps show
        p = simplify(p, self.tol)
        if poly:
            if p[0] == p[-1]: p.pop()
            if len(p) < 3: return
            m = 64   # past the edge, so no seam shows
            for ty in range((y0 - m) // U, (y1 + m) // U + 1):
                q = p
                if y0 < ty * U - m: q = clip(q, 1, ty * U - m, True)
                if q and y1 > ty * U + U + m: q = clip(q, 1, ty * U + U + m, False)
                if not q: continue
                for tx in range((x0 - m) // U, (x1 + m) // U + 1):
                    r = q
                    if x0 < tx * U - m: r = clip(r, 0, tx * U - m, True)
                    if r and x1 > tx * U + U + m: r = clip(r, 0, tx * U + U + m, False)
                    if len(r) > 2: self.put(tx, ty, cls, b"", r)
            return
        if not self.names or cls in (STREAM, RIVER, RAIL): name = b""
        if x0 // U == x1 // U and y0 // U == y1 // U: return self.put(x0 // U, y0 // U, cls, name, p)
        runs = {}   # tile -> the current run of segments that touch it
        for i in range(1, len(p)):
            (ax, ay), (bx, by) = p[i - 1], p[i]
            for tx in range(min(ax, bx) // U, max(ax, bx) // U + 1):
                for ty in range(min(ay, by) // U, max(ay, by) // U + 1):
                    r = runs.get((tx, ty))
                    if r and r[0] == i - 1: r[0] = i; r[1].append(p[i])
                    else:
                        if r: self.put(tx, ty, cls, name, r[1])
                        runs[(tx, ty)] = [i, [p[i - 1], p[i]]]
        for (tx, ty), r in runs.items(): self.put(tx, ty, cls, name, r[1])


def merc(lon, lat):
    return (lon + 180) / 360, .5 - math.asinh(math.tan(math.radians(lat))) / (2 * math.pi)


def short(name):
    b = name.encode()[:40]
    return b.decode(errors="ignore").encode()


def main(srcs, dst, tiles_at=None):   # srcs: one or more extracts; tiles_at(zoom): the tiles to keep
    t0 = time.time(); levels = [Level(*l) for l in LEVELS]
    if tiles_at:
        for l in levels: l.only = set(tiles_at(l.z))

    def add(cls, name, pts):
        name = short(name)
        for l in levels: l.add(cls, name, pts)

    for src in srcs: read(src, add)
    write(levels, dst, t0)


def read(src, add):
    fp = osmium.FileProcessor(src).with_locations().with_areas(osmium.filter.KeyFilter("natural", "landuse", "waterway")) \
        .with_filter(osmium.filter.KeyFilter("highway", "railway", "waterway", "natural", "landuse", "place"))
    for o in fp:
        t = o.tags
        if o.is_node():
            c = PLACES.get(t.get("place"))
            if c and t.get("name"): add(c, t["name"], [merc(o.location.lon, o.location.lat)])
        elif o.is_way():
            c = ROADS.get(t.get("highway"))
            if not c and t.get("railway") == "rail" and "service" not in t: c = RAIL
            if not c: c = dict(river=RIVER, canal=RIVER, stream=STREAM).get(t.get("waterway"))
            if not c: continue
            p = [merc(n.lon, n.lat) for n in o.nodes if n.location.valid()]
            if len(p) > 1: add(c, (t.get("ref", "").split(";")[0] if c >= PRIMARY else "") or t.get("name", ""), p)
        elif o.is_area():
            if not (t.get("natural") == "water" or t.get("landuse") == "reservoir" or t.get("waterway") == "riverbank"): continue
            for outer in o.outer_rings():
                add(WATER, "", [merc(n.lon, n.lat) for n in outer])
                for inner in o.inner_rings(outer): add(ISLAND, "", [merc(n.lon, n.lat) for n in inner])


def write(levels, dst, t0):
    with open(dst, "wb") as f:
        f.write(b"MSM1" + struct.pack("<I", len(levels)) + bytes(24 * len(levels)))
        heads = b""
        for l in levels:
            xs = [k[0] for k in l.tiles]; ys = [k[1] for k in l.tiles]
            if not xs: sys.exit("nothing to draw in this file")
            x0, y0, nx, ny = min(xs), min(ys), max(xs) - min(xs) + 1, max(ys) - min(ys) + 1
            at = f.tell(); f.write(bytes(4 * (nx * ny + 1)))
            idx = array("I"); big = 0
            for y in range(y0, y0 + ny):
                for x in range(x0, x0 + nx):
                    idx.append(f.tell())
                    b = b"".join(d for _, d in sorted(l.tiles.pop((x, y), []), key=lambda q: q[0]))
                    big = max(big, len(b)); f.write(b)
            idx.append(f.tell()); end = f.tell()
            f.seek(at); f.write(struct.pack(f"<{len(idx)}I", *idx)); f.seek(end)
            heads += struct.pack("<6I", l.z, x0, y0, nx, ny, at)
            print(f"zoom {l.z}: {nx} x {ny} tiles, {(end - at) / 1e6:.1f} MB, largest tile {big / 1024:.0f} KB")
        f.seek(8); f.write(heads)
    print(f"{dst}: {end / 1e6:.1f} MB in {time.time() - t0:.0f} s")


def cli():
    if len(sys.argv) < 3 or sys.argv[1].startswith("-"): sys.exit("usage: meshsyd-osm2map IN.osm.pbf... OUT.msmap")
    main(sys.argv[1:-1], sys.argv[-1])


if __name__ == "__main__": cli()
