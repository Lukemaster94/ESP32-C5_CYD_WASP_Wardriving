H.O.R.N.E.T.-WarDriver is a wardriving rig with a touch display as the hub (the Nest) and six ESP32-C5 scanners for 2.4 and 5 GHz and Bluetooth. GPS and SD card are on the Nest only. It builds on [W.A.S.P. by stokemctoke](https://github.com/stokemctoke/ESP32-C5_CYD_WASP_Wardriving).

**Flashing:** download the `hornet-firmware` zip below, unpack it and follow [Flashing in the README](https://github.com/Lukemaster94/H.O.R.N.E.T.-WarDriver#flashing). `nest.ino.merged.bin` erases the touch calibration and the channels, `nest.ino.bin` keeps them.

| File | For |
|---|---|
| `nest-2432S028R-ST7789` | CYD ESP32-2432S028R with ST7789 display |
| `nest-2432S028R-ILI9341` | CYD ESP32-2432S028R with ILI9341 display |
| `worker` | Seeed XIAO ESP32-C5 |

**Not tested on real hardware yet:**

- Updating the scanners by radio
- Showing drones with Remote ID
- Changing WiFi and keys by phone over `HORNET-Setup`
- The ILI9341 build
