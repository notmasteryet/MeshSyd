#!/usr/bin/env python3
"""Offline map files for MeshSyd's SD card, by region name: downloads, converts, copies.

  pip install osmium numpy pillow
  tools/mkmap.py --list okla                         regions with that in their name
  tools/mkmap.py oklahoma texas --out /Volumes/CARD  both, onto a card
      --no-terrain / --no-map    only the other one
      --cache DIR                downloads are kept here (default ~/.cache/meshsyd-maps); --fresh: get the map data again

For each region: <name>.msmap (roads, water, places: OpenStreetMap, from download.geofabrik.de; see osm2map.py) and
<name>.msdem (ground heights: mapterhorn.com, zoom 11, about 30 m in the middle latitudes, whole metres).

.msdem, little endian: "MSD1", u32 zoom (the world is 256 << zoom pixels wide, Web Mercator), then in blocks of 64 x 64
pixels u32 x0, y0, nx, ny, u32 index offset. Index: nx*ny+1 u32 offsets, row by row; an empty block has no data. Block:
i16 base, then 8 groups of 8 rows: u8 bits, 512 values of that many bits (low bit first), zigzag; each is the
difference from left + up - upper left (0 outside the block; all minus the base).
"""
import argparse, hashlib, io, json, math, os, shutil, struct, sys, time, urllib.error, urllib.request
from array import array
from concurrent.futures import ThreadPoolExecutor

INDEX = "https://download.geofabrik.de/index-v1-nogeom.json"
TILES = "https://tiles.mapterhorn.com/{}/{}/{}.webp"
TZ = 11          # terrain tiles' zoom; 512 px, so the pixel zoom is one more
AGENT = {"User-Agent": "meshsyd-mkmap/1"}


def get(url, tries=4):
    for k in range(tries):
        try:
            with urllib.request.urlopen(urllib.request.Request(url, headers=AGENT), timeout=60) as r: return r.read()
        except urllib.error.HTTPError as e:
            if e.code == 404: return None
            if k == tries - 1: raise
        except OSError:
            if k == tries - 1: raise
        time.sleep(2 ** k)


def download(url, dst):
    part = dst + ".part"; h = hashlib.md5(); t = time.time()
    with urllib.request.urlopen(urllib.request.Request(url, headers=AGENT), timeout=60) as r, open(part, "wb") as f:
        size = int(r.headers.get("Content-Length") or 0); n = 0
        while b := r.read(1 << 20):
            f.write(b); h.update(b); n += len(b)
            if time.time() - t > 5: t = time.time(); print(f"  {n / 1e6:.0f} of {size / 1e6:.0f} MB", flush=True)
    want = (get(url + ".md5") or b"").split()
    if (size and n != size) or (want and want[0].decode() != h.hexdigest()): os.remove(part); sys.exit(f"{url}: damaged download, try again")
    os.replace(part, dst)


def regions(cache):
    p = os.path.join(cache, "geofabrik.json")
    if not os.path.exists(p) or time.time() - os.path.getmtime(p) > 7 * 86400:
        with open(p, "wb") as f: f.write(get(INDEX))
    with open(p) as f: return [x["properties"] for x in json.load(f)["features"]]


def last(r): return r["id"].lower().split("/")[-1]


def find(regs, name):   # a name or an ID; "parent/ID" always means just that one
    n = name.lower().strip()
    hit = [r for r in regs if f"{r.get('parent', '')}/{r['id']}".lower() == n or ("/" in n and r["id"].lower() == n)]
    hit = hit or [r for r in regs if n in (r["name"].lower(), last(r))]
    states = [r for r in hit if r["id"].startswith("us/")]
    if len(hit) > 1 and len(states) == 1:   # Georgia
        for r in hit:
            if r is not states[0]: print(f"{states[0]['name']}: the US state (for the other one: {r.get('parent', '')}/{r['id']})")
        hit = states
    if len(hit) == 1: return hit[0]
    for r in hit: print(f"  {r.get('parent', '')}/{r['id']}  ({r['name']})")
    sys.exit(f"'{name}': " + ("more than one, use one of these" if hit else "not found; look with --list"))


