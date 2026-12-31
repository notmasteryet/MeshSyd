# MeshCore changes to offer upstream

MeshSyd's changes to MeshCore live in two places:
- **Library patches**: the fork. Submodule `meshcore/` → `notmasteryet/MeshCore`, branch `meshsyd-patches`
  = upstream `main` at `a2921870` (2026-12-03) + a few commits (local clone `~/MC/meshcore-cyd`: `origin` =
  upstream `meshcore-dev/MeshCore`, `fork` = ours). Only fixes and radio support belong there.
  List: `git -C ~/MC/meshcore-cyd log --oneline origin/main..meshsyd-patches`
- **Companion firmware**: `companion/` in this repo, MeshSyd's copy of upstream `examples/companion_radio`.
  Its first commit (`67ed7a2`) is upstream's code unchanged, so `git diff 67ed7a2 -- companion` (or
  `git log 67ed7a2.. -- companion`) shows MeshSyd's changes; `companion/UPSTREAM_BASE` is the upstream commit
  it follows and `tools/sync_companion.py` merges later upstream changes into it (`--copy room`: the same for
  `room/`, the room server copy).
  UI-only events (login/status results, echoes, path updates, every received packet) are MeshSyd's own
  `ui/MeshSydEvents.h`, not MeshCore's `MeshEventListener`.

- **Room server firmware**: `room/`, MeshSyd's copy of upstream `examples/simple_room_server` (first commit
  `e41909e` unchanged; `room/UPSTREAM_BASE`), built by `tools/build_room.sh <board>_room_server [port]` with
  MeshCore's own board envs. Adds a `posts [since]` console command (serial only) that lists the stored posts,
  so the app shows a room plugged in over USB as a chat.

The old fork branch `meshsyd-core` (everything in the fork, to `aa66179e`) stays on GitHub for older MeshSyd
commits; the commit hashes in #3 refer to it.

Keep this file current: every fork commit and every `companion/` change worth offering goes in one of the
groups below (or "Keep local").

**TODO: file the upstream pull requests**: RadioLib #4 done: issue #1968 fixed upstream in `85ca30e` (2026-12-10), awaiting a release. Next (self-contained, with the data),
then MeshCore #2 (requested as issue #4081; PR when the format is agreed; + the LR1121 part of #4), #3 (UI API, split). #1 (clock): already upstream as PR #3741, just watch it
(maybe offer the `clock_trusted` set-time rule there).

## Proposed pull requests

### 1. Clock never moves backwards (bug fix; small, independent)
- Fork `3b996dd4`: `BaseChatMesh::bootstrapRTCfromContacts()` never rewinds the clock. Companion part in
  `companion/` (`clock_trusted`: until something authoritative sets the time, the app may still move a stale
  boot clock back).
- Why upstream: at boot the clock is set to the newest contact `lastmod` (our own clock when we last heard that
  contact) + 1, even when the clock already has a later, correct time (RTC chip, or ESP32/nRF52 keeping time
  across a reset). The node then stamps adverts/messages days back, and neighbours drop its adverts as replays
  (`BaseChatMesh.cpp` `onAdvertRecv`, `timestamp <= last_advert_timestamp`) until the clock catches up.
  (The fork commit message says "advert timestamp"; it is `lastmod`. Fix the wording if it is ever offered.)
- **Already proposed upstream (found 2026-12-11), so don't file our own:**
  - **https://github.com/meshcore-dev/MeshCore/pull/3741** (obook, 2026-10-31, base `dev`, open): the same
    two-line forward-only change (ThinkNode M5, v1.18.0: each reset put the clock ~8 h back). = our fork
    `3b996dd4`. Watched by `tools/watch_upstream.py`; once merged and in our base, drop `3b996dd4` from the fork.
  - #3631 (open; "Fix repeater login failure after companion reboot and enforce ACL login timestamp updates"):
    includes the same forward-only change (`latest >= now`) plus ACL login-timestamp changes. #3534 (open): ignore `lastmod` beyond build year + 4 (a misread
    RTC chip stamped contacts 2095; from issue #3050). #3061 (open): remove the bootstrap for the companion.
  - MarkRose on #3741 (2026-12-01): with forward-only, nothing pulls back a clock that is wrongly in the future,
    since `CMD_SET_DEVICE_TIME` refuses to go back. Our `clock_trusted` (companion/MyMesh.cpp, set-time
    handler: before a trusted set since boot, accept an earlier time > 2026-03-01) answers exactly that; possible
    comment on #3741 or a small companion PR. Not posted (needs the user's OK).

