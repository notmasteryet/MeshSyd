#!/usr/bin/env python3
"""Offline map files for MeshSyd's SD card, by region name: downloads, converts, copies.

  pipx install ./tools/maps      (or without installing: cd tools/maps; python3 -m meshsyd_maps ...)
  meshsyd-maps --list okla                         regions with that in their name
  meshsyd-maps oklahoma texas --out /Volumes/CARD  both, onto a card
  meshsyd-maps OKC TUL --out /Volumes/CARD         MeshMapper regions, by code
  meshsyd-maps mine.geojson                        any outline
      --merge NAME               all of them into one pair of files (a card can have 4)
      --no-terrain / --no-map    only the other one
      --cache DIR                downloads are kept here (default ~/.cache/meshsyd-maps); --fresh: get the map data again

A MeshMapper code's boundary comes from, in this order: OKC.geojson in the current folder or the cache (a region admin can
export it: Settings > Region Boundary > Export GeoJSON); meshmapper.net, with your integration key in MESHMAPPER_API_KEY
(wiki.meshmapper.net/zones-api); else a circle of --radius km around the airport with that code, which is NOT the
region's real boundary, only something near it.

For each region: <name>.msmap (roads, water, places: OpenStreetMap, from download.geofabrik.de; see osm2map.py) and
<name>.msdem (ground heights: mapterhorn.com, zoom 11, about 30 m in the middle latitudes, whole metres).

.msdem, little endian: "MSD1", u32 zoom (the world is 256 << zoom pixels wide, Web Mercator), then in blocks of 64 x 64
pixels u32 x0, y0, nx, ny, u32 index offset. Index: nx*ny+1 u32 offsets, row by row; an empty block has no data. Block:
i16 base, then 8 groups of 8 rows: u8 bits, 512 values of that many bits (low bit first), zigzag; each is the
difference from left + up - upper left (0 outside the block; all minus the base).
"""
import argparse, csv, hashlib, io, json, math, os, re, shutil, struct, sys, time, urllib.error, urllib.request
from array import array
from concurrent.futures import ThreadPoolExecutor

INDEX = "https://download.geofabrik.de/index-v1.json"
AIRPORTS = "https://davidmegginson.github.io/ourairports-data/airports.csv"   # public domain
TILES = "https://tiles.mapterhorn.com/{}/{}/{}.webp"
TZ = 11          # terrain tiles' zoom; 512 px, so the pixel zoom is one more
AGENT = {"User-Agent": "meshsyd-mkmap/1"}


def get(url, tries=4, headers={}):
    for k in range(tries):
        try:
            with urllib.request.urlopen(urllib.request.Request(url, headers=AGENT | headers), timeout=60) as r: return r.read()
        except urllib.error.HTTPError as e:
            if e.code == 404: return None
            if k == tries - 1 or e.code in (400, 401, 403): raise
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


def cached(cache, name, url, days):
    p = os.path.join(cache, name)
    if not os.path.exists(p) or time.time() - os.path.getmtime(p) > days * 86400:
        b = get(url)
        with open(p, "wb") as f: f.write(b)
    return p


def regions(cache):
    with open(cached(cache, "geofabrik-index.json", INDEX, 7)) as f:
        return [x["properties"] | {"rings": geo_rings(x["geometry"])} for x in json.load(f)["features"]]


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


def tiles_of(rings, z):   # the tiles an outline touches or holds
    n = 1 << z; out = set()
    pos = lambda q: ((q[0] + 180) / 360 * n, (.5 - math.asinh(math.tan(math.radians(q[1]))) / (2 * math.pi)) * n)
    flat = [(h, [pos(q) for q in p]) for h, p in rings]
    for h, p in flat:   # along the border, in steps well below a tile
        for i in range(len(p)):
            (ax, ay), (bx, by) = p[i - 1], p[i]; k = int(max(abs(bx - ax), abs(by - ay)) * 8) + 1
            for t in range(k + 1): out.add((int(ax + (bx - ax) * t / k), int(ay + (by - ay) * t / k)))
    edge = set(out)
    for h, p in flat:   # the rest are all in or all out
        if h: continue
        for x in range(int(min(q[0] for q in p)), int(max(q[0] for q in p)) + 1):
            for y in range(int(min(q[1] for q in p)), int(max(q[1] for q in p)) + 1):
                if (x, y) not in edge and (x, y) not in out and inside(flat, x + .5, y + .5): out.add((x, y))
    return sorted(out, key=lambda t: (t[1], t[0]))


# ---- outlines that aren't a whole Geofabrik region ----
def geo_rings(g):   # GeoJSON of any kind -> [(is a hole, [(lon, lat)...])]
    if not g: return []
    t = g["type"]
    if t == "FeatureCollection": return [r for f in g["features"] for r in geo_rings(f)]
    if t == "Feature": return geo_rings(g["geometry"])
    if t == "GeometryCollection": return [r for f in g["geometries"] for r in geo_rings(f)]
    polys = {"Polygon": [g.get("coordinates")], "MultiPolygon": g.get("coordinates")}.get(t, [])
    return [(k > 0, [(q[0], q[1]) for q in ring]) for p in polys for k, ring in enumerate(p)]


def load_geojson(p):
    with open(p) as f: r = geo_rings(json.load(f))
    if not r: sys.exit(f"{p}: no outline in it")
    return r


