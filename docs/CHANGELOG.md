# Changelog

Newest first. The full history is in git: `git log v0.10.2..v0.11.0`.

## 0.11.0 (2027-01-01)

- T-Deck: new messages read aloud as they arrive (Settings > Notifications > Announce; off by default). Needs Wi-Fi and
  a Wyoming text-to-speech server (Piper) on your network: Settings > Speech.
- T-Deck: voice typing: hold the microphone key on a text input screen and talk. Needs Wi-Fi and a speech-to-text server
  (Wyoming, or whisper.cpp): Settings > Speech.
- T-Deck: voice commands: the microphone key on any other screen. "Read new", "chat with Alice" (or "view
  Public"), "reply Alice", "contact Alice", "Wi-Fi settings" (MQTT, time, radio...), "advertise".
- Fixed: a restart when another dialog opened right over the clock's.
- T-Deck: the screens' objects are in PSRAM, which leaves much more internal memory for Wi-Fi and Bluetooth.
- About: the lowest free memory has its unit.

## 0.10.2 (2026-12-31)

- Fixed: Contacts showed only 24 (favourites, then the last heard) and the route editor 16 repeaters; now all of them.
- Fixed, Android: backspace after a quick reply added to a begun message, or after moving the cursor, stopped too early.
- E-paper: short, faint dotted lines between the icon bar, the title and the content.

## 0.10.1 (2026-12-30)

- Settings > Notifications: a sound for new messages (T-Deck; on by default), and when the message
  light / LED stops blinking: 5, 10, 30 minutes after the last new message, or never.
- RX boost on/off (Settings > Radio; on the pocket, in Settings).
- T-Deck: power saving near a repeater, as on the CYD (Settings > Near repeater; off by default).
- Settings, in a new order: tools (Trace route, maps, Activity), screen, clock and notifications, connections
  (Bluetooth, GPS, Wi-Fi, MQTT), the node and its radio, About.
- The map tool is a package, `meshsyd-maps` (`tools/maps/`); documentation for the offline map: [OFFLINE_MAPS.md](OFFLINE_MAPS.md).

## 0.10.0 (2026-12-28)

- T-Deck, experimental: offline map from an SD card, the terrain between you and a node, a line-of-sight layer.
- A tool that makes the card's files from a state, a country, a MeshMapper region code or an outline.
- Quick replies: Ack, Ping, Pong and Test added; shown under the message field when there's no on-screen keyboard.
- Fixed: hop IDs typed into a trace showed only their first byte.
- Fixed: the screen could turn off again right after a touch or key.
- Fixed: the community map missed some contacts' names.

## 0.9.3 (2026-12-28)

- Messages sent on the device show in the app, and the app's on the device.
- GPS pin on Home: searching, or has a fix (T-Deck, and the app with a node that has a GPS).
- MQTT on the device retries a refused login every 10 minutes.

## 0.9.2 (2026-12-28)

- New boards: LilyGo T-Deck (Wi-Fi, MQTT feed and observer on the device; GPS sets the clock, the position goes only into
  telemetry) and s3-wio-lora (ESP32-S3, Wio-SX1262, 2.9" e-paper).
- How far a message got: relays, observers, a verdict. Retry and Resend for channel messages.
- Notes on contacts. The message light stops 10 minutes after the last new message.
- CYD: power saving near a repeater. Bluetooth on Android 4.4.

## 0.9.1 (2026-12-16)

- One icon per meaning.

## 0.9 (2026-12-16)

- Community map; contacts added from the map or the clipboard; packet IDs in Details.
- MQTT feed follows DMs like channel messages. CYD: much more free memory.

## 0.8 (2026-12-15)

- Repeaters, room servers and sensors managed over USB; room chats; sensor readings.
- Time zone and 12/24 hour clock. Read state synced between the radio and the app. RG35XX (muOS) build.

## 0.7 (2026-12-12)

- MeshSyd in the browser. Node pictures, QR scanning on Android, message archive, text size, telemetry for people.

## 0.6 and 0.5 (2026-12-10)

- MQTT observer, TLS and WebSocket brokers, path hash size, MIT license.
