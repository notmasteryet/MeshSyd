# MeshSyd: on-device UI for MeshCore companions

<img src="docs/icon.png" width="128" alt="MeshSyd icon">

MeshSyd is an LVGL 8.3 interface for MeshCore's companion radio firmware. It runs on two boards:

| Board | View | Envs |
|---|---|---|
| Modified CYD (ESP32-2432S028) + LR1121, 240×320 portrait, resistive touch | `ui/touch/` | `CYD_LR1121_meshsyd`, `_debug`, `_usb` |
| Waveshare ESP32-C6-LCD-1.47 + SX1262, 320×172 landscape, rotary encoder | `ui/pocket/UIPocket.cpp` | `WS_C6_LCD147_meshsyd`, `_debug`, `_usb` |

`_debug` adds serial logs; `_usb` also serves the companion protocol over USB (BLE stays on).
The rest of this guide covers the CYD in detail.

The CYD build targets a modified ESP32-2432S028 "Cheap Yellow Display" (classic ESP32, 4 MB flash, no PSRAM) with a
Semtech LR1121 LoRa radio. The screen is used in portrait at 240×320 with resistive XPT2046 touch.

It works on its own and alongside the official MeshCore phone apps over Bluetooth.

## Hardware

| Function | Pins |
|---|---|
| LR1121 (VSPI) | SCK 18, MISO 19, MOSI 23, NSS 32, RESET 25, IRQ/DIO9 35, BUSY 39. TCXO 3.0 V. RF switch DIO5/DIO6 |
| Display ST7789 240×320 (HSPI) | SCK 14, MOSI 13, MISO 12, CS 15, DC 2, backlight 27 |
| Touch XPT2046 (shares HSPI) | CS 33 |
| RGB LED (common anode, active LOW) | red 4, green 17, blue 16 |
| Battery sense | GPIO34, divider ×2.48 |
| Button | GPIO0 (BOOT) |
| I2C (optional RTC) | SDA 21, SCL 22. A DS3231 / PCF8563 / RV3028 is detected automatically |

### Bill of materials

| Part | Notes |
|---|---|
| ESP32-2432S028R "Cheap Yellow Display" | ESP32-D0WD-V3, 4 MB flash, 2.8" 240×320 ST7789, XPT2046 touch, CH340 USB. Modified: backlight moved from GPIO21 to GPIO27 to free GPIO21 for I2C |
| Semtech LR1121 module | 3.0 V TCXO, RF switch on DIO5/DIO6, wired to VSPI as above |
| Antenna for your band | e.g. 868 or 915 MHz. Don't transmit without one connected |
| 1-cell Li-ion / LiPo, 3.7 V | Battery sense through a 1.48 MΩ + 1 MΩ divider to GPIO34 |
| **DS3231 RTC module** (optional, recommended) | I2C address 0x68 on SDA 21 / SCL 22, 3.3 V. Keeps time with the power off, so the clock is right at boot without the phone. Modules with pull-ups need no extra parts. Backup power from a supercap (charged from 3.3 V, holds time for hours to days off power) or a coin cell (LIR2032 if the module charges it, otherwise CR2032) |
| Micro-USB **data** cable | |

With a DS3231 fitted, the serial log at boot shows:

```
I2C scan (SDA 21, SCL 22): 0x68
RTC 0x68: status 0x08 (OSF 0), temp 27.00 C
Clock at boot: 1795820357 (fallback 1772323200) trusted (RTC)
```

`OSF 0` means the oscillator has kept running. A DS3231 that has never been set, or has lost its
backup battery, shows `OSF 1` and the clock stays unconfirmed until the phone app sets it once.
Older DS1307 chips use the same address but aren't supported: they need 5 V and drift.

The pin map comes from the Meshtastic CYD port
(`notmasteryet/firmware`, `variants/esp32/cyd`). The board definition is in `variants/cyd_lr1121/`.

## Build

### 1. Install PlatformIO

Use either:

- **The command line:** `pip install -U platformio` (needs Python 3.8+). The tool is `pio`.
- **VS Code:** install the "PlatformIO IDE" extension.

