# meshsyd-maps

Makes the offline map and terrain files for [MeshSyd](https://github.com/notmasteryet/MeshSyd) on a LilyGo T-Deck: give it a
state, a country or a region code, and it downloads the data, converts it and copies the files to the SD card.

```bash
pipx install ./tools/maps            # from a MeshSyd checkout; or: pipx install meshsyd_maps-1.0.0-py3-none-any.whl
meshsyd-maps --list okla             # find a region's name
meshsyd-maps oklahoma --out /Volumes/CARD
```

Python 3.9 or newer; plain `pip install` in a virtual environment works too. Everything else, including region codes,
limits and the file formats: [docs/OFFLINE_MAPS.md](https://github.com/notmasteryet/MeshSyd/blob/main/docs/OFFLINE_MAPS.md).

Map data © OpenStreetMap contributors (ODbL). Terrain: [Mapterhorn](https://mapterhorn.com/attribution) and its sources.