def meshmapper(code, cache, radius):
    for d in (".", cache):
        p = os.path.join(d, code + ".geojson")
        if os.path.exists(p): print(f"{code}: the outline in {p}"); return load_geojson(p)
    key = os.environ.get("MESHMAPPER_API_KEY")
    if key:
        try: b = get(f"https://{code.lower()}.meshmapper.net/get_geojson.php", headers={"X-API-Key": key})
        except urllib.error.HTTPError as e: sys.exit(f"{code}: MeshMapper refused the request ({e.code}); is the key for this region?")
        except OSError as e: sys.exit(f"{code}: no such MeshMapper region, or it can't be reached ({e})")
        if not b or not geo_rings(json.loads(b)): sys.exit(f"{code}: MeshMapper has no boundary for it")
        p = os.path.join(cache, code + ".geojson")
        with open(p, "wb") as f: f.write(b)
        print(f"{code}: MeshMapper's boundary (kept in {p})"); return load_geojson(p)
    with open(cached(cache, "airports.csv", AIRPORTS, 90), encoding="utf-8") as f:
        a = next((x for x in csv.DictReader(f) if x["iata_code"] == code and x["type"] != "closed"), None)
    if not a: return None
    lat, lon = float(a["latitude_deg"]), float(a["longitude_deg"])
    print(f"{code}: {radius:g} km around {a['name']}. Not MeshMapper's boundary: for that, see --help")
    dy = radius / 111.2; dx = dy / math.cos(math.radians(lat))
    return [(False, [(lon + dx * math.cos(k * math.pi / 36), lat + dy * math.sin(k * math.pi / 36)) for k in range(72)])]


def size(r): return sum(abs(sum(p[i - 1][0] * p[i][1] - p[i][0] * p[i - 1][1] for i in range(len(p)))) for h, p in r["rings"] if not h)


def covering(regs, rings):   # the smallest Geofabrik regions that together hold an outline
    pts = [q for h, p in rings for q in p[:: max(1, len(p) // 200)]]
    for h, p in rings:
        x0, x1 = min(q[0] for q in p), max(q[0] for q in p); y0, y1 = min(q[1] for q in p), max(q[1] for q in p)
        pts += [q for q in ((x0 + (x1 - x0) * i / 12, y0 + (y1 - y0) * j / 12) for i in range(13) for j in range(13)) if inside(rings, *q)]
    out = []; order = sorted((r for r in regs if r["urls"].get("pbf")), key=size)
    for q in pts:
        if any(inside(r["rings"], *q) for r in out): continue
        hit = next((r for r in order if inside(r["rings"], *q)), None)
        if hit: out.append(hit)
    if not out: sys.exit("no map data for this outline")
    return out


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
    t0 = time.time(); want = tiles_of(rings, TZ); d = os.path.join(cache, f"terrain-{TZ}"); os.makedirs(d, exist_ok=True)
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
    a.add_argument("--merge", metavar="NAME"); a.add_argument("--radius", type=float, default=100, metavar="KM"); a.add_argument("--no-terrain", action="store_true"); a.add_argument("--no-map", action="store_true")
    o = a.parse_args(); os.makedirs(o.cache, exist_ok=True); regs = regions(o.cache)
    fresh = set()
    if o.list is not None:
        for r in regs:
            if o.list.lower() in r["name"].lower() or o.list.lower() in r["id"].lower(): print(f"{r['id']:32} {r['name']}")
        return
    if not o.region: a.error("which region? (--list TEXT looks one up)")
    if not os.path.isdir(o.out): sys.exit(f"{o.out}: no such folder (is the card in?)")
    jobs = []   # name, extracts, outline, cut to it?
    for n in o.region:
        code = n.upper()
        rings = None
        if n.lower().endswith((".geojson", ".json")): name = os.path.splitext(os.path.basename(n))[0].lower(); rings = load_geojson(n)
        elif re.fullmatch("[A-Z0-9]{3}", code) and not any(n.lower() in (last(r), r["name"].lower()) for r in regs):
            name = code.lower(); rings = meshmapper(code, o.cache, o.radius)
            if not rings: sys.exit(f"{code}: neither a region nor an airport code I know")
        if rings: jobs.append((name, covering(regs, rings), rings, True))
        else:
            r = find(regs, n)
            b = get(r["urls"]["pbf"].replace("-latest.osm.pbf", ".poly"))
            if not b: sys.exit(f"{r['name']}: no outline")
            jobs.append((file_name(regs, r), [r], poly_rings(b.decode()), False))
    if o.merge:
        src = []
        for j in jobs: src += [r for r in j[1] if r not in src]
        jobs = [(re.sub(r"[^a-z0-9-]+", "-", o.merge.lower()), src, [q for j in jobs for q in j[2]], True)]
    for name, src, rings, cut in jobs:
        made = []; print(f"{name}: from {', '.join(r['name'] for r in src)}")
        if not o.no_map:
            pbfs = []
            for r in src:
                pbfs.append(os.path.join(o.cache, file_name(regs, r) + ".osm.pbf"))
                if not os.path.exists(pbfs[-1]) or (o.fresh and r["id"] not in fresh): download(r["urls"]["pbf"], pbfs[-1]); fresh.add(r["id"])
            from . import osm2map
            made.append(os.path.join(o.cache, name + ".msmap")); osm2map.main(pbfs, made[-1], (lambda z: tiles_of(rings, z)) if cut else None)
        if not o.no_terrain: made.append(os.path.join(o.cache, name + ".msdem")); terrain(rings, made[-1], o.cache)
        for m in made:
            to = os.path.join(o.out, os.path.basename(m))
            if os.path.abspath(to) != os.path.abspath(m):
                shutil.copyfile(m, to + ".part"); os.replace(to + ".part", to)
            print(f"  -> {to}")
    n = len([f for f in os.listdir(o.out) if f.endswith(".msmap") and f[0] != "."])
    if n > 4: print(f"{o.out} has {n} maps; the T-Deck uses the first 4 by name. --merge puts several into one.")


if __name__ == "__main__": main()
