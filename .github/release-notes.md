H.O.R.N.E.T.-WarDriver is a wardriving rig with a touch display as the hub (the Nest) and ESP32-C5 scanners for 2.4 and 5 GHz and Bluetooth. GPS and SD card are on the Nest only. It is built with six scanners, the firmware handles up to 24. It builds on [W.A.S.P. by stokemctoke](https://github.com/stokemctoke/ESP32-C5_CYD_WASP_Wardriving).

**New since v1.0**

- Trips can be paused and continued, earlier ones too. Trips recorded with v1.0 cannot be continued.
- A drone with Remote ID pops up for 20 seconds on any screen but the QR code.
- Uploads have about 5 kB more free memory, and **Setup → More** names the step that left the least.
- [Parts list](https://github.com/Lukemaster94/H.O.R.N.E.T.-WarDriver/blob/master/BOM.md) and a [case for the Nest](https://github.com/Lukemaster94/H.O.R.N.E.T.-WarDriver/tree/master/case) to print.
- The README describes the rig as it is built.

**Updating from v1.0:** only the Nest changes. Flash `nest.ino.bin` to `0x10000`, that keeps the touch calibration and the channels. The scanners can stay as they are.

**Flashing:** download the `hornet-firmware` zip below, unpack it and follow [Flashing in the README](https://github.com/Lukemaster94/H.O.R.N.E.T.-WarDriver#flashing).

| Folder | For |
|---|---|
| `nest-2432S028R-ST7789` | CYD ESP32-2432S028R with ST7789 display |
| `nest-2432S028R-ILI9341` | CYD ESP32-2432S028R with ILI9341 display |
| `worker` | Seeed XIAO ESP32-C5 |

**Not tested on real hardware yet.** Of the new Nest firmware, only the start has been checked:

- Pausing and continuing trips, and the drone pop-up
- An upload with this version. With v1.0 it worked for both services
- Updating the scanners by radio, and receiving drones at all
- Changing WiFi and keys by phone over `HORNET-Setup`
- More than six scanners
- The ILI9341 build
- This version of the case has not been printed yet
