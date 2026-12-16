# MeshSyd apps: desktop, browser, Android, handhelds

`host/` is MeshSyd for computers, tablets and handhelds. The touch view (`ui/touch/` + `ui/core/`) is compiled
unchanged and talks to any MeshCore companion node with the companion protocol (the one the phone apps use),
over USB serial, Bluetooth or TCP. On USB, the node needs companion firmware with USB enabled, e.g.
`CYD_LR1121_meshsyd_usb` / `WS_C6_LCD147_meshsyd_usb`, or any stock MeshCore `companion_radio_usb` build.

| Part | |
|---|---|
| `companion/` | portable C++17 client: framing with resync, command queue, push events, automatic message sync, `DmSender` retry. No Arduino or OS dependencies |
| `compat/` | host versions of the headers the UI includes (`Arduino.h`, `SPIFFS.h` → files in `~/.meshsyd` or `$MESHSYD_HOME`, `MeshCore.h` types, `target.h`) and `MyMesh` as a bridge to the client: contacts and channels cached and kept fresh from pushes, sends wait for the node's answer, events delivered from the main loop |
| `app/` | the SDL2 app (`main_sdl.cpp`), shared by desktop, browser, Android and RG35XX |
| `mqtt/` | the MQTT feed and observer (TLS through Mbed TLS) |
| `platform/` | serial ports: POSIX (raw 8N1, DTR/RTS kept low), Linux usbdevfs CDC-ACM (RG35XX) |
| `web/`, `android/`, `rg35xx/` | the per-platform shells |
| `tools/fake_node.py` | a fake companion node (or repeater, room server) for tests without hardware |

## Command line and tests

```bash
cmake -S host -B host/build && cmake --build host/build
(cd host/build && ctest)                                # protocol tests (scripted fake node)
host/build/meshsyd-cli /dev/ttyUSB0 info                # node, radio, battery, noise floor, clock
host/build/meshsyd-cli 192.168.1.50:5000 info           # WiFi companion (TCP, same framing); any tool takes host:port
host/build/meshsyd-cli /dev/ttyUSB0 contacts
host/build/meshsyd-cli /dev/ttyUSB0 listen              # incoming DMs, channel messages, adverts
host/build/meshsyd-cli /dev/ttyUSB0 dm Alice "hello"    # MeshSyd retry policy (3 direct + 1 flood)
```

## Desktop (SDL2)

Needs SDL2 (`brew install sdl2` / `apt install libsdl2-dev`); LVGL 8.3.11 is fetched by CMake.

```bash
host/build/meshsyd-desktop /dev/ttyUSB0 [--scale N] [--size WxH]
#   mouse = touch · Space = BOOT click (screen off/on) · H = BOOT hold (Home) · Esc = back · closing the window quits
# no hardware? a fake node on a pseudo-terminal (or --tcp 5000 to serve TCP):
python3 host/tools/fake_node.py            # prints e.g. /dev/ttys004
host/build/meshsyd-desktop /dev/ttys004
# scripted (screenshots, UI smoke tests), no window:
host/build/meshsyd-desktop /dev/ttys004 --headless --script "wait 3000; shot home.bmp; tap 90 300; wait 800; shot chats.bmp; quit"
```

Script commands include `wait`, `tap`, `hold`, `drag`, `type`, `tkey`, `key`, `link <url>`, `shot` and `quit`.
`MESHSYD_TRACE_TOUCH=1` prints which LVGL object each press lands on.

## Browser

The same app compiled to WebAssembly with Emscripten, published at https://notmasteryet.github.io/MeshSyd/
(`.github/workflows/pages.yml`). It connects from Chrome or Edge on a computer (USB through Web Serial, or
Bluetooth), on Android (Bluetooth), or from Firefox (USB). It needs WebAssembly JSPI: Chrome/Edge 137+,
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

- `web/`: the page (connect screen) and `meshsyd.js`, the link: Web Serial, Web Bluetooth (Nordic UART,
  one GATT write per frame) and the `?ws=` WebSocket link, all carrying the serial framing.
- Saved data (history, prefs, node snapshots) is in the browser's IndexedDB; "Open the last node offline"
  browses it without a node.