def file_name(regs, r):   # "oklahoma"; with the parent when another region is called the same
    same = [q for q in regs if last(q) == last(r)]
    return last(r) if len(same) == 1 else f"{r.get('parent', '')}-{last(r)}".strip("-")


def poly_rings(text):   # Osmosis .poly
    rings, cur = [], None
    for l in text.splitlines()[1:]:
        w = l.split()
        if len(w) == 2 and cur is not None: cur.append((float(w[0]), float(w[1])))
        elif w and w[0] == "END":
            if cur: rings.append((hole, cur))
            cur = None
        elif w: cur = []; hole = w[0].startswith("!")
    return rings


def inside(rings, x, y):
    def hit(p):
        c = False; j = len(p) - 1
        for i in range(len(p)):
            (ax, ay), (bx, by) = p[i], p[j]
            if (ay > y) != (by > y) and x < (bx - ax) * (y - ay) / (by - ay) + ax: c = not c
            j = i
        return c
    return any(hit(p) for h, p in rings if not h) and not any(hit(p) for h, p in rings if h)


def tiles_of(rings):
    n = 1 << TZ
    fx = lambda lon: (lon + 180) / 360 * n
    fy = lambda lat: (.5 - math.asinh(math.tan(math.radians(lat))) / (2 * math.pi)) * n
    lon = lambda x: x / n * 360 - 180
    lat = lambda y: math.degrees(math.atan(math.sinh(math.pi * (1 - 2 * y / n))))
    out = set()
    for h, p in rings:
        if h: continue
        for a, b in p: out.add((int(fx(a)), int(fy(b))))   # the border itself
        xs = [int(fx(a)) for a, _ in p]; ys = [int(fy(b)) for _, b in p]
        for x in range(min(xs), max(xs) + 1):
            for y in range(min(ys), max(ys) + 1):
                if (x, y) not in out and any(inside(rings, lon(x + i / 4), lat(y + j / 4)) for i in range(5) for j in range(5)): out.add((x, y))
    return sorted(out, key=lambda t: (t[1], t[0]))


def pack(a):   # a 64 x 64 int array -> a block
    import numpy as np
    base = int(a.min()); v = np.zeros((65, 65), np.int32); v[1:, 1:] = a - base
    r = v[1:, 1:] - v[1:, :-1] - v[:-1, 1:] + v[:-1, :-1]
    z = np.where(r >= 0, r * 2, -r * 2 - 1).astype(np.uint32).reshape(8, 512)
    out = [struct.pack("<h", base)]
    for g in z:
        bits = int(g.max()).bit_length()
        out.append(bytes((bits,)))
        if bits: out.append(np.packbits((g[:, None] >> np.arange(bits, dtype=np.uint32) & 1).astype(np.uint8).ravel(), bitorder="little").tobytes())
    return b"".join(out)


