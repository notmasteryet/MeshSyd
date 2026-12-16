# MeshSyd "pocket": Waveshare ESP32-C6-LCD-1.47 + SX1262

A Waveshare ESP32-C6-LCD-1.47 (ST7789 320×172, used in landscape) with an SX1262 LoRa radio and a rotary
encoder. The view is `ui/pocket/UIPocket.cpp`: the same screens as the touch view, laid out for a small wide
screen and a knob.

| Env | |
|---|---|
| `WS_C6_LCD147_meshsyd` | release |
| `WS_C6_LCD147_meshsyd_debug` | plus serial logs |
| `WS_C6_LCD147_meshsyd_usb` | release, and the companion protocol over native USB as well as Bluetooth (for the desktop, Android and RG35XX apps) |

## Hardware

| Function | Pins |
|---|---|
| SX1262 (SPI2, shared with the display) | SCK 7, MISO 5, MOSI 6, NSS 4, RESET 3, DIO1 18, BUSY 19, RXEN 2. DIO2 RF switch, DIO3 TCXO 1.8 V |
| Display ST7789 (SPI2) | CS 14, DC 15, RST 21, backlight 22 |
| Rotary encoder | A 20, B 23, push 1 |
| Button | GPIO9 (BOOT) |
| RGB LED (NeoPixel) | GPIO8 |
| Battery sense | GPIO0, 1 MΩ : 1 MΩ divider (×2.07 calibrated) |

The pin map comes from the Meshtastic port (`notmasteryet/firmware`, branch `esp32c6-lcd147`,
`variants/esp32c6/ws_lcd147`).

## Build and flash

PlatformIO setup and getting the source: see [docs/DEVELOPMENT.md](../../docs/DEVELOPMENT.md).

```bash
pio run -e WS_C6_LCD147_meshsyd -t upload --upload-port <PORT>
```

The C6 has native USB: the port is `/dev/cu.usbmodem…` on macOS, `/dev/ttyACM0` on Linux. A first install, or
switching from another firmware, needs an erase (`esptool.py --port <PORT> erase_flash`), which gives the node a
new identity.

## Controls

- **Knob:** turn to move the focus, press to select, hold for the focused item's other action (marked on screen).
- **BOOT:** click = back (on Home: screen off; when dark: wake), hold = Home.
- Bluetooth PIN: shown on Home until a phone connects (and in Settings); a new random one at every boot
  unless a PIN was set from the app.
- Bluetooth from Android 4.4 (20-byte packets) works through MeshSyd's stream mode (`MESHSYD_BLE_STREAM`,
  `companion/MeshSydBleStream.h`); slow (about 300 bytes/s), fine for messages.
