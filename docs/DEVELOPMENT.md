# Developing MeshSyd

## Get the source and build tools

```bash
git clone --recurse-submodules https://github.com/notmasteryet/meshsyd.git
cd meshsyd
# already cloned without submodules:  git submodule update --init
```

Firmware builds use PlatformIO, either:

- **The command line:** `pip install -U platformio` (needs Python 3.8+). The tool is `pio`.
- **VS Code:** install the "PlatformIO IDE" extension.

The first build downloads the ESP32 toolchain and libraries (LVGL, LovyanGFX, RadioLib). That takes a few
minutes. Board specifics, envs and flashing: [variants/cyd_lr1121](../variants/cyd_lr1121/README.md),
[variants/ws_c6_lcd147](../variants/ws_c6_lcd147/README.md). The apps: [host/README.md](../host/README.md).

## Layout

| Path | |
|---|---|
| `ui/core/` | shared UI core: data, history, mesh actions and events, one file per area; `UITask.h`, `meshsyd_ui.h`, `lv_conf.h` |
| `ui/touch/` | the touch view (CYD and every app): one file per group of screens, shared helpers in `touch.h` |
| `ui/pocket/` | the knob view (C6 pocket) |
| `ui/fonts/` | generated fonts (1×; `hd/`: 2× and 3× for the apps) |
| `companion/` | the companion firmware with the UI hooks |
| `variants/` | boards |
| `host/` | desktop, browser, Android and RG35XX apps |
| `room/` | MeshSyd's room server additions (`posts` console command) |
| `tools/` | fonts, upstream sync and watch, room build; `tools/maps/`: the `meshsyd-maps` package ([OFFLINE_MAPS.md](OFFLINE_MAPS.md)) |

## Following upstream MeshCore

- `companion/` is MeshSyd's copy of upstream MeshCore's `examples/companion_radio`, with the on-device UI hooks
  (`ui*` helpers; extra UI events in `ui/MeshSydEvents.h`). Its first commit (`67ed7a2`) is upstream's code
  unchanged, so `git diff 67ed7a2 -- companion` shows MeshSyd's changes. `companion/UPSTREAM_BASE` is the
  upstream commit it follows; `python3 tools/sync_companion.py [ref]` merges upstream's later changes into it
  (`--check` first; conflicts are left as markers to resolve, like a rebase).
- MeshCore is the submodule `meshcore/`, branch `meshsyd-patches` of the fork: upstream plus a few library
  patches (clock never rewinds; radio frequency error, incl. the LR1121's). PlatformIO compiles it straight from
  the submodule (`src_dir = meshcore/src`), so it builds like an in-tree MeshCore variant. Bumping MeshCore:
  rebase the patches on the new release, update the submodule, run `tools/sync_companion.py`, and re-check
  `[arduino_base]`/`[esp32_base]` in `platformio.ini` against MeshCore's own.
- Changes worth offering upstream: [UPSTREAM.md](UPSTREAM.md). Every MeshSyd addition to the protocol:
  [PROTOCOL_EXTENSIONS.md](PROTOCOL_EXTENSIONS.md); `tools/watch_upstream.py` checks MeshCore for look-alikes,
  so MeshSyd can switch to an upstream equivalent when one appears.

## Firmware notes

- USB: the `*_meshsyd_usb` envs also serve the companion protocol over USB serial (BLE stays on), for a
  computer or Android app. They can't use `MESH_DEBUG` (logs share the port).
- LVGL asserts reboot with a log line instead of hanging.

## T-Deck debug build

`LilyGo_TDeck_meshsyd_debug` logs to USB serial and takes commands there, one per line, that drive the screen
(`variants/lilygo_tdeck/devtools.cpp`): `home`, `tap X Y`, `type TEXT`, `enter`, `scroll N`, `stat`, ... No companion
protocol over USB in this build; flash `LilyGo_TDeck_meshsyd_usb` afterwards.

## Releasing

1. Version: `MESHSYD_VERSION` in `ui/meshsyd_ui.h`; `versionName` and `versionCode` (+1) in `host/android/app/build.gradle`.
2. [CHANGELOG.md](CHANGELOG.md). Build every firmware env and the apps, run `ctest` in `host/build`.
3. Commit, tag `vX.Y.Z`, push both. Pushing `main` also deploys the browser app (GitHub Pages).
4. Build the files from a clean checkout of the tag. T-Deck: `firmware.bin` is the update (flash at `0x10000`, keeps
   key and settings); the first-install image (at `0x0`) is `esptool merge_bin` of bootloader, partitions, boot_app0
   and firmware. Make the GitHub release page and attach them.

`meshsyd-maps` has its own version, in `tools/maps/meshsyd_maps/__init__.py`: `pip wheel --no-deps tools/maps`.

## Fonts

The `ui/fonts/*.c` files are generated with `tools/mkfont.py` (Python + Pillow + fontTools, a stand-in for
lv_font_conv):

```bash
python tools/mkfont.py <font.ttf> <size_px> <c_name> "<ranges>" <out.c>
# e.g. python tools/mkfont.py Inter-Regular.ttf 12 inter_12 "0x20-0x7E,0xA0-0xFF,0x400-0x45F" inter_12.c
tools/mkfonts_hd.sh <inter-ttf-dir> <fa-webfonts-dir>      # ui/fonts/hd/: the 2x / 3x fonts for the apps
```

A new icon: add it to the 1× icon fonts with `tools/addglyph.py` (it appends the glyph and leaves the others
byte for byte; a full regeneration with newer Pillow moves some by a pixel), then rerun `mkfonts_hd.sh`, which
takes the glyph list from the 1× fonts:

```bash
python tools/addglyph.py fa-solid-900.ttf 14 0xF279 ui/fonts/icons_14.c
python tools/addglyph.py fa-solid-900.ttf 18 0xF279 ui/fonts/icons_18.c
```

Then `#define I_<NAME>` with its UTF-8 bytes in `ui/meshsyd_ui.h`.

Sources:

- [Inter](https://rsms.me/inter/) 4.1 by Rasmus Andersson, SIL Open Font License 1.1
- [Font Awesome](https://fontawesome.com) 5.15.4 Free (Solid; Bluetooth from Brands), SIL Open Font License 1.1

## TODO

- A units setting: miles and feet instead of km and metres (terrain, line of sight, distances, telemetry).
- Purge old contacts: remove the contacts that are not favourites and were not heard for 30 days. Show how many
  before removing; do nothing while the clock is not set (every age would be wrong).

## Ideas

- E-ink view (Waveshare 2.9"); a 128×64 OLED is unlikely to fit the UI.
- Raspberry Pi (fbdev/DRM): low priority.