def terrain(rings, dst, cache):
    import numpy as np
    from PIL import Image
    t0 = time.time(); want = tiles_of(rings); d = os.path.join(cache, f"terrain-{TZ}"); os.makedirs(d, exist_ok=True)
    x0 = min(x for x, _ in want); y0 = min(y for _, y in want); nx = max(x for x, _ in want) - x0 + 1; ny = max(y for _, y in want) - y0 + 1

    def tile(t):
        p = os.path.join(d, f"{t[0]}-{t[1]}.webp")
        if not os.path.exists(p):
            b = get(TILES.format(TZ, *t)) or b""   # (none: open sea)
            with open(p + ".part", "wb") as f: f.write(b)
            os.replace(p + ".part", p)
        with open(p, "rb") as f: return t, f.read()

    where = {}; done = 0; last = time.time(); got = 0
    with open(dst + ".part", "wb") as f, ThreadPoolExecutor(6) as pool:
        head = 4 + 6 * 4; count = nx * 8 * ny * 8
        f.write(bytes(head + 4 * (count + 1)))
        body = {}
        # row by row of tiles: 8 rows of blocks each, so the file is in the index's order
        idx = array("I"); rows = {}
        for t in want: rows.setdefault(t[1], []).append(t)
        for ty in range(y0, y0 + ny):
            blocks = {}
            for (tx, _), b in pool.map(tile, rows.get(ty, [])):
                done += 1; got += len(b)
                if not b: continue
                im = np.asarray(Image.open(io.BytesIO(b)).convert("RGB")).astype(np.int32)
                if im.shape[0] != 512: sys.exit(f"terrain tile {tx}/{ty}: unexpected size {im.shape}")
                m = np.clip(np.floor(im[:, :, 0] * 256 + im[:, :, 1] + im[:, :, 2] / 256 - 32768 + .5), -500, 9000).astype(np.int32)
                for j in range(8):
                    for i in range(8): blocks[(tx - x0) * 8 + i, j] = pack(m[j * 64:j * 64 + 64, i * 64:i * 64 + 64])
                if time.time() - last > 5: last = time.time(); print(f"  terrain {done} of {len(want)} tiles", flush=True)
            for j in range(8):
                for i in range(nx * 8):
                    idx.append(f.tell()); f.write(blocks.get((i, j), b""))
        idx.append(f.tell()); end = f.tell()
        f.seek(0); f.write(b"MSD1" + struct.pack("<6I", TZ + 1, x0 * 8, y0 * 8, nx * 8, ny * 8, head) + struct.pack(f"<{len(idx)}I", *idx))
    os.replace(dst + ".part", dst)
    print(f"{dst}: {end / 1e6:.1f} MB from {len(want)} tiles ({got / 1e6:.0f} MB) in {time.time() - t0:.0f} s")


def main():
    a = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    a.add_argument("region", nargs="*"); a.add_argument("--list", metavar="TEXT"); a.add_argument("--out", default=".")
    a.add_argument("--cache", default=os.path.expanduser("~/.cache/meshsyd-maps")); a.add_argument("--fresh", action="store_true")
    a.add_argument("--no-terrain", action="store_true"); a.add_argument("--no-map", action="store_true")
    o = a.parse_args(); os.makedirs(o.cache, exist_ok=True); regs = regions(o.cache)
    if o.list is not None:
        for r in regs:
            if o.list.lower() in r["name"].lower() or o.list.lower() in r["id"].lower(): print(f"{r['id']:32} {r['name']}")
        return
    if not o.region: a.error("which region? (--list TEXT looks one up)")
    if not os.path.isdir(o.out): sys.exit(f"{o.out}: no such folder (is the card in?)")
    for r in [find(regs, n) for n in o.region]:
        name = file_name(regs, r); url = r["urls"]["pbf"]; made = []
        print(f"{r['name']}:")
        if not o.no_map:
            pbf = os.path.join(o.cache, name + ".osm.pbf")
            if o.fresh or not os.path.exists(pbf): download(url, pbf)
            import osm2map
            made.append(os.path.join(o.cache, name + ".msmap")); osm2map.main(pbf, made[-1])
        if not o.no_terrain:
            poly = get(r["urls"].get("poly") or url.replace("-latest.osm.pbf", ".poly"))
            if not poly: sys.exit("no outline for this region")
            made.append(os.path.join(o.cache, name + ".msdem")); terrain(poly_rings(poly.decode()), made[-1], o.cache)
        for m in made:
            to = os.path.join(o.out, os.path.basename(m))
            if os.path.abspath(to) != os.path.abspath(m):
                shutil.copyfile(m, to + ".part"); os.replace(to + ".part", to)
            print(f"  -> {to}")


if __name__ == "__main__": main()
