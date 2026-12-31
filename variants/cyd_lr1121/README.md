# MeshSyd on the CYD + LR1121

A modified ESP32-2432S028 "Cheap Yellow Display" (classic ESP32, 4 MB flash, no PSRAM) with a Semtech LR1121
LoRa radio. The screen is used in portrait at 240×320 with resistive XPT2046 touch; the view is `ui/touch/`.

| Env | |
|---|---|
| `CYD_LR1121_meshsyd` | release |
| `CYD_LR1121_meshsyd_debug` | plus serial logs (heap, touch, every packet) |
| `CYD_LR1121_meshsyd_usb` | release, and the companion protocol over USB serial as well as Bluetooth |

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

The pin map comes from the Meshtastic CYD port (`notmasteryet/firmware`, `variants/esp32/cyd`).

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

## Build and flash

PlatformIO setup and getting the source: see [docs/DEVELOPMENT.md](../../docs/DEVELOPMENT.md).

```bash
pio run -e CYD_LR1121_meshsyd
```

The firmware ends up at `.pio/build/<env>/firmware.bin` (about 1.3 MB of the 3 MB app partition).

Connect the board **directly** to the computer with a **data** USB cable. Some cables only carry
power, and some USB hubs can't power the board while the radio transmits, which causes a reboot loop.
The board's USB chip is a CH340:

| OS | Port looks like |
|---|---|
| macOS | `/dev/cu.usbserial-XXXX` (`ls /dev/cu.usbserial*`) |
| Linux | `/dev/ttyUSB0` |
| Windows | `COM3` etc. (Device Manager; install the CH340 driver if missing) |

**First install**, or switching from Meshtastic or another layout, needs an erase. It wipes everything: the
device starts with a **new node identity**, so re-pair the phone app afterwards.

```bash
pio pkg exec -p tool-esptoolpy -- esptool.py --port <PORT> erase_flash
pio run -e CYD_LR1121_meshsyd -t upload --upload-port <PORT>
```

**Updates** keep contacts, channels, chat history and settings:

```bash
pio run -e CYD_LR1121_meshsyd -t upload --upload-port <PORT>
pio device monitor -p <PORT> -b 115200        # serial monitor
```

Back up the old firmware first, if you like:

```bash
pio pkg exec -p tool-esptoolpy -- esptool.py --port <PORT> read_flash 0 0x400000 backup-4MB.bin
# restore later with:
pio pkg exec -p tool-esptoolpy -- esptool.py --port <PORT> write_flash 0 backup-4MB.bin
```

## First run

1. The splash screen is followed by **Home**.
2. The Bluetooth PIN shows on Home until a phone connects (and in Settings). Unless a PIN was set from the app,
   it's a new random one at every boot. Pair the MeshCore app, or the MeshSyd app, with it. After updating
   from 0.8 or older, forget the device in the phone's Bluetooth settings and pair again: the Bluetooth stack
   changed (NimBLE) and old pairings don't carry over.
3. The app sets the region radio preset and the clock. With a DS3231 the time is stored there and
   is right on every boot. Without an RTC, the clock shows dimmed as *not confirmed* after a reboot
   and is taken from the mesh (three nodes that agree) until the phone sets it. Fine-tune it in
   **Settings › Clock**, with the time zone.

## On the device

- **BOOT button:** click turns the screen on/off. Hold for 1 s to go Home.
- **LED:** amber means a direct message, green a channel message. It repeats every 5 s while anything is unread, until 10 minutes after the last new message (Settings > Notifications: 5, 10, 30 min or never).
- Chat history, settings and saved admin passwords are kept in SPIFFS. Saved passwords are stored in plain text.

## Memory

Classic ESP32 without PSRAM: about 110 KB of heap is free with the screen on (Settings › About shows it). What
makes room: NimBLE instead of Bluedroid, the offline message queue in a SPIFFS file (`MESHSYD_OQ_FILE`), 100
contacts, Bluetooth Classic RAM released at boot, and the screen's widgets released while the display is off.
LVGL uses the heap (`LV_MEM_CUSTOM`) and stays out of IRAM (it's full). A channel with more messages than fit
shows the recent ones, with "Older messages hidden: low memory".

## Troubleshooting

| Symptom | Cause / fix |
|---|---|
| Board not detected | Charge-only cable, or a hub in the way. Use a data cable, directly. |
| "Loading" flashing / reboot loop | Not enough power on USB (hub, weak port). Plug in directly. |
| Phone won't connect after an update | Old pairing (0.8 and older used another Bluetooth stack): forget the device and pair again. |
| Repeater login gets no reply | Wrong password, **or** the clock is behind: repeaters drop logins older than the last accepted one. Connect the phone app (it sets the clock), then retry. |
| Clock a few minutes off after a reflash | Without an RTC the clock stands still while flashing. Connect the phone app (until confirmed it can move the clock either way), or use **Settings › Clock**. Fitting a DS3231 fixes this for good. |
| Old time shown at boot | An RTC chip that was never set. Connect the phone app once; the time is written to the chip. |
| USB app resets the board on connect | The `_usb` env over the CH340: open the port with DTR/RTS deasserted (the MeshSyd apps do). |
