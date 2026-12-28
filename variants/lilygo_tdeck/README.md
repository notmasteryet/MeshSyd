# MeshSyd on the LilyGo T-Deck / T-Deck Plus

ESP32-S3 (16 MB flash, 8 MB PSRAM), SX1262, 320x240 touch screen, keyboard, trackball. The view is the touch one
(`ui/touch/`) in landscape.

| Env | |
|---|---|
| `LilyGo_TDeck_meshsyd` | release |
| `LilyGo_TDeck_meshsyd_usb` | release, and the companion protocol over USB as well as Bluetooth |
| `LilyGo_TDeck_meshsyd_debug` | serial logs, and serial commands that drive the screen (`devtools.cpp`): not for daily use |

```bash
pio run -e LilyGo_TDeck_meshsyd_usb -t upload --upload-port <PORT>
```

If flashing fails: hold the trackball, press reset (left side), then flash.

## Controls

- **Keyboard:** types into the open field; in an open chat, typing starts a message. Enter sends, backspace deletes.
  Digits: hold sym (W E R = 1 2 3, S D F = 4 5 6, Z X C = 7 8 9, mic = 0). It is sym, not alt.
- **Trackball:** roll up / down = scroll, left / right = move the cursor in a text field. Press = back (on Home:
  screen off), hold = Home.
- Any key, roll or touch wakes the screen (and only wakes it).
- New messages blink the keyboard's backlight, for 10 minutes after the last one (Settings > Message light).

## Wi-Fi and MQTT

Settings > Wi-Fi: on/off, network, password. Used for MQTT and to set the clock (NTP); nothing listens on the network.
The password is kept unencrypted in the device's flash, like the node's key.

Settings > MQTT: the same as in the apps ([host/README.md](../../host/README.md)): read the feed, act as observer.

## GPS

Settings > GPS: on/off. The pin on Home: grey = searching, green = has a fix, none = off. It sets the clock, and answers telemetry requests with the position, only to contacts allowed
the location in the app's telemetry settings. Adverts never carry it. "Off" stops using it; the module itself has no
power switch.

## Coming from wadamesh

`partitions_16MB.csv` keeps wadamesh's data partition where it is, so flashing **without erasing** keeps the node's key,
contacts, channels, name and radio settings. Chats don't carry over. Back up the key first anyway. This only works when
wadamesh kept its data in flash, not on an SD card.

## Hardware

| Function | Pins |
|---|---|
| Peripheral power | 10 (high before anything else) |
| SPI (display, SX1262, SD) | SCK 40, MISO 38, MOSI 41 |
| SX1262 | NSS 9, RST 17, DIO1 45, BUSY 13. DIO2 RF switch, DIO3 TCXO 1.8 V |
| Display ST7789 | CS 12, DC 11, backlight 42 |
| I2C (touch GT911 0x5D / 0x14, keyboard 0x55) | SDA 18, SCL 8 |
| Trackball | up 3, down 15, left 1, right 2, press 0 |
| GPS (T-Deck Plus; Grove UART on the T-Deck) | from the module 44, to it 43; 38400 or 9600 baud |
| Battery | 4 (2:1 divider) |

Not used yet: speaker, microphone, SD card.

## Offline map and terrain (experimental)

Files in the top folder of an SD card (FAT32 or exFAT), up to 4 regions: `.msmap` (roads, water, places) and `.msdem`
(ground heights). A computer makes them; the tool downloads what it needs (Geofabrik's OpenStreetMap extracts,
Mapterhorn's terrain) and keeps the downloads for the next time:

    pip install osmium numpy pillow
    tools/mkmap.py oklahoma --out /Volumes/MAPS      # Oklahoma: 22 MB + 95 MB, a few minutes
    tools/mkmap.py --list new                        # find a region's name
    tools/mkmap.py OKC TUL --merge okmesh --out ...  # MeshMapper regions by code, here as one map

A MeshMapper region's boundary needs its GeoJSON export or an API key from its admin (`--help`); without either, a code means
100 km around that airport (`--radius`).

With maps on the card there is a Map tab (card put in later: Settings > Offline map looks again). Drag or roll the trackball to move, I / O or the buttons to zoom. Tap a contact's dot: its page, or
the terrain between you: the straight line, 60% of the first Fresnel zone (blue) and the ground, raised by the earth's
curve (4/3 radius). Set both antenna heights below. The tower button
shades the map by line of sight from you: how high an antenna there would have to be (tap the legend: your own height). Trees and buildings aren't in it. "You" is the position saved in the
node's settings, not the GPS fix. The desktop app: `MESHSYD_MAP=<folder> meshsyd-desktop ...`.
