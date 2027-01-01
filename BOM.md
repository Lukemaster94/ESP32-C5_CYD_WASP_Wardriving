# Parts list

Everything for one rig with six scanners, as it is built.

## Nest

| Qty | Part | Details |
|---|---|---|
| 1 | CYD ESP32-2432S028R | With micro-USB **and** USB-C, display chip ST7789, resistive touch |
| 1 | GPS module ATGM336H | 3.3 V, 9600 baud, U.FL socket, board 14 × 16 mm |
| 1 | Cable for CN1, 4 wires | Molex PicoBlade plug, 4 pins, 1.25 mm pitch, often sold as JST 1.25 or MX1.25. The other end is soldered to the GPS module |
| 1 | Cable U.FL to SMA female | Bulkhead type with nut, for a 6.6 mm hole |
| 1 | GPS antenna, SMA male | [Waveshare Q25](https://www.waveshare.com/gnss-helical-antenna.htm) helical antenna, active, 27.7 mm thick and 58.7 mm long. Any active antenna for 1575 MHz (GPS L1) that runs on 3.3 V should do. Not RP-SMA |
| 1 | microSD card | 32 GB at most, FAT32. A Philips card works. Some SanDisk and Lexar cards did not, the reason is not known |
| 1 | USB power source, 5 V | Such as a power bank. Some switch off by themselves at a small load, try it before a long trip |
| 1 | USB-C cable | |

## Case of the Nest

Files, print settings and assembly are in [`case/`](case/README.md).

| Qty | Part | Details |
|---|---|---|
| 1 | Front | PETG yellow, about 24 g |
| 1 | Back | PETG black, about 20 g |
| 1 | Display frame | PETG black, about 3 g |
| 1 | End strip | PETG black, under 1 g. Pressed in, a drop of glue helps if it sits loose |
| 4 | Screw M3 × 10 mm | Socket head (DIN 912 / ISO 4762) or pan head, no countersunk ones. No nuts or inserts |

## Scanners

| Qty | Part | Details |
|---|---|---|
| 6 | Seeed Studio XIAO ESP32-C5 | No GPS, SD card or display needed |
| 6 | Cable U.FL to SMA female | Bulkhead type with nut, 10 to 15 cm. Must say U.FL, IPEX1 or MHF1, MHF4 is smaller |
| 6 | Antenna, SMA male | Rod antenna for 2.4 **and** 5 GHz. Not RP-SMA |

Never power a scanner without its antenna.

## Power for the scanners

Any 5 V source works that can feed all six scanners. Together they need an estimated 0.7 to 1.05 A. That is calculated,
not measured, so connect one scanner first and measure.

**As it is built, with a LiPo cell:**

| Qty | Part | Details |
|---|---|---|
| 1 | LiPo cell, 3.7 V, 10,000 mAh | MakerFocus 9065115, with protection board and PH2.0 plug, 112 × 65 × 8.8 mm |
| 1 | 5 V module with IP5310 | USB-C, up to 3.1 A, with button and LEDs. Charges the cell and gives 5 V at its USB socket |
| 1 | Push switch | Must latch and be rated for at least 3 A DC, between cell and module |
| 1 | Fuse, 3 A, with holder | Recommended, in the positive wire close to the cell |
| 1 | Waterproof hard case | ABS plastic, sold as an outdoor storage or tool box, about 19 × 10 cm. Smaller or larger works too, as long as the cell fits. Holes are drilled for the switch, the USB-C socket and the six antennas |
| 1 | Solderable breadboard | ElectroCookie, sold as 5 boards and 1 mini board. Carries the scanners. Smaller or larger works too |

- **The cell is the limit, not the module.** Its [protection](https://manuals.plus/asin/B093WS6C66) switches off at about
  1.8 to 2.1 A. Six scanners draw an estimated 1.1 to 1.6 A from it, up to 1.8 A when it is nearly empty. With the Nest on
  the same cell it would be up to 2.3 A, so give the Nest its own power source.
- The fuse is for a short circuit in the wiring. Use wires that carry more than 3 A.
- The scanners get 5 V and GND at their **5V** and GND pins, never at the battery pads.
- The solder points **5V** and **IN−** of the module are inputs. Take the 5 V for the scanners from its USB socket.
- Check the polarity of the cell before you connect it. PH2.0 plugs are not all wired the same, and the wrong way round
  destroys the module.
- Charge with a plain 5 V, 1 A supply while the scanners are off, and have someone who knows LiPo cells check the wiring.

**Simpler, not tried yet:** a power bank and a USB splitter to the USB-C sockets of the scanners. For the six scanners and
the Nest together, the power bank and the splitter should manage at least 2 A at 5 V on that one output.
