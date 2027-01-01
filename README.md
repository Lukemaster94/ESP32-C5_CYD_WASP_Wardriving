[![CI](https://github.com/Lukemaster94/H.O.R.N.E.T.-WarDriver/actions/workflows/ci.yml/badge.svg)](https://github.com/Lukemaster94/H.O.R.N.E.T.-WarDriver/actions/workflows/ci.yml)

# H.O.R.N.E.T.-WarDriver

**H**ub-**O**perated **R**adio **N**etwork **E**xploration **T**ool

[![Front and back of the yellow and black Nest case with its GPS antenna](docs/nest-case.jpg)](case/README.md)

*Computer rendering of the [printable case](case/README.md), made from the STL files. The screen shows made-up data.*

> **Based on [W.A.S.P. by stokemctoke](https://github.com/stokemctoke/ESP32-C5_CYD_WASP_Wardriving).** The idea of a Nest with
> scanners around it and much of the code come from there. This is a separate project with a different concept,
> so please do not report its problems over there. It has no issue tracker at the moment.

A wardriving rig for the car. Six small scanners listen for WiFi on 2.4 and 5 GHz and for Bluetooth, and one touch
display, called the Nest, does everything else: it has the only GPS and the only SD card, adds the position to
every find, saves it, and uploads to WiGLE and WDGWars when you tell it to.

Six scanners is how this rig is built and tested. The firmware handles up to 24, see [More or fewer scanners](#more-or-fewer-scanners).

| Home | Channels | One scanner | This trip |
|---|---|---|---|
| ![Home screen with six scanners](docs/screens/home.png) | ![Channels shared out among the scanners](docs/screens/channels.png) | ![Numbers of one scanner](docs/screens/scanner.png) | ![Numbers of the current trip](docs/screens/trip.png) |

| Trip details | Setup | Home zone | More |
|---|---|---|---|
| ![Networks by band and encryption](docs/screens/trip-details.png) | ![Setup with the upload button](docs/screens/setup.png) | ![Home zone switched on](docs/screens/home-zone.png) | ![Menu with the other functions](docs/screens/more.png) |

*Screens from the simulator, with made-up data.*

> **Before you drive:** the recordings hold names, addresses and positions of other people's networks and
> Bluetooth devices. Check what is allowed where you live, and set the home zone before your first upload.

> **Not tested on real hardware yet:** updating the scanners by radio, showing drones with Remote ID, pausing and
> continuing trips, choosing the GPS satellite systems, more than six scanners, putting the SD card back while the Nest runs, and the phone setup since its WiFi is called `HORNET-Setup`.

## H.O.R.N.E.T. and W.A.S.P.

| | W.A.S.P. | H.O.R.N.E.T. |
|---|---|---|
| Nest | CYD JC2432W328C, capacitive touch | CYD ESP32-2432S028R, resistive touch |
| Scanner | XIAO ESP32-C5 with its own GPS, SD card and RGB LED | Bare XIAO ESP32-C5 with an antenna |
| GPS and SD card | On every scanner, plus an SD card on the Nest | One of each, on the Nest |
| Finds reach the Nest | As files over WiFi, every 25 scan cycles | By radio after every scan step |
| Channels | Every scanner scans all of them | Shared out among the scanners, automatically or by hand |
| Upload | By itself every 5 minutes, or by button | Only by button |
| If one service refuses | The next upload sends the files to both again | Each service is remembered, nothing is sent twice |
| Your home | No filter | Home zone and ignore list keep it out of recordings and uploads |
| Setup | File on the SD card | By phone with a QR code, or the file |
| Display | List of scanners | Honeycombs, trip statistics, alarms and dimming |

## Parts

| Part | Model | Connection |
|---|---|---|
| Nest | CYD ESP32-2432S028R with micro-USB **and** USB-C (display chip ST7789) | Power by USB |
| GPS | ATGM336H, 3.3 V, 9600 baud | Connector CN1 of the Nest, see below |
| SD card | microSD, FAT32 | Slot of the Nest |
| 6 scanners | Seeed Studio XIAO ESP32-C5 | 5 V and GND, or USB |
| 6 antennas | 2.4 and 5 GHz, one per scanner | U.FL socket of the XIAO |

The [parts list](BOM.md) has everything else, from cables to screws. A printed case for the Nest is in [`case/`](case/README.md).

Never power a scanner without its antenna. The CYD with a single USB port usually has another display chip and needs
another build, which this guide does not cover.

**GPS on CN1:**

| ATGM336H | CYD |
|---|---|
| TX | IO22 |
| RX | IO27 |
| VCC | 3.3V |
| GND | GND |

TX and RX may be swapped, the Nest finds the right pin by itself. RX is only needed to choose the satellite systems.

There is nothing to wire between the Nest and the scanners. They find each other by radio.

## Flashing

Download `hornet-firmware` from the [releases](../../releases) and unpack it. You need
[esptool](https://docs.espressif.com/projects/esptool/). Run it in the unpacked folder:

| Device | Command |
|---|---|
| Nest, first time | `esptool --chip esp32 --port <port> write-flash 0x0 nest-2432S028R-ST7789/nest.ino.merged.bin` |
| Nest, update | `esptool --chip esp32 --port <port> write-flash 0x10000 nest-2432S028R-ST7789/nest.ino.bin` |
| Each scanner | `esptool --chip esp32c5 --port <port> write-flash 0x0 worker/worker.ino.merged.bin` |

- The update keeps the touch calibration, the channels and the key for updates by radio. The first command erases them.
- If the CYD is not found, hold **BOOT** while you plug it in.
- If a scanner does not start after flashing, unplug it and plug it in again.

## First start

1. Put the SD card into the Nest and switch it on.
2. Press and hold the three crosses on the display, best with a stylus. If nobody touches the screen for 20 s, the
   Nest carries on and asks again next time.
3. Switch on the scanners. Each one fills a honeycomb on the home screen. They need no settings.
4. Tap **Setup → Edit WiFi and keys**. Scan the first QR code with your phone to join `HORNET-Setup`, the second one
   opens the form. Enter your home WiFi (2.4 GHz), the WiGLE token **Encoded for use** and the WDGWars API key. One of
   the two services is enough. Copy the keys to your phone beforehand, this WiFi has no internet.
5. At home, with a GPS fix, tap **Setup → Home → Set it here**.

## Driving

1. Switch everything on and wait until the top bar says **Recording**. Without a GPS fix finds are not saved.
2. Drive. **finds saved** goes up as soon as you leave the home zone.
3. Back home, tap **Setup → Upload now**. Scanning pauses until the upload is done.

The top bar says so when the home WiFi is in reach and new finds are waiting. Nothing is uploaded by itself.

## How it works

```
  6 scanners (XIAO ESP32-C5)              Nest (CYD ESP32-2432S028R)
 ┌────────────────────────────┐          ┌──────────────────────────────┐
 │ WiFi 2.4 and 5 GHz         │  finds   │ Touch display, GPS, SD card  │
 │ Bluetooth, one for all     │ ───────► │ Adds the position            │
 │ No GPS, no SD card,        │ ◄─────── │ Saves to the SD card         │
 │ no display                 │ channels │ Uploads when you tap         │
 └────────────────────────────┘ ESP-NOW  └──────────────┬───────────────┘
                                                        │ home WiFi
                                                        ▼
                                                 WiGLE and WDGWars
```

**Why the Nest does not scan:** its ESP32 only knows 2.4 GHz, and one radio cannot listen to the scanners and hop
through channels at the same time.

**From the air to the card:** a scanner works through its channels in steps of up to about half a second. After each step it sends its
finds to the Nest with their age, so it needs no clock. The Nest looks up where the rig was at that moment.
It saves a network when it is new, at least 6 dB stronger than before, or the rig has moved 50 m. If the Nest is out of reach, a
scanner keeps up to 160 packets. Finds older than two minutes are dropped.

**Channels:** 1-13 on 2.4 GHz, and 36-64, 100-140 and 149-165 on 5 GHz. The scanners are set to the rules for Germany,
that is why 144 is missing. Channels 52-140 allow listening only and take longer. 2.4 GHz and 36-48 are
scanned in every round, the others take turns.

| Mode | What it does |
|---|---|
| **Auto Mix** (default) | Shares all channels out. Busy ones go to scanners with short rounds |
| **Auto Split** | The same, but every scanner stays on 2.4 or 5 GHz |
| **Manual** | You choose bands, channels and Bluetooth for each scanner |

In both Auto modes one scanner does Bluetooth for all, one second in every five. When a scanner joins or has been gone for 30 s, the Nest
shares the channels out again. The weights come from 2500 networks in Germany. A honeycomb
with few finds is normal: that scanner has the nearly empty channels.

### More or fewer scanners

Set the number under **Setup → More** with **–** and **+**, from 1 to 24. It is 6 by default and decides how many
honeycombs the home screen shows, so a missing scanner stays visible. From 13 on, the honeycombs show only the number of
finds, and **Channels** lists the addresses. The Nest shares the channels out among all scanners it hears.
More scanners need a stronger power source.

## The display

| Screen | How to reach | What it does |
|---|---|---|
| **Home** | After start | State of the rig, finds saved, finds per minute, satellites, one honeycomb per scanner |
| **Scanner** | Tap a honeycomb | Last contact, link to the Nest, finds and scan round. **Bands and channels** changes what it scans |
| **Channels** | Home → Channels | Mode, and who scans what |
| **Files** | Home → Files | Recordings and whether they are uploaded. **×** deletes after asking |
| **This trip** | Tap **finds saved** | Time, distance and networks. **Details** splits them by band and encryption, **All trips** lists the last 30. **Pause**, **New trip** and **Continue** |
| **Setup** | Home → Setup | WiFi and keys, **Upload now**, **Ignore**, **Home** and **More** |
| **More** | Setup → More | **Display**, **GPS**, **Antennas**, **Drones**, **Update scanners**, number of honeycombs, lowest free memory |

**Alarms:** when GPS, a scanner or the SD card fails for 10 seconds, or the card has less than 20 MB left, the display
lights up and blinks with a red bar. Tap the bar to dismiss a lost scanner or a filling card.

**Home zone:** a circle of 300 m, 500 m or 1 km in which nothing is saved. Rows saved there earlier are left out of
uploads. The Nest moves the centre by a random bit, because the middle of the hole would give your home away.

**Ignore:** lists the networks nearby. One tap keeps a network out of recordings and uploads, such as your car's
hotspot. Networks that travel with you are marked `rides along`, but nothing is ignored by itself.

**This trip:** counts different networks since power-on or **New trip**. **Never seen before** are those in no earlier
recording on the card. Trips under 200 m are not kept.

**Pause** stops saving until you tap **Continue** or the title on the home screen. Time and distance stand still too.
**New trip** ends the running trip and starts the next. To go on with an earlier one, open it under **All trips** and tap
**Continue**: networks already counted in it are not counted twice. Trips recorded with v1.0 or before cannot be
continued. After switching off, the Nest always starts a new trip and records.

**Display:** five steps of brightness and when it dims. Touch calibration is here too. If the touch is too far off, hold
the screen while the Nest starts.

**Antennas:** all scanners listen to the same channels for 30 s. One that hears the networks 6 dB weaker than the
others turns red: check its plug, cable and antenna.

**GPS:** chooses GPS with BeiDou, GLONASS or both, and shows whether the module confirmed it.

**Drones:** shows drones that send a Remote ID by Bluetooth 4 or WiFi beacon, with distance, height, speed and pilot.
A new one pops up for 20 seconds on any screen but the QR code.
Many send nothing, so an empty list does not mean an empty sky. Nothing about them is saved or uploaded.

**Update scanners:** copy `worker.ino.bin` (not the merged file) to the SD card as `/worker.bin` and tap **Update**. The
scanners load it one after the other. A build that does not reach the Nest within 5 minutes is dropped again. A
scanner takes updates only from the first Nest it met after flashing by USB. That first contact is not encrypted, so do it at home.
If the Nest is erased, the scanners need USB once more.

## LEDs

| Where | Signal | Meaning |
|---|---|---|
| Scanner, yellow LED on the board | Blinks | Finds reach the Nest |
| Nest | White, 3 quick flashes | Start |
| Nest | White, 2 short flashes | A scanner is there, but nothing is being recorded |
| Nest | Yellow, once a second | Recording |
| Nest | Magenta, steady | Uploading |
| Nest | Yellow, 2 long flashes | Upload finished |
| Nest | Red, 3 flashes | Upload failed or not complete |

## Uploads

Each service is remembered on its own, in the file name:

| File | In Files | Meaning |
|---|---|---|
| `.csv` | new | Nobody has it |
| `.csv.wigle` / `.csv.wdg` | WiGLE only / WDGWars only | The next upload sends it to the other one |
| `.csv.done` | uploaded | Finished |
| `.csv.unsureN` | `WiGLE?`, `WDGWars?` or `both?` | Sent, but no clear answer came back. Not sent again by itself |

For a file with a question mark, look at the website of the service. If it is missing there, tap the **?** under Files and choose
**Send again**. Do not rename these files by hand, or the protection against sending twice is lost.

## Files on the SD card

| File | Content |
|---|---|
| `/wasp.cfg` | Settings, with WiFi password, keys and home zone in plain text. Never share it |
| `/logs/<Nest MAC>/HORNET_<date>_<time>.csv` | Recordings in WiGLE format, time in UTC. `.part` at the end while open |
| `/ignore.csv` | Ignored networks |
| `/trips.csv` | Earlier trips. A continued trip has several lines, the last one counts |
| `/trips/` | Counters of earlier trips, 6 kB each, needed to continue them |
| `/known.bin` | For **Never seen before**, 2 MB without names or addresses. Is built again when deleted |
| `/worker.bin` | Firmware for the scanners, copied by you |

Almost everything can be set on the display. These keys of `/wasp.cfg` can also be edited by hand, then restart the
Nest. [`wasp.cfg.example`](wasp.cfg.example) is a template.

| Key | Default | Meaning |
|---|---|---|
| `homeSsid`, `homePsk` | none | Home WiFi, 2.4 GHz |
| `wigleBasicToken` | none | WiGLE token "Encoded for use" |
| `wdgwarsApiKey` | none | WDGWars API key, 64 characters |
| `homeZone` | off | `lat,lon,metres` |
| `scanners` | `6` | Scanners you use, `1` to `24` |
| `brightness` | `5` | `1` (night) to `5` |
| `dimAfterMin` | `2` | Minutes until the display dims, `0` = never |
| `gpsMode` | `0` | `0` leaves the module as it is, `3` GPS + BeiDou, `5` GPS + GLONASS, `7` all three |
| `nestLedNormal` | `FFFF00,1,150,850` | LED while recording: colour, flashes, ms on, ms off. `FFFF00,0,0,0` switches it off |

An empty file `/reset.cfg` makes the Nest ignore `/wasp.cfg` and start with the defaults.

## Building from source

Every push to `master` is built by [GitHub Actions](.github/workflows/ci.yml), which is also the exact recipe. With
`arduino-cli` and the board package `esp32` **3.3.13** (4.x does not work with TFT_eSPI 2.5.43):

```bash
arduino-cli lib install "NimBLE-Arduino" "TinyGPSPlus" "Adafruit NeoPixel" "TFT_eSPI"
cp ci/tft_eSPI_2432S028R_ST7789.h ~/Arduino/libraries/TFT_eSPI/User_Setup.h
arduino-cli compile --fqbn esp32:esp32:esp32:PartitionScheme=huge_app firmware/nest/nest.ino
arduino-cli compile --fqbn esp32:esp32:esp32c5:PartitionScheme=min_spiffs,CDCOnBoot=cdc,PSRAM=disabled firmware/worker/worker.ino
```

| Folder | Content |
|---|---|
| `firmware/nest/` | Firmware of the Nest |
| `firmware/worker/` | Firmware of the scanners |
| `firmware/common/` | Radio packets and WiGLE format, used by both |
| `case/` | Printed case for the Nest, as 3MF and STL |
| `ci/` | Display setup files for TFT_eSPI |
| `tools/ui-sim/` | Draws the screens on a PC: `tools/ui-sim/run.sh` |
| `tools/fonts/` | Display font |

## Credits

H.O.R.N.E.T.-WarDriver is based on [W.A.S.P. (Wardriving Autonomous Swarm Platform)](https://github.com/stokemctoke/ESP32-C5_CYD_WASP_Wardriving)
by stokemctoke. Both are under the [MIT License](LICENSE), and the original copyright notice stays in it. Some inner names, such as `wasp.cfg`
and the WiFi `WASP-Update`, still carry the old name, so that older cards and scanners keep working.

If you like the idea, support the original author: [Ko-Fi](https://ko-fi.com/stoke) · [Shop](https://gallusgadgets.com) · [Blog](https://stokemctoke.com)

- Both projects are developed with [Claude Code](https://claude.ai/code) by Anthropic
- Uploads go to [WiGLE](https://wigle.net) and [WDGWars](https://wdgwars.pl)
- The display font is Barlow Semi Condensed ([SIL OFL 1.1](tools/fonts/OFL.txt))
- W.A.S.P. names [JustCallMeKoko](https://github.com/justcallmekoko) and [SpicedHam](https://github.com/SpicedHam) as its inspiration