### 2. Radio frequency error (diagnostics)
- **Requested 2026-12-11: https://github.com/meshcore-dev/MeshCore/issues/4081** (feature request: proposed
  `mesh::Radio::getLastFreqError()`, `PUSH_CODE_LOG_RX_DATA_V2` `[code][snr×4][rssi][fei_hz i32][raw…]` gated by
  `app_target_ver` like `*_MSG_RECV_V3`, `INT32_MIN` = n/a, `last_fei` i32 appended to `STATS_TYPE_RADIO`; PR offered
  if the format is OK). Motivation: #3365 (W12/LR2021 without TCXO ~24 kHz off, found only with an SDR).
  Precedents: `*_MSG_RECV_V3` (new code by app version), `DEVICE_INFO` trailing `// v9+`/`// v10+` fields,
  PR #1075 (CMD_GET_STATS, firmware + protocol docs in one PR). Watched by `tools/watch_upstream.py`.
- Open: the sign convention (not stated in #4081); LR2021 FEI (W12's radio) unknown — any SX1262/LR1121 node can
  still measure a W12.
- Fork `d747677d`: `RadioLibWrapper::getLastFreqError()` (NAN by default), SX1262 via RadioLib
  `getFrequencyError()`, LR1121 via register `0x00F20484` (#4).
- A raw-RX event (every received packet while RSSI/SNR/FEI still describe it) is `MeshSydEvents::onRxPacket()`
  in `companion/`; upstream would want it as `MeshEventListener::onRxPacket()` alongside.
- Why upstream: shows crystal offset of the sender / last repeater; useful for diagnosing nodes that drift.
- Open: the SX1262 FEI register is undocumented; check other radios (SX127x, LR11x0).

### 3. On-device UI API for `companion_radio` (now in `companion/`)
For firmware with its own screen (MeshSyd CYD / pocket): the same operations the app does over the companion
protocol, callable from a UI task, plus listener events. Upstream's `ui-new` could use the same API.
Now MeshSyd's diff of `companion/` from `67ed7a2`; the events are `ui/MeshSydEvents.h`. Originally (fork
`meshsyd-core`):
- `8b1e9968`: listener onLoginResult / onStatusResult / onEchoHeard; `ui*()` helpers mirroring the
  app commands (reset/set path, add/remove contact and channel, advert, trace, login, status, CLI);
  `uiTrackNextTx()` echo counting via logTx/logRx.
- `2d37215b`: `onPathUpdated()` listener event (path learned from a returned path).
- `2299caf6`: `onEchoPacket()` listener event (which repeater re-sent our packet: path, SNR).
- `ceaa11d2` (part): `uiSendRequest()` (binary request without a pending_* tag; reply to
  `onUnhandledResponse()`), `uiSetRepeat()` / `uiRepeatEnabled()` / `uiRepeatAllowed()`, `ui_fwd_count`.
- `853fab4b`: `uiSetDefaultScope()` / `uiDefaultScope()` (region), as `CMD_SET_DEFAULT_FLOOD_SCOPE`.
- `0bf51eac`: `uiFwVersion()` / `uiFwBuildDate()` / `uiDeviceName()`.
- `5c2f1117`: `uiSetFavourite()` (contact flags bit 0).
- `4f5cd6ec`: `uiPathHashSize()`.
- `a857ec45`: `uiSetRadio()` / `uiSetTxPower()` / `uiMaxTxPower()` (as CMD_SET_RADIO_PARAMS /
  CMD_SET_RADIO_TX_POWER, repeat unchanged), `uiExportKey()` / `uiImportKey()` (as CMD_EXPORT/IMPORT_PRIVATE_KEY,
  reloads contacts), `selfPubKey()`.
- MeshSyd `companion/` (2026-12-10): `uiSetPathHashSize()` (as CMD_SET_PATH_HASH_MODE: 1..3 bytes per hop).
- MeshSyd `companion/` (2026-12-11): `uiTelemetryModes()` / `uiSetTelemetryModes()` (base / location / env, as
  CMD_SET_OTHER_PARAMS); `uiSetContactPerms()` (flags bits 1..3: base / location / environment, as the app's
  per-contact permissions for "contact flags" mode).
- The on-device key export/import obeys `ENABLE_PRIVATE_KEY_EXPORT/IMPORT` like the app commands (since the
  2026-12-09 review fixes; before, it ignored them).
- To do before a PR: probably split into (a) listener events, (b) ui*() command mirrors, (c) settings
  (radio, TX power, key, scope, repeat); a short doc of the API; check against current upstream `main`.

### 4. RadioLib: implement `LR11x0::getFrequencyError()` (RadioLib, not MeshCore)
- **FIXED upstream 2026-12-10:** jgromes implemented it in RadioLib master `85ca30e` and closed #1968 (tested with an
  LR1120). Not in a release yet (latest 8.0.0); MeshCore main/dev still pin 7.8.1. Watch: `tools/watch_upstream.py`
  (exit 0 once a release has it and MeshCore pins that release). Then drop `CustomLR1121::getFreqErrorHz()` from the fork.