- MQTT: `wss://` brokers only (an https page can't open plain `ws://` except to localhost, and no raw TCP). The
  connections run as JSPI tasks instead of threads (`mqtt/Coop.cpp`, each with its own C stack).
- The clipboard needs the browser's permission (asked once). The map opens in a new tab. No system notifications.

## Android

`android/`: the same app (SDL2 from the `third_party/SDL` submodule) as an APK. Connects to a node over USB OTG
(usb-serial-for-android: CH340 = CYD, Espressif USB = C6, CP210x), Bluetooth or TCP. Tested on a Fire HD 8
(12th gen, Fire OS 8); a one-off KitKat build (`-PmeshsydKitKat`) runs on a Galaxy Tab 4.

```bash
git submodule update --init host/third_party/SDL
cd host/android && ./gradlew assembleDebug        # needs JDK 17, Android SDK 34, NDK 26.3, CMake 3.22.1
adb install -r app/build/outputs/apk/debug/app-debug.apk
# plug the node into the tablet (OTG): Android offers to open MeshSyd and asks for USB permission.
# without a node: the fake node on the computer, through the adb cable
python3 host/tools/fake_node.py --tcp 5000 &  adb reverse tcp:5000 tcp:5000
adb shell am start -n com.meshsyd.app/.MeshSydActivity --es target 127.0.0.1:5000   # remembered
```

Only arm64 is built by default (`-PmeshsydAbis=arm64-v8a,armeabi-v7a,x86_64` for more; releases carry
arm64 and armv7). Back = Home screen. Logs: `adb logcat -s MeshSyd`. `meshcore://` contact and channel links
(and QR codes from the camera) open in the app. The map is an in-app web view (`MapActivity`) that offers to
open or add the node shown on the page.

## Anbernic RG35XX (muOS)

See [rg35xx/README.md](rg35xx/README.md): D-pad navigation and USB in userspace.

## What the apps add

- **MQTT** (Settings › MQTT), two sections, each with its own broker (presets or custom), IATA and login:
  - Read the feed: subscribes to `meshcore/<IATA>/+/packets` (MQTT 3.1.1) and shows channel messages our radio
    missed (dimmed, "via MQTT"), which observers heard our messages and DMs (route, SNR, signal), ACKs heard
    there, and how far a ping or trace got. Retained packets are ignored.
  - Act as observer: publishes what our radio hears to `meshcore/<IATA>/<node key>/packets`, logged in with the
    node's key (a token the node signs, as public brokers want) or a user and password.

  Same broker, IATA and user/password in both: one connection does both. A refused login stops retrying
  until the settings change. Config in `<home>/mqtt.conf` (mode 0600).
- **Repeater mode:** plug in a repeater, room server or sensor (their USB port is a text console, not the
  companion protocol) and the app finds out by itself (it echoes; then `ver`, `get role`). Tabs: Home (its stats
  every 5 s: battery, uptime, noise floor, last packet, airtime, packet counts, its clock), Repeater (Console,
  Neighbors, Advert flood / nearby only, Set its clock, Reboot) and Settings (radio, TX power, path hash size,
  region, repeat, name, admin and guest passwords, Restart, its clock). nRF52 boards (RAK, T114...) answer only
  with DTR up: the probe raises it when the first try gets nothing. Test: `fake_node.py --tcp 5000 --repeater`.
  A room server adds a Posts tab (its stored posts as a chat, posting as the room); it needs MeshSyd's room
  firmware (`room/`, adds a `posts` console command): `tools/build_room.sh RAK_4631_room_server /dev/cu.usbmodem...`.
  A sensor adds a Sensor tab (readings, with the firmware's `telemetry` command). Fakes: `--room`, `--sensor`.
- **Rooms from a companion:** a room server contact opens with Open room: it logs in (saved password, else a
  Join screen), the posts we missed arrive, and the chat shows each post's author (names from contacts, else
  from names heard in adverts).
- **Map** (Settings › Map): CoreScope centered on the node (GPS, else its advert) or on a contact; the URL is
  editable (`{lat}` `{lon}` `{zoom}` `{key}`, saved in `<home>/map.conf`).
- **Node memory** in Settings › About (CYD / pocket firmware with MeshSyd's stats extension).
