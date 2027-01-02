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
- New messages play a sound (direct: two notes, channel: one) and blink the keyboard's backlight. Settings >
  Notifications: each on/off, and when the blinking stops: 5, 10 (default), 30 minutes after the last new message, or never.
- **Announce** (Settings > Notifications, off by default): each new message is spoken as it arrives, after its sound: who,
  which channel, the text. Needs Wi-Fi and a [Wyoming](https://github.com/rhasspy/wyoming) text-to-speech server such as
  Piper: Settings > Speech has its name or address (and the port if not 10200), on/off and a test. The server picks the voice. Same rules as the sound: not
  for muted chats or the chat on the screen; opening a chat stops the reading. Without Wi-Fi or the server, messages come
  as usual, just not spoken.
  The text, direct messages too, goes to that server **unencrypted** (Wyoming has no encryption or login): use one on your
  own network.
- **Voice typing:** on a text input screen, hold the microphone key and talk, or tap it to start and tap again to stop
  (up to 10 s). The text goes into the field at the cursor; nothing is sent by itself. Not for passwords, keys, hop IDs and
  numbers. Needs Wi-Fi and a speech-to-text server, Settings > Speech > Typing: a Wyoming one (port 10300 if not given), or
  whisper.cpp's own server as `http://name:8080`. Empty = on the reading server. The recording goes there unencrypted, and
  the server may keep it. The keyboard's firmware must be from June 2025 or later (raw mode), else the key does nothing.
- **Voice commands:** the same key on any other screen (not while the screen is dark):
  - "read new": the unread messages aloud, oldest first, up to 8. They stay unread.
  - "view Public", "chat with Alice": opens the chat. "reply Alice", or "reply" for the last message: opens the reply box.
  - "contact Alice"; "Wi-Fi settings" (MQTT, time, radio, notification, speech, region, node); "home", "contacts", "map".
  - "advertise": sends an advert to nearby nodes at once. "flood advertisement" asks first.

## Radio and power

- Settings > Near repeater: Off (default), Auto or Always. Saving = RX boost off and 10 dB less TX power. Auto does it
  while a repeater in your contacts is heard strongly, and goes back to full power when it isn't.
- Settings > Radio > RX boost: the receiver's boosted gain. On (default) hears a little better, off uses less power.

## Wi-Fi and MQTT

Settings > Wi-Fi: on/off, network, password. Used for MQTT, speech and to set the clock (NTP); nothing listens on the network.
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
| Speaker (MAX98357A, I2S) | BCK 7, WS 5, DOUT 6 |
| Microphone (ES7210 at I2C 0x40, I2S) | MCLK 48, BCK 47, WS 21, DIN 14 |
| Battery | 4 (2:1 divider) |

## Offline map and terrain (experimental)

With map files on the SD card there is a Map tab: roads, water, places and your contacts, the terrain between you and a
node, and what is in line of sight from you. No network needed. Making the files and using the map:
[docs/OFFLINE_MAPS.md](../../docs/OFFLINE_MAPS.md).
