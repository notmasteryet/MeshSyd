# MeshSyd protocol extensions

Everything MeshSyd adds to MeshCore's protocols (companion app protocol, console/CLI commands), in one place.
The rule: **if MeshCore gains something that does the same job, switch to it and retire ours.**
`tools/watch_upstream.py` checks MeshCore `main` and `dev` for each entry below (code collisions, look-alike
features) and searches MeshCore issues and PRs; when it reports something, review it here.

Each extension degrades quietly against stock firmware: the app sends it, stock firmware refuses or ignores it,
and the feature is just absent.

## Companion protocol (app <-> node)

| Code | Name | Frame | Since | Where |
|---|---|---|---|---|
| cmd `0xC0` | `CMD_MESHSYD_READ` | `[0xC0, kind, id[6]]` kind 0 = contact (id = pubkey prefix), 1 = channel (id = `[idx, 0…]`). Answer: OK | 0.8 | `companion/MyMesh.cpp`, `host/companion/Client.cpp` `markRead` |
| push `0xC1` | `PUSH_CODE_MESHSYD_READ` | `[0xC1, kind, id[6]]`, same layout. Sent only to an app whose `APP_START` name starts with `meshsyd`, only once the offline queue is empty; voided if a new unread message arrives first | 0.8 | `companion/MyMesh.cpp` `flushReads`, `Client::onPush` |
| cmd `0xC2` | `MESHSYD_CMD_BLE_STREAM` | Bluetooth only: the app writes `[0xC2, 0x01]`, the node answers `[0xC2, 0x01]`; from then on, for that connection, both directions carry the USB serial stream (`<`/`>` len16 frame ...) in pieces of up to 20 bytes, for a central that can't raise the MTU (Android 4.4). Stock firmware answers "unsupported command" and the app says Bluetooth needs Android 5 | 0.9.2 | `companion/MeshSydBleStream.h` (pocket: `MESHSYD_BLE_STREAM`), `BleLink.java` |
| push `0xC3` | `PUSH_CODE_MESHSYD_SENT` | `[0xC3, kind, id[6], ts u32 LE, text…]` kind 0 = contact (id = pubkey prefix), 1 = channel (id = `[idx, 0…]`); ts = the message's timestamp (in the packet). The device's own screen sent a text message; the app adds it to its history as sent. Only to an app whose `APP_START` name starts with `meshsyd`; up to 4 wait on the node for one. The other way needs no code: the node tells its screen about `CMD_SEND_TXT_MSG` / `CMD_SEND_CHANNEL_TXT_MSG` it sends for the app | 0.9.3 | `companion/MyMesh.cpp` `uiNoteSent` / `flushSent`, `Client::onPush` → `UITask::onDeviceSent` |
| stats type `0x80` | `STATS_TYPE_MESHSYD_MEM` | `CMD_GET_STATS [56, 0x80]` -> `RESP_CODE_STATS [24, 0x80, free u32, lowest u32, largest block u32]` (LE) | after 0.8 | `companion/MyMesh.cpp`, `Client::getMemStats`, About "Node memory" |

Conventions used by the above:
- **App identification:** MeshSyd pushes only go to an app whose `APP_START` app name starts with `meshsyd`
  (the host apps send `meshsyd`); other apps never get a code they don't know.
- **Code ranges:** commands at `0xC0+`, pushes right after; upstream uses commands up to ~`0x3F` and pushes
  `0x80`–`0x90`. Stats sub-types from `0x80` (upstream 0–2).

Upstream equivalents to watch for:
- Read sync: any "mark read", "unread", "seen" command or push in the companion protocol.
- Memory: any stats type or device-info field with heap / free memory.
- Sent sync: any push that tells the app about messages the node (or another app) sent.
- BLE stream mode: any fragmentation / reassembly of companion frames over BLE, or a small-MTU fallback.

## Console / CLI commands (USB text console of a repeater, room server or sensor)

| Command | Reply | Firmware | Used by |
|---|---|---|---|
| `posts [since]` (room server) | one line per stored post, oldest first: `<time> <author 8 hex> <text>`, then `  -> N posts`. Serial only | MeshSyd's `room/` (offered upstream: `docs/UPSTREAM.md` #5) | Repeater mode Posts tab |
| `telemetry` (sensor) | `> <Cayenne LPP hex, lowercase>` | not in stock firmware; a convention for sensor firmware that wants readings over USB (e.g. the loop sensor) | Sensor screen, USB |

Upstream equivalents to watch for: a console command listing room posts; a console command printing telemetry
(e.g. in `CommonCLI` or `simple_sensor`).

## Not protocol, but MeshSyd-only firmware behaviour
- `MESHSYD_ANY_REPEAT_FREQ`, room posts' author to the UI: see `docs/UPSTREAM.md`, "Keep local".
- CYD build: Bluetooth on NimBLE (`companion/NimBLESerialInterface`), the offline queue in a flash file
  (`MESHSYD_OQ_FILE`). Same protocol on the wire; listed so an upstream NimBLE port can replace ours.

## Retired
(none yet)
