# MeshCore changes to offer upstream

MeshSyd's changes to MeshCore live in two places:
- **Library patches**: the fork. Submodule `meshcore/` → `notmasteryet/MeshCore`, branch `meshsyd-patches`
  = upstream `main` at `a2921870` (2026-12-03) + a few commits (local clone `~/MC/meshcore-cyd`: `origin` =
  upstream `meshcore-dev/MeshCore`, `fork` = ours). Only fixes and radio support belong there.
  List: `git -C ~/MC/meshcore-cyd log --oneline origin/main..meshsyd-patches`
- **Companion firmware**: `companion/` in this repo, MeshSyd's copy of upstream `examples/companion_radio`.
  Its first commit (`67ed7a2`) is upstream's code unchanged, so `git diff 67ed7a2 -- companion` (or
  `git log 67ed7a2.. -- companion`) shows MeshSyd's changes; `companion/UPSTREAM_BASE` is the upstream commit
  it follows and `tools/sync_companion.py` merges later upstream changes into it.
  UI-only events (login/status results, echoes, path updates, every received packet) are MeshSyd's own
  `ui/MeshSydEvents.h`, not MeshCore's `MeshEventListener`.

The old fork branch `meshsyd-core` (everything in the fork, to `aa66179e`) stays on GitHub for older MeshSyd
commits; the commit hashes in #3 refer to it.

Keep this file current: every fork commit and every `companion/` change worth offering goes in one of the
groups below (or "Keep local").

**TODO: file the upstream pull requests**: RadioLib #4 filed as issue #1968 (2026-12-08); a PR if asked. Next (self-contained, with the data),
then MeshCore #1 (clock), #2 (+ the LR1121 part of #4), #3 (UI API, split).

## Proposed pull requests

### 1. Clock never moves backwards (bug fix; small, independent)
- Fork `3b996dd4`: `BaseChatMesh::bootstrapRTCfromContacts()` never rewinds the clock. Companion part in
  `companion/` (`clock_trusted`: until something authoritative sets the time, the app may still move a stale
  boot clock back).
- Why upstream: a node whose RTC is ahead (or a bad advert timestamp) could otherwise jump the clock back and
  reorder or reject messages.

### 2. Radio frequency error (diagnostics)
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
- The on-device key export/import obeys `ENABLE_PRIVATE_KEY_EXPORT/IMPORT` like the app commands (since the
  2026-12-09 review fixes; before, it ignored them).
- To do before a PR: probably split into (a) listener events, (b) ui*() command mirrors, (c) settings
  (radio, TX power, key, scope, repeat); a short doc of the API; check against current upstream `main`.

### 4. RadioLib: implement `LR11x0::getFrequencyError()` (RadioLib, not MeshCore)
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

## Keep local (MeshSyd-specific)
- `companion/` (from fork `ceaa11d2`): `MESHSYD_ANY_REPEAT_FREQ` — client repeat at any frequency (upstream limits it to its
  client-repeat list on purpose).

## Not in the fork, but worth reporting upstream
- Public observer brokers (mqtt.oklahomamesh.org, analyzer-us) accept observer JWT logins but silently ignore
  SUBSCRIBE (no SUBACK): if read access is intended for observers, it doesn't work; if not, a SUBACK with
  0x80 would make it clear. (MeshCore-observer / broker side, not firmware.)
