# MeshSyd e-paper: s3-wio-lora (ESP32-S3 + Wio-SX1262 + 2.9" e-paper)

The user's own board: an ESP32-S3-WROOM-1-N8 (8 MB flash, no PSRAM), a Seeed Wio-SX1262 radio module, a
2.9" black/white e-paper (SSD1680, 296×128, WeAct/Waveshare V2 module), an EC11 knob with push, BOOT, one
LED and a TP4056 charger. Design and bring-up sketches: `~/Documents/KiCad/s3-wio-lora` (pin map in
`gen_schematic.py`).

The view is the pocket one (`ui/pocket/UIPocket.cpp`, same controls: turn = move, press = select, hold the
knob = the other action, BOOT click = back / hold = Home), on a 296×128 panel.

| Env | |
|---|---|
| `S3_WIO_EPD_meshsyd` | release |
| `S3_WIO_EPD_meshsyd_debug` | plus serial logs (EPD refresh times) |
| `S3_WIO_EPD_meshsyd_usb` | release, and the companion protocol over native USB as well as Bluetooth |

## Hardware

| Function | Pins |
|---|---|
| Wio-SX1262 (global SPI) | NSS 9, RESET 10, SCK 11, MOSI 12, MISO 13, DIO1 21, BUSY 47, RF_SW 14 (as RXEN). DIO2 RF switch, DIO3 TCXO 1.8 V (as MeshCore's Xiao S3 Wio) |
| E-paper (own bus, HSPI) | DIN 35, CLK 36, CS 37, DC 38, RST 39, BUSY 40 |
| Knob | A 44 (U0RXD), B 42, push 41 |
| Button | IO0 (BOOT) |
| LED | IO48 |
| Battery | IO4, 100k:100k divider (×2) |
| I2C header | SDA 1, SCL 2 (an RTC there is found at boot) |

## Building

Always with `tools/pio-s3wio` (a plain `pio run` of these envs stops with a message):

    tools/pio-s3wio run -e S3_WIO_EPD_meshsyd_usb -t upload --upload-port /dev/cu.usbmodem14101

The envs rebuild the Arduino framework libraries with light sleep (`custom_sdkconfig`: power management,
tickless idle, BLE modem sleep). PlatformIO keeps one copy of a package per directory, so in `~/.platformio`
that would replace the C6 pocket's libraries; the wrapper uses `~/.platformio-s3wio` (override with
`S3WIO_CORE_DIR`). The platform can't run that rebuild from inside MeshSyd (MeshCore is compiled straight from
the submodule), so the wrapper builds the libraries from a small generated project
(`tools/s3wio_libbuild.py`, from this variant's settings) the first time and whenever `custom_sdkconfig`
changes (~3 min with the downloads cached, 10-20 min from scratch), then runs pio as asked.

## Power

Measured on VBAT (bench supply, no USB): ~45 mA awake, ~12 mA dark, with short blips at each Bluetooth advert.

- CPU fixed at 80 MHz. Frequency switching (down to 40 MHz when idle) crashed: interrupt watchdog in the
  power manager's ISR hook.
- Bluetooth (Bluedroid) advertises every 1-2 s while no phone is connected (`MESHSYD_BLE_ADV_MS`).
- Automatic light sleep while "dark" (the screen-off timeout ran out: on e-paper the picture stays and keeps
  updating; with the timeout at Never it never sleeps). With the screen on, and while a USB host is connected,
  it stays awake.
- While dark the knob's pulse counter is off: its driver holds a power lock that blocks light sleep. The main
  loop runs every 100 ms (10 with a phone connected) and polls the knob (as a change of its A/B levels), its
  button and BOOT; the first input only wakes. No GPIO wake for them: `gpio_wakeup_enable()` makes the pin's
  interrupt level-triggered, and a held button fired it continuously (a reset on every press).
- The radio's DIO1 is checked by level after every pass (`RadioLibWrapper::pollIrqPin`, fork `a7d8c13f`): an
  edge while asleep is missed by the GPIO interrupt. A packet waits in the radio until the next pass.
- Battery: light sleep powers the ADC down and its first conversions after waking are garbage; the read warms it
  up (8 discarded conversions), takes a trimmed mean of 24 and smooths across reads.
- Debug builds print the power locks every minute (`S3EPD: power modes`); `pcnt`, `ui` and `usb_serial_jtag`
  held while dark mean no sleep.
- Left as is: the radio's boosted receive gain (~0.7 mA, ~2 dB sensitivity); the radio listens all the time
  (~5.5 mA of the 12).

## E-paper

- Driver: `EpdSSD1680.*`, MIT (GxEPD2, used by the bring-up sketches, is GPL-3.0). LVGL draws into a 1-bit
  frame buffer; a task on core 0 refreshes the panel, so the mesh loop never waits on BUSY.
- A refresh happens 120 ms after the last LVGL flush, only if the picture changed.
- Partial (~0.85 s): Waveshare's 2.9" V2 partial waveform (MIT-style, uploaded with 0x32) with RAM ping-pong,
  so only pixels that changed move and nothing flashes. The panel's own OTP partial waveform flashes the whole
  screen and takes ~2 s. Two settings: `EPD_PARTIAL_FRAMES` (main phase, 10 as Waveshare; longer gave no
  better blacks) and `EPD_HOLD_FRAMES` (the closing pulse that pushes unchanged pixels toward their state, 4;
  Waveshare's 1 let blacks fade with every partial, since the whole panel is scanned).
- Full (~1.3 s, flashes): the OTP waveform with 100 C written into the temperature register (the "fast full
  update"); `EPD_CLEAN_FULL` uses the sensor's temperature instead (~4 s at room temperature).
- When: a full refresh for every new screen and dialog (the request attaches to the next frame LVGL finishes,
  i.e. the new screen, not the one pending), after every 30 partials, and before going dark if ghosted.
- Dark (screen-off timeout): the picture stays, so the UI keeps following changes (clock, messages, noise);
  only the CPU slows down and the panel supply switches off between refreshes.
- Colours: the UI palette is dark, so pixels are inverted and thresholded (backgrounds paper, text ink).
  Colour-only meanings (noise green/amber/red, delivered) are lost for now: a mono theme is the next step.
- Fonts: `ui/fonts/eink/` (1-bit hinted DejaVu Sans + Font Awesome, `tools/mkfonts_eink.sh`), the same symbol
  names as `ui/fonts/`, so the UI code is unchanged. Heavier weights were tried (`w=` in `tools/ttf2lv1.c`):
  2 px stems are too heavy, half a pixel renders unevenly.
- Live values redraw less often than on the LCD boards (noise and RX labels 30 s, sparkline 60 s).
- Layout: the pocket view sizes itself from the screen: on a short screen (< 150 px) the rail's boxes are
  smaller, on a narrow one (< 310 px) the Home clock column gives the stats more room.

## Radio

The same settings as the C6 pocket's Wio-SX1262 (and MeshCore's Xiao S3 Wio): RF_SW as RXEN (LOW in TX),
DIO2 switches TX/RX. On the first board, sends at 17-22 dBm never left (the radio latched until a power
cycle; 2 dBm got out once) and the noise floor read ~16 dB high: a few ground connections were missing.

## Open


- Knob direction not checked (`ENC_REVERSE`).
- A mono theme; dialogs' dimmed backdrop thresholds oddly.
