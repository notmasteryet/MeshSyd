# Offline map

Experimental; LilyGo T-Deck, and the desktop app for trying it out. The map, the ground heights and everything worked
out from them come from files on an SD card. Nothing is downloaded by the device and nothing is sent over the mesh.

## Making the files

`meshsyd-maps` runs on a computer (Python 3.9+). From a MeshSyd checkout:

```bash
pipx install ./tools/maps       # or: pip install ./tools/maps, in a virtual environment
meshsyd-maps --list okla        # regions with that in their name
meshsyd-maps oklahoma --out /Volumes/CARD
```

It downloads the region's [Geofabrik](https://download.geofabrik.de) extract (OpenStreetMap) and the
[Mapterhorn](https://mapterhorn.com) terrain tiles that cover it, converts both and copies two files to the top folder
of the card:

| File | | Oklahoma |
|---|---|---|
| `<name>.msmap` | roads, water, places | 22 MB |
| `<name>.msdem` | ground heights, about 30 m apart, whole metres | 95 MB |

The first run takes minutes, mostly downloading. Downloads are kept in `~/.cache/meshsyd-maps` and can be deleted at
any time.

The card: FAT32 or exFAT. The T-Deck uses the first 4 maps and the first 4 terrain files, by name.

| Option | |
|---|---|
| `REGION...` | one or more names, codes or `.geojson` files |
| `--out DIR` | where the files go (default: the current folder) |
| `--list TEXT` | look up a name |
| `--merge NAME` | put all the regions into one pair of files |
| `--no-map`, `--no-terrain` | make only the other file |
| `--fresh` | download the map data again (OpenStreetMap changes daily) |
| `--radius KM` | see below; default 100 |
| `--cache DIR` | keep downloads elsewhere |

### MeshMapper regions

A three-letter code such as `OKC` or `TUL` means the [MeshMapper](https://meshmapper.net) region:

```bash
meshsyd-maps OKC TUL --merge okmesh --out /Volumes/CARD
```

Its boundary is looked for in this order:

1. `OKC.geojson` in the current folder or the cache. A region's admin can export it: Settings > Region Boundary > Export
   GeoJSON.
2. MeshMapper's API, with an integration key from the admin in the environment variable `MESHMAPPER_API_KEY`. (Written
   from its documentation, not tried with a real key yet.)
3. Neither: a circle of `--radius` km around the airport with that code. That is **not** the region's boundary, only an
   area near it.

Any other area: draw its outline in a GeoJSON editor and pass the file, `meshsyd-maps mine.geojson`.

## Using the map

With maps on the card there is a **Map** tab. Card put in later: Settings > Offline map looks again.

- **Move:** drag, or roll the trackball. **Zoom:** I / O, or the buttons. The pin button goes back to you.
- **You** is the position saved in the node's settings, not the GPS fix. Contacts show if they've advertised a position.
- **Tap a contact's dot:** its page, or the terrain between you. Contacts > a contact > Terrain opens the same.

**Terrain** shows the ground between you and the node, raised by the earth's curve (4/3 radius, for the way radio
bends), the straight line, and in blue 60% of the first Fresnel zone, the part that should be clear. Set both antenna
heights below it.

**Line of sight** (tower button, top right) colours the area up to 60 km around you by how high an antenna there would
have to be for a straight line to yours: green 2 m, yellow 10 m, orange 30 m, red 100 m. Tap the legend for the height of
your own antenna (2, 5, 10, 20, 40 m). A rough picture comes first and gets finer; the whole area takes about a minute,
and the screen stays on until then.

Both use bare ground: trees and buildings aren't in it, so real links can be worse. Line of sight isn't a coverage
forecast either: it knows nothing about power, antennas or noise.

## In the desktop app

```bash
MESHSYD_MAP=<folder with the files> meshsyd-desktop ...
```

## File formats

Both are indexed, so a device reads only the pieces it shows. All numbers are little endian. The complete description
is at the top of each converter:

- `.msmap`: [osm2map.py](../tools/maps/meshsyd_maps/osm2map.py). Tiles at zoom 8, 11 and 13 with only what the map
  draws. `meshsyd-osm2map in.osm.pbf out.msmap` converts any extract.
- `.msdem`: [mkmap.py](../tools/maps/meshsyd_maps/mkmap.py). Heights on the Web Mercator pixel grid of zoom 12, in
  packed blocks of 64 x 64.

The device's side: `ui/touch/OfflineMap.cpp` (drawing, terrain, line of sight), `variants/lilygo_tdeck/mapfile.cpp`
(the card), `host/app/OfflineMapFile.cpp` (the desktop app).

## Credits

Map data © OpenStreetMap contributors, [ODbL](https://www.openstreetmap.org/copyright): keep the credit if you pass the
files on. Terrain: [Mapterhorn](https://mapterhorn.com/attribution) and its sources. Airport positions:
[OurAirports](https://ourairports.com/data/), public domain.