The first build downloads the ESP32 toolchain and libraries (LVGL, LovyanGFX, RadioLib).
That takes a few minutes.

### 2. Get the source

```bash
git clone --recurse-submodules https://github.com/notmasteryet/meshsyd.git
cd meshsyd
# already cloned without submodules:  git submodule update --init
```

### 3. Build

```bash
pio run -e CYD_LR1121_meshsyd          # release
pio run -e CYD_LR1121_meshsyd_debug    # same, plus serial logs (heap, touch, every packet)
pio run -e CYD_LR1121_meshsyd_usb      # release + companion protocol over USB serial
pio run -e WS_C6_LCD147_meshsyd        # pocket (C6 + SX1262)
```

The firmware ends up at `.pio/build/<env>/firmware.bin` (about 1.7 MB of the 3 MB app partition).

## Flash

Connect the board **directly** to the computer with a **data** USB cable. Some cables only carry
power, and some USB hubs can't power the board while the radio transmits, which causes a reboot loop.

Find the serial port (the board's USB chip is a CH340):

| OS | Port looks like |
|---|---|
| macOS | `/dev/cu.usbserial-XXXX` (`ls /dev/cu.usbserial*`) |
| Linux | `/dev/ttyUSB0` |
| Windows | `COM3` etc. (Device Manager; install the CH340 driver if missing) |

### First install

The first install, or switching from Meshtastic or another layout, needs an erase:

```bash
pio pkg exec -p tool-esptoolpy -- esptool.py --port <PORT> erase_flash
pio run -e CYD_LR1121_meshsyd -t upload --upload-port <PORT>
```

The erase wipes everything. The device starts with a **new node identity**, so re-pair the phone app afterwards.

### Updates

Later updates keep contacts, channels, chat history and settings:

```bash
pio run -e CYD_LR1121_meshsyd -t upload --upload-port <PORT>
```

### Serial monitor

```bash
pio device monitor -p <PORT> -b 115200
```

### Optional: back up the old firmware first

```bash
pio pkg exec -p tool-esptoolpy -- esptool.py --port <PORT> read_flash 0 0x400000 backup-4MB.bin
# restore later with:
pio pkg exec -p tool-esptoolpy -- esptool.py --port <PORT> write_flash 0 backup-4MB.bin
```

## First run

1. The splash screen is followed by **Home**.
2. The Bluetooth PIN shows on Home until a phone connects. Pair the MeshCore app with it.
3. The app sets the region radio preset and the clock. With a DS3231 the time is stored there and
   is right on every boot. Without an RTC, the clock shows dimmed as *not confirmed* after a reboot
   and is taken from the mesh (three nodes that agree) until the phone sets it. Fine-tune it in
   **Settings › Clock**.
4. Set your **time zone** in Settings.

## Using it

- **Home:** clock, radio settings (frequency · bandwidth · SF · CR · TX power), unread messages, nodes heard in 24 h, last RX signal, Send advert.
- **Chats:**
  - Channels and direct messages. Sent messages show *heard N repeats* or *delivered ✓*.
  - **+** adds a channel: a name plus a 32-hex key, or an empty key to create a new private channel.
  - Tap a channel's name to see its key, share it by DM, or leave the channel.
- **Contacts:**
  - **+** adds a contact by public key (64 hex).
  - The tower icon shares your contact by advert, to nearby nodes or the whole mesh.
  - Tap a contact for Message, Ping (trace), Reset path, Edit path (pick repeaters or type hex IDs) and Delete.
  - Repeaters and rooms also get **Status** and **Console**: admin login, with the password saved per node and a Forget option.
- **Settings:** node name, radio (view only), Bluetooth, brightness, screen-off, message LED, clock, time zone.
- **BOOT button:** click turns the screen on/off. Hold for 1 s to go Home.
- **LED:** amber means a direct message, green a channel message. It repeats every 5 s while anything is unread.

Chat history (24 conversations, 48 messages), settings and saved admin passwords are kept in
SPIFFS. Saved passwords are stored in plain text.

## Troubleshooting

| Symptom | Cause / fix |
|---|---|
| Board not detected | Charge-only cable, or a hub in the way. Use a data cable, directly. |
| "Loading" flashing / reboot loop | Not enough power on USB (hub, weak port). Plug in directly. |
| Repeater login gets no reply | Wrong password, **or** the clock is behind: repeaters drop logins older than the last accepted one. Connect the phone app (it sets the clock), then retry. |
| Clock a few minutes off after a reflash | Without an RTC the clock stands still while flashing. Connect the phone app (until confirmed it can move the clock either way), or use **Settings › Clock**. Fitting a DS3231 fixes this for good. |
| Old time shown at boot | An RTC chip that was never set. Connect the phone app once; the time is written to the chip. |
| Touch dead after the screen sleeps | Fixed in this branch; update. |

## Development notes

- Layout: `ui/` = shared core (`core/`: data, history, mesh actions and events, one file per area;
  `UITask.h`, `meshsyd_ui.h`, `lv_conf.h`, fonts), the touch view (`touch/`: one file per group of screens, shared
  helpers in `touch/touch.h`), the pocket encoder view (`pocket/UIPocket.cpp`); `companion/` = the companion firmware;
  `variants/` = boards; `tools/mkfont.py` = fonts.
- `companion/` is MeshSyd's copy of upstream MeshCore's `examples/companion_radio`, with the on-device UI hooks
  (`ui*` helpers; extra UI events in `ui/MeshSydEvents.h`). Its first commit (`67ed7a2`) is upstream's code
  unchanged, so `git diff 67ed7a2 -- companion` shows MeshSyd's changes. `companion/UPSTREAM_BASE` is the
  upstream commit it follows; `python3 tools/sync_companion.py [ref]` merges upstream's later changes into it
  (`--check` first; conflicts are left as markers to resolve, like a rebase).
- MeshCore is the submodule `meshcore/`, branch `meshsyd-patches` of the fork: upstream plus a few library
  patches (clock never rewinds; radio frequency error, incl. the LR1121's). PlatformIO compiles it straight from
  the submodule (`src_dir = meshcore/src`), so it builds like an in-tree MeshCore variant. Bumping MeshCore:
  rebase the patches on the new release, update the submodule, run `tools/sync_companion.py`, and re-check
  `[arduino_base]`/`[esp32_base]` in `platformio.ini` against MeshCore's own. Changes worth offering upstream
  are tracked in `docs/UPSTREAM.md`.
- USB: the `*_meshsyd_usb` envs also serve the companion protocol over USB serial (BLE stays on), for a
  computer or Android app. They can't use `MESH_DEBUG` (logs share the port). On the CYD (CH340), open the
  port with DTR/RTS deasserted or the board resets on connect.
- Memory: classic ESP32 with no PSRAM. LVGL uses the heap (`LV_MEM_CUSTOM`). Bluetooth Classic RAM is
  released at boot. About 30–55 KB of heap stays free. LVGL is kept out of IRAM (it's full).
- LVGL asserts reboot with a log line instead of hanging.

## Fonts

The `fonts/*.c` files are generated with `tools/mkfont.py` (Python + Pillow + fontTools, a
stand-in for lv_font_conv):

```bash
python tools/mkfont.py <font.ttf> <size_px> <c_name> "<ranges>" <out.c>
# e.g. python tools/mkfont.py Inter-Regular.ttf 12 inter_12 "0x20-0x7E,0xA0-0xFF,0x400-0x45F" inter_12.c
```

Sources:

- [Inter](https://rsms.me/inter/) 4.1 by Rasmus Andersson, SIL Open Font License 1.1
- Font Awesome 5 Free (from LVGL's `scripts/built_in_font`), SIL Open Font License 1.1

## Host side (Linux, macOS): companion client over USB

`host/` is the start of MeshSyd for computers and Android. It talks to any MeshCore companion node over
USB serial using the companion protocol (the same one the phone app uses over Bluetooth). The node needs a
USB-enabled companion firmware, for example `CYD_LR1121_meshsyd_usb` / `WS_C6_LCD147_meshsyd_usb`.

```bash
cmake -S host -B host/build && cmake --build host/build
host/build/test_client                                  # protocol tests (scripted fake node)
host/build/meshsyd-cli /dev/ttyUSB0 info                # node, radio, battery, noise floor, clock
host/build/meshsyd-cli 192.168.1.50:5000 info           # WiFi companion (TCP, same framing); any tool takes host:port
host/build/meshsyd-cli /dev/ttyUSB0 contacts
host/build/meshsyd-cli /dev/ttyUSB0 listen              # incoming DMs, channel messages, adverts
host/build/meshsyd-cli /dev/ttyUSB0 dm Alice "hello"    # MeshSyd retry policy (3 direct + 1 flood)
```

- `host/companion/`: portable C++17 client (framing with resync, command queue, push events, automatic
  message sync, `DmSender` retry). No Arduino or OS dependencies.
- `host/platform/posix/`: serial port (raw 8N1, DTR/RTS kept low).

### Desktop app (SDL2)

`meshsyd-desktop` is the CYD touch UI (`ui/touch/` + `ui/core/`, compiled unchanged) in a
240x320 window, driving a node over USB. Needs SDL2 (`brew install sdl2` / `apt install libsdl2-dev`);
LVGL 8.3.11 is fetched by CMake.

```bash
host/build/meshsyd-desktop /dev/ttyUSB0 [--scale N]   # default 2
#   mouse = touch · Space = BOOT click (screen off/on) · H = BOOT hold (Home) · Esc = back (closes a dialog) · closing the window quits
# no hardware? a fake node on a pseudo-terminal:
python3 host/tools/fake_node.py            # prints e.g. /dev/ttys004   (--tcp 5000: serve TCP instead)
host/build/meshsyd-desktop /dev/ttys004
# scripted (screenshots, UI smoke tests), no window:
host/build/meshsyd-desktop /dev/ttys004 --headless --script "wait 3000; shot home.bmp; tap 90 300; wait 800; shot chats.bmp; quit"
```

- `host/compat/`: host versions of the headers the UI includes (`Arduino.h`, `SPIFFS.h` → files in
  `~/.meshsyd` or `$MESHSYD_HOME`, `MeshCore.h` types, `target.h`) and `MyMesh` as a bridge to the
  companion client: contacts/channels cached and kept fresh from pushes, sends wait for the node's
  answer, incoming events are delivered from the main loop.
- MQTT (Settings › MQTT), two sections, each with its own broker (presets or custom), IATA and login:
  - Read the feed: subscribes to `meshcore/<IATA>/+/packets` (plain MQTT 3.1.1) and shows channel messages our
    radio missed (dimmed, "via MQTT"), which observers saw our messages, and how far a ping or trace got.
  - Act as observer: publishes what our radio hears to `meshcore/<IATA>/<node key>/packets`, logged in with the
    node's key (a token the node signs, as public brokers want) or a user and password.
  Same broker, IATA and user/password in both: one connection does both. A refused login stops retrying
  until the settings change. Config in `<home>/mqtt.conf` (mode 0600).
- Repeater mode: plug in a repeater, room server or sensor (their USB port is a text console, not the companion
  protocol) and the app finds out by itself (it echoes; then `ver`, `get role`). Three tabs: Home (its stats
  every 5 s: battery, uptime, noise floor, last packet, airtime, packet counts, its clock), Repeater (Console,
  Neighbors, Advert flood / nearby only, Set its clock, Reboot) and Settings: its radio (frequency... apply after
  a reboot, which the app offers; TX power at once), path hash size, region, repeat on/off, its name, admin and guest passwords,
  Restart, and its clock (set it to this device's time). Its other settings: in the Console (`get`/`set ...`). nRF52 boards (RAK, T114...) answer only with DTR up: the probe raises it when
  the first try gets nothing. Test without one: `fake_node.py --tcp 5000 --repeater`.
  A room server adds a Posts tab: its stored posts as a chat (authors by key), new ones every 5 s, and posting
  as the room (`room.post`). Needs MeshSyd's room firmware (`room/`, adds a `posts` console command):
  `tools/build_room.sh RAK_4631_room_server /dev/cu.usbmodem...` (any `<board>_room_server` env of MeshCore).
  Fake one: `fake_node.py --tcp 5000 --repeater --room`.
- Rooms from a companion: a room server contact opens with Open room: it logs in (the saved password, else
  a Join screen; empty = an open room), the posts we missed arrive, and the chat shows each post's author. Names
  for keys come from contacts, else from a cache of names heard in adverts (app wide `meshsyd_names`; 192 on a
  device, `/meshsyd_names`). The fake companion's room (OKC Room) sends three posts on login, one by an
  unknown author whose advert comes a few seconds later.
- Not on the host yet: recently-heard list, Bluetooth settings (shown as off). The pocket (button) view is
  board-specific and not built here.
- `MESHSYD_TRACE_TOUCH=1` prints which LVGL object each press lands on.
- Next: e-ink view; Pi (fbdev/DRM) is low priority.

### Web (browser)

The same app compiled to WebAssembly with Emscripten, published at https://notmasteryet.github.io/MeshSyd/
(.github/workflows/pages.yml). It connects to a node from Chrome or Edge on a computer (USB through Web Serial,
or Bluetooth), on Android (Bluetooth), or from Firefox (USB). It needs WebAssembly JSPI: Chrome/Edge 137+,
Firefox 153+. Safari and iOS have no Web Serial or Web Bluetooth.

```bash
git clone https://github.com/emscripten-core/emsdk.git && emsdk/emsdk install latest && emsdk/emsdk activate latest
source emsdk/emsdk_env.sh
emcmake cmake -S host -B host/build-web -DCMAKE_BUILD_TYPE=Release
cmake --build host/build-web --target meshsyd-desktop -j8     # -> host/build-web/site/
python3 -m http.server 8080 -b 127.0.0.1 -d host/build-web/site
# open http://localhost:8080 (Web Serial/Bluetooth need localhost or HTTPS)
# no hardware: fake node + WebSocket bridge (pip install websockets), then open http://localhost:8080/?ws=localhost:8765
python3 host/tools/fake_node.py --tcp 5000 & python3 host/tools/ws_bridge.py --target 127.0.0.1:5000
```

- `host/web/`: the page (connect screen) and `meshsyd.js`, the link: Web Serial, Web Bluetooth (Nordic UART,
  one GATT write per frame, like the Android app) and the `?ws=` WebSocket link, all carrying the serial framing.
- Saved data (history, prefs, node snapshots) is in the browser's IndexedDB; "Open the last node offline"
  browses it without a node.
- MQTT feed and observer: `wss://` brokers only (the browser's WebSocket; an https page can't open plain
  `ws://` except to localhost, and no raw TCP). The connections run as JSPI tasks instead of threads
  (`host/mqtt/Coop.cpp`, each with its own C stack); the protocol code is the desktop's.
- Not in the browser yet: system notifications, the clipboard. Touch screens use the on-screen keyboard.

### Android

`host/android/`: the same app (SDL2 from the `host/third_party/SDL` submodule) as an APK. Connects to
a node over USB OTG (usb-serial-for-android: CH340 = CYD, Espressif USB = C6, CP210x) or TCP. Tested on a
Fire HD 8 (12th gen, Fire OS 8).

```bash
git submodule update --init host/third_party/SDL
cd host/android && ./gradlew assembleDebug        # needs JDK 17, Android SDK 34, NDK 26.3, CMake 3.22.1
adb install -r app/build/outputs/apk/debug/app-debug.apk
# plug the node into the tablet (OTG): Android offers to open MeshSyd and asks for USB permission.
# without a node: the fake node on the computer, through the adb cable
python3 host/tools/fake_node.py --tcp 5000 &  adb reverse tcp:5000 tcp:5000
adb shell am start -n com.meshsyd.app/.MeshSydActivity --es target 127.0.0.1:5000   # remembered
```

Only arm64 is built by default (`-PmeshsydAbis=arm64-v8a,armeabi-v7a,x86_64` for more). Back = Home screen.
Logs: `adb logcat -s MeshSyd`.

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
- Fonts: Inter and Font Awesome 5 Free, SIL Open Font License 1.1 (see "Fonts")
