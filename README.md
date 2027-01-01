[![Platform: ESP32-C5](https://img.shields.io/badge/Platform-ESP32--C5-blue)](https://www.espressif.com/en/products/socs/esp32-c5)

# H.O.R.N.E.T.-WarDriver

**H**ub-**O**perated **R**adio **N**etwork **E**xploration **T**ool

> **Based on [W.A.S.P. by stokemctoke](https://github.com/stokemctoke/ESP32-C5_CYD_WASP_Wardriving).** The idea of a Nest with
> scanners around it and much of the code come from there. This is a separate project with a different concept,
> so please do not report its problems over there. It has no issue tracker at the moment.

A wardriving rig for the car: up to 24 small scanners (tested with six) listen for WiFi on 2.4 and 5 GHz and for Bluetooth, and one
touch display collects everything. The scanners only need to scan. The display, called the Nest, has the only GPS and
the only SD card, adds the position to every find and uploads to WiGLE and WDGWars when you tell it to.

**How it differs from W.A.S.P.:** there, each scanner is meant to carry its own GPS and SD card and work on its own.

| | W.A.S.P. | H.O.R.N.E.T. |
|---|---|---|
| Nest board | JC2432W328C | ESP32-2432S028R (the classic CYD), the JC2432W328C still builds |
| GPS and SD card | On every scanner, plus an SD card on the Nest. Without a GPS, finds have no position | One of each on the Nest, which adds the position to all finds |
| Channels | Every scanner scans all of them | Shared out among the scanners, automatically or by hand |
| Upload | By itself every 5 minutes, or by button | Only by button |
| If one service refuses | The next upload sends the files to both again | Each service is remembered, nothing is sent twice |
| Your home | No filter | Home zone and ignore list keep it out of log and upload |
| Setup | File on the SD card | By phone with a QR code, or the file |
| Display | List of scanners | New design with trip statistics, alarms and dimming |

| Home | Channels | This trip | Home zone |
|---|---|---|---|
| ![Home screen with six scanners](docs/screens/home.png) | ![Channels shared out among the scanners](docs/screens/channels.png) | ![Numbers of the current trip](docs/screens/trip.png) | ![Home zone switched on](docs/screens/home-zone.png) |

*Screens from the simulator, with made-up data.*

**What you need:** one ESP32-2432S028R with a microSD card, a 3.3 V NMEA GPS module (for example
ATGM336H) and at least one Seeed XIAO ESP32-C5. Then go to [Getting Started](#getting-started).

> **Before you drive:** the logs hold names, addresses and positions of other people's networks and
> Bluetooth devices. Check what is allowed where you live, and set the home zone before your first upload.

> **Not tested on real hardware yet:** updating the scanners by radio and showing drones with Remote ID.

## How it is built

- **Nest** (Cheap Yellow Display): display, GPS, SD card and uploads. It does not scan itself.
- **Drone** (Seeed XIAO ESP32-C5 without SD card): the usual scanner. It scans WiFi on 2.4 and 5 GHz and Bluetooth
  and sends its finds to the Nest by radio.
- **Worker** (the same board and firmware with an SD card, GPS optional): the scanner from W.A.S.P. It logs on its own
  card and hands the files to the Nest later. The firmware still supports it, but this project does not need it.

---

## Worker vs Drone

Both run the same unified firmware. Mode is **auto-detected at boot** — no recompile needed.

| | Worker | Drone |
|---|---|---|
| SD card | Present | Absent |
| GPS | Present (used if detected) | Absent |
| Scan storage | WiGLE CSV on SD | None, 160 packets in RAM while the Nest is away |
| Buffer full behaviour | n/a | Oldest packet dropped |
| Sync to nest | Raw TCP stream of `.csv` files (port 8080) | ESP-NOW after every scan step |
| Coordinates | Real GPS fix (or NO FIX row) | From the Nest's GPS, looked up for the moment of the scan |
| ESP-NOW heartbeat | Yes — `nodeType = 0x00` | Yes — `nodeType = 0x01` |
| Nest display label | Green dot · **W** | Cyan dot · **D** |

Detection order at boot:
1. `SD.begin()` — if it succeeds, Worker mode. If it fails, Drone mode.
2. GPS UART fed for 2 s — if `charsProcessed > 0`, GPS is live and used.

Both modes send an ESP-NOW heartbeat every 5 s. A Worker syncs its files every 25 cycles (`syncEvery` in `worker.cfg`).

**Drone data path:** the drone scans its channels in short steps of up to half a second (2.4 GHz and 36-48 in every round, the slow or rare channels 52-165 in every third), and BLE for one second every 5 s. After each step it sends the finds to the Nest with their age. The Nest looks up where the rig was at that moment and appends the rows to `/logs/<Nest MAC>/HORNET_<date>_<time>.csv` on its SD card. Older files called `WASP_…` are still read and uploaded. While the file is open it is called `.csv.part`. Finds without a GPS position are counted and not written. A network gets a new row only when it is new, 6 dB stronger or the rig moved 50 m. The drone finds the Nest by itself, no MAC address has to be set.

**Auto Mix, Auto Split and Manual:** in Auto Mix, the default, the Nest shares all channels out among the drones it hears. Channels that carry many networks (1, 6, 11, 36-48, 52, 100) go to drones with short rounds, nearly empty ones are collected where they hold up little. The weights are in `firmware/nest/nest_scan_auto.h` and come from a WiGLE export with 2500 networks in Germany. One drone also does BLE. Auto Split does the same, but keeps every drone on either 2.4 or 5 GHz, with BLE on a 2.4 GHz one. It needs at least two drones, a single one scans everything. When a drone joins, or is gone for 30 s, the Nest shares out again. Manual keeps the current shares as a starting point. The mode applies to the whole rig.

**Channels per drone:** the Nest stores for every drone which 2.4 and 5 GHz channels it scans and whether it scans BLE. The drone reports its active settings about once a second, the Nest answers with the wanted ones, and the display shows them as applied only after the drone has reported them back. The fewer channels, the faster the round. Channels 52-140 take longest: radar rules allow only passive scanning there, about 110 ms per channel instead of 30-60 ms.

---

## Why this split?

The CYD's standard ESP32 is 2.4 GHz only — adding wardriving there would introduce a second-class scanner into the data. More importantly, one radio cannot cleanly handle ESP-NOW (listening for workers) + channel-hopping (wardriving) + WiFi STA (home network uploads) simultaneously. Keeping the Nest off scanning duty eliminates that radio contention entirely and keeps the UI fully responsive.

The result is a clean separation:

```
DRONES   — scan and send
NEST     — display, control, position, storage, upload
```

Want more coverage? Add another scanner. The Nest shares the channels out again.

---

## Architecture

```
┌──────────────────────────────────────────────┐
│                  NEST (CYD)                  │
│  Standard ESP32                              │
│                                              │
│  Touch display and SD card (built-in)        │
│  GPS on connector CN1                        │
│                                              │
│  • Shares the channels out                   │
│  • Adds the position to every find           │
│  • Writes WiGLE CSV to the SD card           │
│  • Uploads to WiGLE and WDGWars on request   │
│  • Does not scan, radio free for the drones  │
└────────────────┬─────────────────────────────┘
                 │  ESP-NOW (finds, channels, heartbeat)
     ┌───────────┼───────────┐
┌────┴────┐ ┌────┴────┐ ┌────┴────┐
│  DRONE  │ │  DRONE  │ │  DRONE  │
│ESP32-C5 │ │ESP32-C5 │ │ESP32-C5 │
│         │ │         │ │         │
│2.4G WiFi│ │2.4G WiFi│ │2.4G WiFi│
│5GHz WiFi│ │5GHz WiFi│ │5GHz WiFi│
│BLE      │ │BLE      │ │BLE      │
└─────────┘ └─────────┘ └─────────┘
```

---

## Hardware

| Role | Board | Colour | Notes |
|---|---|---|---|
| Nest (default) | CYD ESP32-2432S028R | Yellow | Built-in display, SD slot, resistive touch, GPS on CN1 |
| Nest (W.A.S.P. board) | CYD JC2432W328C | Yellow | Built-in ILI9341 display, SD slot, capacitive touch |
| Worker | Seeed XIAO ESP32-C5 | Black | Dual-band (2.4 + 5 GHz) + BLE, RISC-V. One yellow LED on the board, no RGB LED |

**For a Worker with SD card and GPS**, W.A.S.P. was tested on the Seeed Studio XIAO Expansion Board v1.2 — the official carrier board for XIAO modules that provides a built-in OLED, SD card slot, Grove connectors, and clean breakouts for all XIAO pins without needing perfboard or loose wiring. A Drone needs none of this, only 5 V, GND and an antenna.

The XIAO Expansion Board v1.2 exposes the following connections used by the firmware:

| Function | Expansion Board | XIAO pin | GPIO |
|---|---|---|---|
| GPS TX (module → C5) | GPS header | D7 | GPIO12 |
| GPS RX (C5 → module) | GPS header | D6 | GPIO11 |
| SD CS | SD header | D2 | GPIO25 |
| SD SCK | SD header | D8 | GPIO8 |
| SD MISO | SD header | D9 | GPIO9 |
| SD MOSI | SD header | D10 | GPIO10 |
| External RGB LED data / R (optional) | D0 breakout | D0 | GPIO1, needs `ledPin=1` |
| External RGB LED G (optional) | D4 breakout | D4 | GPIO23 |
| External RGB LED B (optional) | D5 breakout | D5 | GPIO24 |

> **The XIAO has no RGB LED.** A Worker with an SD card can drive one that you add yourself. A Drone ignores it and uses only the yellow LED on the board. `ledPin` defaults to GPIO3, which is not D0, so set `ledPin=1` in `worker.cfg` when the LED is on D0. Two types are supported, chosen via `ledType`:
> - **`ws2812`** (default) — addressable WS2812B or SK6812 on `ledPin`. SK6812 mini-e is recommended (3.3V tolerant). WS2812B works but prefers 5V logic — at short cable runs the C5's 3.3V output usually drives it.
> - **`rgb4pin`** — standard 4-pin common-cathode RGB LED. R=`ledPin`, G=D4 (GPIO23), B=D5 (GPIO24). Pull each channel through a ~47–100Ω resistor to the GPIO pin; cathode to GND. D4 and D5 were freed when the OLED was removed.
> Pull the LED's power from the 3V3 pin for battery efficiency.

**Peripherals per Worker** (all optional, a Drone runs without them):
- External RGB LED, Worker with SD card only — status flashes (GPS state, scan active, sync result). Type (`ws2812` or `rgb4pin`), brightness, and on/off controlled per-worker via `worker.cfg`. Replaces SSD1306 OLED — the Nest display handles all rich status; an OLED on a field unit nobody can read wastes power.
- UART GPS module — independent geo-tagging
- SPI micro-SD module — local log storage when out of nest range

**Nest peripherals:**
- SD card (built-in CYD slot) — aggregated log storage
- Onboard RGB LED (active LOW) — status flashes. Red: GPIO 4, Green: GPIO 16, Blue: GPIO 17. GPIO 4 is shared with `TFT_RST` in `User_Setup.h`; safe to use as an output after `tft.init()` completes.

> **Display driver:** The JC2432W328C runs an **ILI9341** panel — confirmed by working firmware. Some sources list ST7789; that applies to a different CYD variant. Configure `TFT_eSPI`'s `User_Setup.h` with `#define ILI9341_DRIVER`.

> **Touch driver:** The JC2432W328C uses a **CST820 capacitive** controller on I²C (SDA=33, SCL=32, RST=25, addr=0x15) — *not* the resistive XPT2046/SPI controller used by older CYDs. The firmware drives it with a minimal `Wire`-based driver (`nest_touch_cst820.cpp`) — no extra library install. The CST820 INT pin (GPIO 21) collides with the TFT backlight on this board, so touch is polled, not interrupt-driven.

---

## LED Status Flash Codes

### Drone (yellow LED on the XIAO, GPIO27)

It blinks as long as finds reach the Nest. There is nothing to set.

### Worker with SD card and an external RGB LED

| State | Colour | Pattern |
|---|---|---|
| Boot / power-on | White `#FFFFFF` | 3× quick flash (50 ms each) |
| GPS acquiring | Amber `#FF3C00` | Continuous toggle — 400 ms on / 400 ms off |
| GPS fix first acquired | Lime `#64FF00` | 4× flash (400 ms on / 300 ms off) |
| GPS has fix | Lime `#64FF00` | 2× flash (150 ms on / 100 ms off) |
| Scan cycle start | Yellow `#FFDC00` | 1× flash (100 ms) |
| Connecting to Nest AP | Orange `#FF6400` | Continuous toggle — 200 ms on / 200 ms off |
| Sync success | Green `#00FF00` | 2× flash (150 ms on / 100 ms off) |
| Sync fail / nest unreachable | Red `#FF0000` | 3× fast flash (80 ms) |
| Chunked upload failed (file → .defer) | Orange `#FF6400` | 4× fast flash (80 ms) |
| Low heap warning | Red `#FF0000` | 1× flash (400 ms) |
| ESP-NOW heartbeat / idle | Pink `#FF69B4` | 2× flash (80 ms) |

LED type, brightness, and all flash patterns are set per-worker in `/worker.cfg` on the worker SD card. See `worker.cfg.example`.

### Nest (onboard RGB LED — active LOW, GPIOs 4 / 16 / 17)

| State | Colour | Pattern |
|---|---|---|
| Boot / power-on | White `#FFFFFF` | 3× quick flash (50 ms each) |
| Recording normally | Yellow `#FFFF00` | 150 ms every second, `nestLedNormal` |
| Worker heartbeat received | Pink `#FF69B4` | 2× flash (80 ms), not while recording |
| File chunk / sync received | Blue `#0050FF` | 1× flash (80 ms) per chunk |
| Home upload in progress | Magenta `#FF00B4` | Solid on |
| Home upload success | Lime `#64FF00` | 2× flash (200 ms) |
| Home upload failed | Red `#FF0000` | 3× flash (200 ms) |

> GPIO 4 (red channel) is shared with `TFT_RST` in `TFT_eSPI`'s `User_Setup.h`. It is reclaimed as a plain output immediately after `tft.init()` completes — the reset pulse only fires once at startup.

---

## Getting Started

### Arduino IDE Setup

**Board package:** `esp32 by Espressif Systems` 3.x, tested in CI with 3.3.13. Version 4.x does not work: TFT_eSPI 2.5.43 fails to compile with it.
Install via `Tools > Board > Board Manager`.

| Device | Board selection |
|---|---|
| Nest (CYD) | `ESP32 Dev Module` |
| Worker (C5) | `XIAO_ESP32C5` |

> **Important for Worker — three settings required before flashing:**
> - `Tools > USB CDC On Boot > Enabled` — the C5 uses native USB, without this Serial output will not appear
> - `Tools > Partition Scheme > Minimal SPIFFS (1.9MB APP with OTA)` — NimBLE needs more room than the default scheme has, and updates by radio need space for two builds. The Nest uses `Huge APP (3MB No OTA/1MB SPIFFS)`
> - `Tools > PSRAM > Disabled` — the XIAO ESP32-C5 has no physical PSRAM; enabling it causes a boot crash (`Failed to allocate dummy cacheline for PSRAM memory barrier!`)

### Required Libraries

| Library | Install via |
|---|---|
| NimBLE-Arduino by h2zero | Tools > Manage Libraries |
| TinyGPS++ by Mikal Hart | Tools > Manage Libraries |
| Adafruit NeoPixel by Adafruit | Tools > Manage Libraries |
| TFT_eSPI by Bodmer | Tools > Manage Libraries |

> **TFT_eSPI requires manual configuration** — after installing, edit `Arduino/libraries/TFT_eSPI/User_Setup.h`. Comment out the existing driver and pin definitions, then add:
> ```cpp
> #define ILI9341_DRIVER
> #define TFT_MISO  12
> #define TFT_MOSI  13
> #define TFT_SCLK  14
> #define TFT_CS    15
> #define TFT_DC     2
> #define TFT_RST    4
> #define LOAD_GLCD
> #define LOAD_FONT2
> #define LOAD_FONT4
> #define SPI_FREQUENCY       40000000
> #define SPI_READ_FREQUENCY  20000000
> ```

### ESP32-2432S028R (classic CYD) as Nest

The Nest is built for the ESP32-2432S028R by default. For the JC2432W328C used by W.A.S.P., enable `WASP_BOARD_JC2432W328C` in `firmware/nest/nest_board.h`.

Instead of editing `User_Setup.h` by hand, replace it with the file for your board:

| Board | Setup file |
|---|---|
| ESP32-2432S028R, one USB port | `ci/tft_eSPI_2432S028R_ILI9341.h` |
| ESP32-2432S028R, micro-USB + USB-C | `ci/tft_eSPI_2432S028R_ST7789.h` |
| JC2432W328C | `ci/tft_eSPI_User_Setup.h` |

The port count is only a rule of thumb. If the picture is garbled or the colours are wrong, try the other file.

The resistive touch needs calibrating once: on first boot, press the three crosses with a stylus. To calibrate again, hold the screen while the Nest boots until "Release to calibrate" appears. If nobody touches the screen, the Nest carries on after 20 s and asks again next time.

**GPS on the Nest:** connect a 3.3 V NMEA module at 9600 baud (for example ATGM336H) to connector CN1: module TX to IO22 or IO27 (the Nest finds the right one by itself), VCC to 3.3V, GND to GND. The module's RX can stay open, or goes to the other of the two pins, see **GPS** below. The home screen shows `GPS: none` (no data), `GPS: search` (module found, no fix yet) or the satellite count once there is a fix.

### Flashing

**Ready-made files:** download `hornet-firmware` from the [releases](../../releases) and unpack it. You need
[esptool](https://docs.espressif.com/projects/esptool/), then in the unpacked folder:

| Device | Command |
|---|---|
| Nest, first time | `esptool --chip esp32 --port <port> write-flash 0x0 nest-2432S028R-ST7789/nest.ino.merged.bin` |
| Nest, update that keeps touch calibration and channels | `esptool --chip esp32 --port <port> write-flash 0x10000 nest-2432S028R-ST7789/nest.ino.bin` |
| Scanner | `esptool --chip esp32c5 --port <port> write-flash 0x0 worker/worker.ino.merged.bin` |

Take the folder `ILI9341` instead for a CYD with one USB port. If the CYD is not found, hold **BOOT** while you plug it in.
Connect the antenna before a scanner gets power.

**From source:** flash `firmware/nest/nest.ino` to the CYD and `firmware/worker/worker.ino` to the C5.

### Config Files

Both devices use a simple `key=value` config file on their own SD card. Lines starting with `#` are comments; no spaces around `=`.

**Factory reset:** place an empty `/reset.cfg` on the SD card to ignore the config file and boot with compiled-in defaults. Remove it once you are ready to use your config again.

> **Security:** Default AP passwords (`waspswarm`) are for first boot only. Change `apPsk`, `nestPsk`, and `uploadToken` before field use — see `SECURITY.md`.

**Nest — `/wasp.cfg`** (see `wasp.cfg.example`)

| Key | Default | Description |
|---|---|---|
| `homeSsid` | — | Home Wi-Fi SSID for WiGLE / WDGWars uploads |
| `homePsk` | — | Home Wi-Fi password |
| `apSsid` | — (AP off) | Nest AP name that workers with an SD card connect to for file sync. Drones do not need it |
| `brightness` | `5` | Display brightness from `1` (night) to `5` |
| `scanners` | `6` | Expected scanners, `1` to `24` |
| `gpsMode` | `0` | Satellite systems: `3` GPS + BeiDou, `5` GPS + GLONASS, `7` all three, `0` = leave the module as it is |
| `dimAfterMin` | `2` | Display dims after this many minutes without a touch, `0` = never. A new alarm lights it up |
| `apPsk` | `waspswarm` | Nest AP password |
| `uploadToken` | `waspswarm` | Shared secret for TCP :8080 and HTTP `/upload` (must match `worker.cfg`) |
| `wigleBasicToken` | — | WiGLE 'Encoded for use' API token |
| `wdgwarsApiKey` | — | WDGWars API key (64 hex chars) |
| `nestLedBoot` | `FFFFFF,3,50,50` | LED event: `colour(hex),flashes,onMs,offMs` |
| `nestLedHeartbeat` | `FF69B4,2,80,80` | Flash on worker heartbeat received |
| `nestLedChunk` | `0050FF,1,80,0` | Flash on file chunk received |
| `nestLedUploadAct` | `FF00B4,0,0,0` | Solid on while home upload in progress (`flashes=0`) |
| `nestLedUploadOK` | `64FF00,2,200,200` | Flash on successful home upload |
| `nestLedUploadFail` | `FF0000,3,200,200` | Flash on failed home upload |

**Worker — `/worker.cfg`** (see `worker.cfg.example`)

| Key | Default | Description |
|---|---|---|
| `ledEnabled` | `true` | `false` or `0` to disable the external RGB LED. It and all other `led…` keys have no effect on a Drone |
| `ledBrightness` | `40` | 0–255 brightness (40 ≈ 15%) |
| `ledType` | `ws2812` | `ws2812` = addressable WS2812B/SK6812; `rgb4pin` = common-cathode 4-pin RGB |
| `ledPin` | `3` | WS2812 data pin (or rgb4pin R pin). D0 is `1` |
| `ledPinG` | `23` | rgb4pin Green pin |
| `ledPinB` | `24` | rgb4pin Blue pin |
| `ledBoot` | `FFFFFF,3,50,50` | LED event: `colour(hex),flashes,onMs,offMs` |
| `ledGPSAcquire` | `FF3C00,0,400,400` | Amber toggle while acquiring GPS (`flashes=0`) |
| `ledGPSFound` | `64FF00,4,400,300` | Lime flash when GPS fix first acquired |
| `ledGPSFix` | `64FF00,2,150,100` | Lime flash when GPS has fix |
| `ledScanCycle` | `FFDC00,1,100,0` | Yellow flash at start of each scan cycle |
| `ledConnecting` | `FF6400,0,200,200` | Orange toggle while connecting to nest (`flashes=0`) |
| `ledSyncOK` | `00FF00,2,150,100` | Green flash on successful sync |
| `ledSyncFail` | `FF0000,3,80,80` | Red flash on sync failure |
| `ledTooBig` | `FF6400,4,80,80` | Orange flash when file deferred (too large) |
| `ledLowHeap` | `FF0000,1,400,0` | Red flash on low heap warning |
| `ledHeartbeat` | `FF69B4,2,80,80` | Pink flash on ESP-NOW heartbeat sent |
| `nestSsid` | `WASP-Nest` | Nest AP SSID to connect to for sync |
| `nestPsk` | `waspswarm` | Nest AP password |
| `nestIp` | `192.168.4.1` | Nest IP address |
| `uploadToken` | `waspswarm` | Shared upload auth token (must match `wasp.cfg`) |
| `nestMac` | — | Pins one Nest by its STA MAC (`AA:BB:CC:DD:EE:FF`). Without it the worker finds the Nest by itself |
| `syncEvery` | `25` | Sync to nest every N scan cycles |
| `heartbeatIntervalMs` | `5000` | ms between ESP-NOW heartbeats |
| `wifiChanMs` | `80` | ms spent per WiFi channel during scan |
| `bleScanMs` | `3000` | ms per BLE scan pass |
| `cycleDelayMs` | `2000` | ms pause at end of each scan cycle |
| `maxLogBytes` | `8192` | Rotate log file above this size (bytes) |
| `lowHeapThreshold` | `30000` | Heap level (bytes) that triggers LED warning |
| `gpsBaud` | `9600` | GPS UART baud rate |
| `gpsRxPin` | `12` | UART1 RX GPIO (GPS TX → here) |
| `gpsTxPin` | `11` | UART1 TX GPIO (GPS RX ← here) |

Config is read once at boot. If the file is absent, compiled-in defaults apply.
Each worker can carry its own `worker.cfg` so units can be tuned independently without reflashing.

---

## Nest Touch UI

| Screen | How to reach | What it shows |
|---|---|---|
| **Home** | After start | Finds saved, finds per minute, satellites, and one honeycomb per scanner |
| **Scanner** | Tap a honeycomb | Last contact, link to the Nest, finds by type, scan round. **Bands and channels** changes what it scans |
| **Channels** | Home → Channels | Auto Mix, Auto Split or Manual, and who scans what |
| **Files** | Home → Files | Recordings on the SD card and what was uploaded. **x** deletes after asking |
| **Setup** | Home → Setup | Home WiFi, WiGLE and WDGWars, **Upload now**, and **Ignore**, **Home** and **More** |
| **This trip** | Tap **finds saved** | Time, distance and networks of this trip. **Details** splits them by band and encryption, **All trips** lists the earlier ones |
| **More** | Setup → More | **Display**, **GPS**, **Antennas**, **Drones**, **Update scanners**, the number of scanners and the lowest free memory so far |

**`<`** at the top left goes back.

**Uploads** remember each service on its own. A file that only WiGLE took is called `.csv.wigle`, one that only WDGWars took `.csv.wdg`, and `.csv.done` means finished. The next upload sends only what is missing. WiGLE counts only when its answer says `"success":true`. WDGWars may answer 202, which means it took the file and reads it later. Nothing is sent twice: just before the last bytes of an upload go out, the Nest notes its files in `/upload.sent`. If then no clear answer comes back, the power fails or a file cannot be renamed, those files become `.csv.unsureN` ("WiGLE?" in the file list) and stay out of later uploads. Check the website and pick Send again under Files if they are missing there. When only finds from home or ignored networks are left, nothing is sent and the files stay as they are.

**Ignore networks**, such as your car's hotspot: **Setup → Ignore WiFi** lists what is nearby, and one tap on **Ignore** keeps a network out of the log. Nothing is ignored by itself. A network heard three times, each time at least 500 m further on, is marked `rides along` and comes first. Rows saved before you ignored it are left out of the upload. **Allow** undoes it. The list is `/ignore.csv` on the SD card, one `MAC,name` per line.

**Home zone**: with a GPS fix at home, **Setup → Home → Set it here** draws a circle of 300 m, 500 m or 1 km in which nothing is saved. Rows saved there earlier are left out of the upload. The centre is moved by a random bit, because the middle of the hole would give your home away. It is the line `homeZone=lat,lon,metres` in `/wasp.cfg`.

**Alarms**: when GPS, a scanner or the SD card fails for 10 seconds or the card has less than 20 MB left, the display lights up, goes back to the home screen and blinks. Tap the red bar to dismiss a lost scanner or a filling card.

**This trip**: tap **finds saved** for time, distance and the number of different networks since power-on or **New trip**. Counts are accurate to about 1 % up to 50,000 networks.

**All trips** lists the last 30 with date, distance and networks, tap one for the rest. They are kept in `/trips.csv` on the SD card (start in UTC). The running trip is saved every minute, so switching off ends it. Trips under 200 m are not kept.

**Upload hint**: when a scanner hears your home WiFi on 2.4 GHz and new finds are waiting, the top bar says so. Tap it to get to **Upload now**. Nothing is uploaded by itself.

**Number of scanners** (**Setup → More**): 1 to 24, 6 by default. The home screen shows that many cells, so a missing scanner stays visible, and adds cells when more are heard. From 13 on the cells show only the number of finds, the addresses are under **Channels**. Tested on hardware with six so far.

**Never seen before** counts the networks of this trip that are in no earlier recording. The Nest keeps `/known.bin` on the SD card for that (2 MB, one bit per hash, no names or addresses). It is built from the recordings on the card the first time, which can take some minutes. Until then the line shows `…`. Delete the file to build it again.

**Antennas** (**Setup → More**) compares them: for 30 s all scanners listen to the same channels. The list shows how loud each one hears the networks around compared with the middle of all. 6 dB less or worse is red, then check plug, cable and antenna. Finds are saved as usual meanwhile.

**GPS** (**Setup → More**) picks the satellite systems of an ATGM336H or another module with CASIC commands. It needs a wire from the module's RX to the free pin of CN1, IO27 when TX is on IO22. The Nest never drives that pin before a choice was made here. The screen says whether the module confirmed it.

**Update scanners** (**Setup → More**) flashes the scanners by radio. Copy `worker.ino.bin` (not the merged file) to the SD card as `/worker.bin`, open the screen and tap **Update**. The scanners load it one after the other over the WiFi `WASP-Update` of the Nest, the others keep scanning. A new build that does not reach the Nest within 5 minutes is dropped and the old one starts again. Each scanner has to be flashed by USB once with `worker.ino.merged.bin` from this version on, because it needs another partition layout. The first Nest it meets after that gives it a key, and it takes updates only from that Nest. That first contact is not encrypted, so do it at home. If the Nest is erased, the scanners need USB again.

**Drones** (**Setup → More**) shows drones that broadcast a Remote ID by Bluetooth 4 or WiFi beacon: distance and direction, height, speed and where the pilot is. The home screen mentions one heard in the last 30 s. Bluetooth 5 Long Range and WiFi NAN are not received, and many drones send nothing at all, so an empty list does not mean an empty sky. Nothing about drones is saved or uploaded.

**Display** (**Setup → More → Display**): five steps of brightness, the lowest for driving at night, and when the display dims. Touch calibration is here too.

An SD card that is inserted or put back while the Nest runs is picked up within about 10 seconds.

To change home WiFi, the WiGLE token or the WDGWars key, tap **Setup → Edit WiFi and keys** on the Nest: it opens the WiFi `HORNET-Setup` with a one-time password for up to 10 minutes, and a QR code leads your phone to the form. The values are written to `/wasp.cfg`. Everything else, such as LED patterns, is edited in `/wasp.cfg` on the SD card, followed by a reboot.

---

## Repository Layout

```
/
├── README.md                      ← you are here
├── HARDWARE_JC2432W328C.md        ← CYD board pinout and component notes
├── LICENSE                        ← MIT
├── SECURITY.md                    ← disclosure policy + default credential warning
├── wasp.cfg.example               ← Nest SD config template
├── worker.cfg.example             ← Worker SD config template
├── ci/                            ← TFT_eSPI setup file per board
├── docs/screens/                  ← pictures in this README
├── tools/                         ← display font and screen simulator for the PC
├── .github/workflows/ci.yml       ← compile verification (Nest + Worker)
└── firmware/                      ← active firmware (flash this)
    ├── common/
    │   ├── wasp_packets.h         ← shared ESP-NOW packet layouts (Nest + Worker)
    │   ├── wasp_finds.h           ← packet with scan results, writer and reader
    │   └── wasp_wigle.h           ← WiGLE CSV rows
    ├── nest/
    │   ├── nest.ino               ← CYD: setup(), loop(), FreeRTOS task spawn
    │   ├── nest_types.h           ← shared structs, constants, pin defines
    │   ├── nest_config.h/cpp      ← loadConfig(), wasp.cfg parsing
    │   ├── nest_ca.h              ← TLS root certificates (WiGLE + WDGWars)
    │   ├── nest_sd.h              ← SD card mutex
    │   ├── nest_fellow.h          ← marks networks that ride along
    │   ├── nest_rows.h            ← leaves unwanted rows out of uploads
    │   ├── nest_known.h/cpp      ← networks of all trips, for "Never seen before"
    │   ├── nest_update.h/cpp     ← sends firmware to the scanners
    │   ├── nest_drones.h/cpp     ← Remote ID of drones
    │   ├── nest_antenna*.h/cpp   ← compares the antennas of the scanners
    │   ├── nest_zone.h/cpp        ← home zone
    │   ├── nest_trip.h/cpp        ← numbers of the current trip
    │   ├── nest_ignore.h/cpp      ← list of ignored networks
    │   ├── nest_led.h/cpp         ← onboard RGB LED abstraction
    │   ├── nest_registry.h/cpp    ← worker registry, ESP-NOW state
    │   ├── nest_espnow.h/cpp      ← ESP-NOW receive callback
    │   ├── nest_gps.h/cpp         ← GPS on GPIO22 or 27, position history
    │   ├── nest_log.h/cpp         ← finds + position → WiGLE CSV on SD
    │   ├── nest_upload.h/cpp      ← TCP raw + HTTP upload handlers
    │   ├── nest_home.h/cpp        ← home WiFi connect + WiGLE/WDGWars upload
    │   ├── nest_display.h/cpp     ← TFT display rendering
    │   ├── nest_board.h           ← choice of the CYD board
    │   ├── nest_touch_*.cpp       ← touch drivers: XPT2046 and CST820
    │   └── nest_ui.h/cpp          ← screen stack, fade transitions, touch dispatch
    └── worker/
        ├── worker.ino             ← setup(), loop(), mode detection
        ├── worker_types.h         ← shared structs, constants, pin defines
        ├── worker_config.h/cpp    ← loadWorkerConfig(), worker.cfg parsing
        ├── worker_led.h/cpp       ← WS2812 + rgb4pin LED abstraction
        ├── worker_gps.h/cpp       ← GPS detect, clock sync, timestamps
        ├── worker_storage.h/cpp   ← SD log open/rotate/flush, CSV writers
        ├── worker_relay.h/cpp     ← drone mode: scan by channel group, send finds to the Nest
        ├── worker_update.h/cpp   ← firmware from the Nest
        ├── worker_drone.h/cpp    ← collects Remote ID broadcasts
        ├── worker_scan.h/cpp      ← WiFi + BLE scanning
        ├── worker_espnow.h/cpp    ← ESP-NOW init, heartbeat, summary send
        └── worker_sync.h/cpp      ← connectToNest, syncFiles, uploadChunked
```

Active development happens on **`master`**. Flash from `firmware/` only.

---

## Credits

H.O.R.N.E.T.-WarDriver is based on [W.A.S.P. (Wardriving Autonomous Swarm Platform)](https://github.com/stokemctoke/ESP32-C5_CYD_WASP_Wardriving)
by stokemctoke. Both are under the [MIT License](LICENSE), and the original copyright notice stays in it. Some inner names, such as `wasp.cfg`,
`WASP-Nest` and `WASP-Update`, still carry the old name, so that older cards and scanners keep working.

If you like the idea, support the original author: [Ko-Fi](https://ko-fi.com/stoke) · [Shop](https://gallusgadgets.com) · [Blog](https://stokemctoke.com)

- Both projects are developed with [Claude Code](https://claude.ai/code) by Anthropic
- Uploads go to [WiGLE](https://wigle.net) and [WDGWars](https://wdgwars.pl)
- The display font is Barlow Semi Condensed ([SIL OFL 1.1](tools/fonts/OFL.txt))
- W.A.S.P. names [JustCallMeKoko](https://github.com/justcallmekoko) and [SpicedHam](https://github.com/SpicedHam) as its inspiration
