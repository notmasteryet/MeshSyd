# MeshCore fork: changes to offer upstream

MeshSyd builds on a fork of MeshCore: submodule `meshcore/` → `notmasteryet/MeshCore`, branch `meshsyd-core`
(local clone `~/MC/meshcore-cyd`: `origin` = upstream `meshcore-dev/MeshCore`, `fork` = ours).
Base: upstream `main` at `a2921870` (2026-12-03).

List the fork's commits: `git -C ~/MC/meshcore-cyd log --oneline origin/main..meshsyd-core`

Keep this file current: every fork commit goes in one of the groups below (or "Keep local").

**TODO: file the upstream pull requests** (none filed yet): RadioLib #4 first (self-contained, with the data),
then MeshCore #1 (clock), #2 (+ the LR1121 part of #4), #3 (UI API, split).

## Proposed pull requests

### 1. Clock never moves backwards (bug fix; small, independent)
- `8b1e9968` (part): `BaseChatMesh::bootstrapRTCfromContacts()` never rewinds the clock; companion
  `clock_trusted`: until something authoritative sets the time, the app may still move a stale boot clock back.
- Why upstream: a node whose RTC is ahead (or a bad advert timestamp) could otherwise jump the clock back and
  reorder or reject messages.
- To do before a PR: split from the UI-hooks commit.

### 2. Radio frequency error + raw-RX listener (diagnostics)
- `2a245ca8`: `RadioLibWrapper::getLastFreqError()` (NAN by default), SX1262 via RadioLib `getFrequencyError()`;
  LR11x0 has no reading yet. `MeshEventListener::onRxPacket()` for every received packet, while RSSI/SNR/FEI
  still describe it.
- Why upstream: shows crystal offset of the sender / last repeater; useful for diagnosing nodes that drift.
- Open: the SX1262 FEI register is undocumented; check other radios (SX127x, LR11x0).

### 3. On-device UI API for `companion_radio`
For firmware with its own screen (MeshSyd CYD / pocket): the same operations the app does over the companion
protocol, callable from a UI task, plus listener events. Upstream's `ui-new` could use the same API.
- `8b1e9968`: `MyMesh::Listener` onLoginResult / onStatusResult / onEchoHeard; `ui*()` helpers mirroring the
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
- Open for upstream: the on-device key export/import ignores `ENABLE_PRIVATE_KEY_EXPORT/IMPORT` (the person at
  the device's own screen holds it); upstream may want the same flags, or a separate one, to apply.
- To do before a PR: probably split into (a) listener events, (b) ui*() command mirrors, (c) settings
  (radio, TX power, key, scope, repeat); a short doc of the API; check against current upstream `main`.

### 4. RadioLib: implement `LR11x0::getFrequencyError()` (RadioLib, not MeshCore)
- The LR11xx LoRa FEI is at `0x00F20484` (20-bit two's complement, SX126x scaling); how it was found and the
  data: `docs/LR11XX_FEI.md`. In the fork: `1dc19f63` `CustomLR1121::getFreqErrorHz()` +
  `CustomLR1121Wrapper::readFreqError()`, completing #2 for LR11xx boards (could go to MeshCore with #2).
- Before a PR: confirm with more senders and other BW/SF, ideally an LR1110/LR1120 too.
- Debug only, keep local: `aa66179e`, the `MESHSYD_FEI_PROBE` register dump (wrapper, `probeReadRegs`, packet hash print) and
  the `*_feiprobe` envs.

## Keep local (MeshSyd-specific)
- `ceaa11d2` (part): `MESHSYD_ANY_REPEAT_FREQ` — client repeat at any frequency (upstream limits it to its
  client-repeat list on purpose).

## Not in the fork, but worth reporting upstream
- Public observer brokers (mqtt.oklahomamesh.org, analyzer-us) accept observer JWT logins but silently ignore
  SUBSCRIBE (no SUBACK): if read access is intended for observers, it doesn't work; if not, a SUBACK with
  0x80 would make it clear. (MeshCore-observer / broker side, not firmware.)