- **Filed 2026-12-08: https://github.com/jgromes/RadioLib/issues/1968** (feature request with the register,
  proposed code for master and the validation data). RadioLib master removed the old stub in `05bd99b`
  (2026-11-01, pushed directly, no PR; in 8.0.0); on 8.x every `getFrequencyError()` returns `int32_t` Hz, not
  virtual. MeshCore main/dev still pin RadioLib 7.8.1 and read no FEI at all.
- The LR11xx LoRa FEI is at `0x00F20484` (20-bit two's complement, SX126x scaling); how it was found and the
  data: `docs/LR11XX_FEI.md`. In the fork (part of `d747677d`): `CustomLR1121::getFreqErrorHz()` +
  `CustomLR1121Wrapper::readFreqError()`, completing #2 for LR11xx boards (could go to MeshCore with #2).
- Before a PR: confirm with more senders and other BW/SF, ideally an LR1110/LR1120 too.
- Debug only, not on the branch: fork tag `meshsyd-fei-probe` (`4892dde9`, on top of `d747677d`), the
  `MESHSYD_FEI_PROBE` register dump (wrapper, `probeReadRegs`, packet hash print). Removed from
  `meshsyd-patches` 2026-12-08 (MeshSyd `53abaed`/`2803960` point to it; the tag keeps them buildable).

### 5. Room server: list the stored posts on the console (`room/`)
- `posts [since]`: one line per stored post, oldest first, `<post time> <author key, 8 hex> <text>`, then
  "  -> N posts". Serial only (like `get acl`). Lets a USB-connected app or script watch a room without being a
  member over the radio; upstream already has `room.post <text>` for the other direction.
- Small and self-contained; offer after #1-#3.

### 6. Radio IRQ level check for ESP32 light sleep (`RadioLibWrapper::pollIrqPin`)
- Fork `a7d8c13f` (2026-12-19): `RadioLibWrapper::pollIrqPin(int pin)` sets `STATE_INT_READY` when DIO1 is
  high. With automatic light sleep (ESP-IDF PM, tickless idle) the GPIO edge interrupt misses a DIO1 edge that
  comes while the CPU sleeps, and DIO1 then stays high until the IRQ is read: the packet (or TX done) would never
  be seen. The main loop calls it every pass (s3-wio-lora, `variants/s3_wio_epd/target.cpp`).
- Why upstream: any ESP32 board that wants light sleep with the radio listening needs it; upstream's
  `ESP32Board::sleep()` uses timer/ext wake around explicit sleeps instead.

## Keep local (MeshSyd-specific)
- Protocol additions (companion codes, stats types, console commands): `docs/PROTOCOL_EXTENSIONS.md`, checked by
  `tools/watch_upstream.py` (lines "EXT").
- `companion/` (from fork `ceaa11d2`): `MESHSYD_ANY_REPEAT_FREQ` — client repeat at any frequency (upstream limits it to its
  client-repeat list on purpose).
- `companion/`: room posts go to the UI as `MeshSydEvents::onRoomPost` with their author's key prefix (MeshCore's
  `MeshEventListener::onMessageRecv` has no place for it; the app protocol already sends it).
- `companion/`: power save near a repeater (`uiSetNearSave`, `NEAR_SAVE_*`): RX boosted gain off and TX power cut while a
  known repeater is heard with a big link margin (or always). CYD and T-Deck. `_prefs` keep the configured values; `applyRadioPower()`
  sets the radio. Experimental; could be offered upstream once tuned. `uiSetRxBoost`: the RX boost setting, from the UI.

## Not in the fork, but worth reporting upstream
- Public observer brokers (mqtt.oklahomamesh.org, analyzer-us) accept observer JWT logins but silently ignore
  SUBSCRIBE (no SUBACK): if read access is intended for observers, it doesn't work; if not, a SUBACK with
  0x80 would make it clear. (MeshCore-observer / broker side, not firmware.)
