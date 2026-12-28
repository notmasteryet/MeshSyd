# MeshSyd: a touch UI for MeshCore

<img src="docs/icon.png" width="128" alt="MeshSyd icon">

MeshSyd is a full user interface for [MeshCore](https://github.com/meshcore-dev/MeshCore) LoRa mesh
radios: chats, channels, contacts, repeaters and the mesh around you, on the radio's own screen, or on a computer,
tablet, browser or handheld connected to any MeshCore companion node. One UI (LVGL 8.3) runs everywhere, so it
looks and works the same on a 2.8" touch board and on a tablet.

**[Try it in the browser](https://notmasteryet.github.io/MeshSyd/)** (Chrome or Edge, a node on USB or Bluetooth)
· [Android and RG35XX downloads](https://github.com/notmasteryet/MeshSyd/releases)

## Use cases

- **A radio without a phone.** Put MeshSyd on a board with a screen (the CYD or the C6 "pocket") and it's a
  standalone messenger: read and send direct and channel messages, manage contacts, send adverts, see who's
  around. The phone apps still connect over Bluetooth when you want them.
- **A big screen for any MeshCore node.** Plug a companion node into a computer, Android tablet (old Fire tablets
  included) or an Anbernic handheld, or reach it over Bluetooth or WiFi (TCP). Stock MeshCore companion
  firmware works; no special build needed beyond USB being enabled.
- **No install.** Open https://notmasteryet.github.io/MeshSyd/ in Chrome or Edge and connect to a node over USB
  or Bluetooth.
- **Running the network.** Plug in a repeater, room server or sensor and manage it directly over its USB
  console: status, neighbours, radio, region, passwords, clock, reboot. Or log in over the mesh to the ones on
  the hill: Status, Console, Neighbors, telemetry.
- **Seeing the mesh.** Trace routes and pings with every hop; who heard your message and how well; packet IDs
  to look messages up in analyzers. With an MQTT feed (the apps): channel messages your radio missed, which
  observers heard your messages and DMs, ACKs heard elsewhere, and your node as an observer. A community map
  (CoreScope) centered on you or a contact, with one tap from a node on the map to your contact.
- **Offline map (T-Deck, experimental).** Roads and places from an SD card, the terrain between you and a node, and a
  line-of-sight layer: [docs/OFFLINE_MAPS.md](docs/OFFLINE_MAPS.md).
- **Room servers and sensors.** Rooms open as chats with each post's author; sensors show their readings
  and settings.

## Where it runs

| | Connects to the node | Details |
|---|---|---|
| CYD (ESP32-2432S028) + LR1121, 2.8" touch | is the node | [variants/cyd_lr1121](variants/cyd_lr1121/README.md) |
| Waveshare ESP32-C6-LCD-1.47 + SX1262, knob | is the node | [variants/ws_c6_lcd147](variants/ws_c6_lcd147/README.md) |
| s3-wio-lora: ESP32-S3 + Wio-SX1262 + 2.9" e-paper | is the node | [variants/s3_wio_epd](variants/s3_wio_epd/README.md) |
| LilyGo T-Deck / T-Deck Plus (keyboard, trackball, touch), Wi-Fi with MQTT | is the node | [variants/lilygo_tdeck](variants/lilygo_tdeck/README.md) |
| Android 7+ (and a KitKat build) | USB OTG, Bluetooth, TCP | [host/README.md](host/README.md#android) |
| Desktop: macOS, Linux | USB, TCP | [host/README.md](host/README.md#desktop-sdl2) |
| Browser: Chrome, Edge, Firefox | USB (Web Serial), Bluetooth | [host/README.md](host/README.md#browser) |
| Anbernic RG35XX (muOS) | USB | [host/rg35xx/README.md](host/rg35xx/README.md) |

## Get it

- **Android APK and RG35XX package:** [Releases](https://github.com/notmasteryet/MeshSyd/releases).
- **Browser:** https://notmasteryet.github.io/MeshSyd/
- **Firmware** for the CYD, the pocket and the T-Deck: build and flash with PlatformIO, see the board's page above.

## A quick tour

- **Home:** clock, radio settings, unread messages, nodes heard, last signal, noise floor, battery, Send advert.
- **Chats:** channels and direct messages. Sent messages show *heard N repeats* or *delivered ✓*; hold one for
  Details (route, signal, packet ID, who heard it). Add a channel by name and key, or share yours as a QR code.
- **Contacts:** add one by QR code, link, pasted key, or from the map. A contact opens with Message, Ping,
  Map, paths (reset or pick repeaters), Status and Console for repeaters, Open room for rooms, Sensor for sensors.
- **Settings:** node name and picture, radio, region, GPS, clock and time zone, screen, keyboard, text size,
  MQTT, map, trace route, activity log, keys, About.

## Works with MeshCore

MeshSyd speaks MeshCore's companion protocol and works with stock MeshCore nodes and apps. A few extras
(unread sync between the app and a MeshSyd radio, node memory stats, room post history) are MeshSyd
additions, ignored by stock firmware and listed in [docs/PROTOCOL_EXTENSIONS.md](docs/PROTOCOL_EXTENSIONS.md);
they're replaced by upstream equivalents when MeshCore adds them.

## Documentation

- [docs/DEVELOPMENT.md](docs/DEVELOPMENT.md): source layout, build tools, following upstream, fonts
- [host/README.md](host/README.md): the apps (desktop, browser, Android), MQTT, repeater mode, tests
- [variants/cyd_lr1121/README.md](variants/cyd_lr1121/README.md), [variants/ws_c6_lcd147/README.md](variants/ws_c6_lcd147/README.md): boards, wiring, flashing, troubleshooting
- [variants/lilygo_tdeck/README.md](variants/lilygo_tdeck/README.md): the T-Deck: controls, Wi-Fi, MQTT, GPS
- [docs/OFFLINE_MAPS.md](docs/OFFLINE_MAPS.md): the offline map, and the tool that makes its files
- [docs/CHANGELOG.md](docs/CHANGELOG.md): what changed in each version
- [docs/UPSTREAM.md](docs/UPSTREAM.md): changes offered to MeshCore

## License

MeshSyd is released under the [MIT License](LICENSE). `companion/` is derived from MeshCore's companion firmware
(MIT, Scott Powell / rippleradios.com).

Built with, each under its own license:
- [MeshCore](https://github.com/meshcore-dev/MeshCore) (submodule `meshcore/`): MIT
- [LVGL](https://lvgl.io) 8.3: MIT
- [RadioLib](https://github.com/jgromes/RadioLib) and the other firmware libraries pulled by PlatformIO: MIT and similar
- Arduino core for ESP32 (firmware builds): LGPL-2.1
- [SDL2](https://libsdl.org) (desktop/Android): zlib
- [Mbed TLS](https://github.com/Mbed-TLS/mbedtls) 3.6 (MQTT feed over TLS, desktop/Android): Apache-2.0
- [SdFat](https://github.com/greiman/SdFat) (T-Deck, SD card): MIT
- Offline map data: © OpenStreetMap contributors, ODbL; terrain from [Mapterhorn](https://mapterhorn.com/attribution)
- Fonts: Inter and Font Awesome 5 Free, SIL Open Font License 1.1 (see [docs/DEVELOPMENT.md](docs/DEVELOPMENT.md#fonts))
