# MeshSyd on Anbernic RG35XX (muOS)

The desktop app (`host/app/main_sdl.cpp`, touch view) built for the RG35XX handhelds (Allwinner H700,
aarch64, 640x480, no touch screen) running muOS, with `MESHSYD_HANDHELD`:

- **D-pad navigation** (`host/app/Handheld.inc`): a focus ring moves between whatever a tap would act on;
  A = tap (hold = long press), B = back, Select = Home (hold 1.5 s: quit), L1/R1 = page up/down
  (in a text field: cursor). Up/down scroll half a page first when the next item isn't in sight.
- **USB in userspace** (`host/platform/linux/UsbCdcPort.cpp`): muOS has no USB-serial driver, so the
  CDC-ACM device is driven through usbdevfs. Covers native-USB nodes (ESP32-S3/C6, nRF52); CH340/CP210x
  bridges (the CYD) are not supported. The node needs companion firmware with USB enabled
  (pocket: `WS_C6_LCD147_meshsyd_usb`).
- A wait screen until a node answers on USB (A: open the last node offline); unplugging returns to it.

## Build

```sh
make            # -> dist/MeshSyd/ (meshsyd, mux_launch.sh, glyph/)
```

Needs an aarch64 cross compiler (`TOOLCHAIN` / `CROSS`), SDL2 2.x headers (`SDL_INC`; muOS's libSDL2 is
used at run time through a link stub) and the LVGL 8.3 / mbedTLS sources of a desktop CMake build
(`host/build/_deps`). Defaults point at the Meshtard project's toolchain and SDL2 headers.

Copy `dist/MeshSyd/` to `MUOS/application/MeshSyd/` on the SD card; it appears under Applications.
Saved state lives in `MeshSyd/data/`, logs in `run.log` (last 3 kept).

## Testing without the device

- Mac/Linux desktop variant: `cmake -S host -B host/build-hh -DMESHSYD_HANDHELD_TEST=ON`; arrows = D-pad,
  Enter = A, Backspace/Esc = B, Tab = Select, PgUp/PgDn = L1/R1. Headless scripts take `pad <button>`.
- The arm64 binary in Docker (SDL_VIDEODRIVER=dummy) against `host/tools/fake_node.py --tcp`.
