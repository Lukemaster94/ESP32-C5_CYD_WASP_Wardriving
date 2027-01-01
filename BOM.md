# Parts list

Everything for one rig with six scanners, as it is built. Parts marked *open* are not settled yet.

## Nest

| Qty | Part | Details |
|---|---|---|
| 1 | CYD ESP32-2432S028R | With micro-USB **and** USB-C, display chip ST7789, resistive touch |
| 1 | GPS module ATGM336H | 3.3 V, 9600 baud, U.FL socket, board 14 × 16 mm |
| 1 | Cable for CN1, 4 wires | Plug for the CYD on one end, the other end is soldered to the GPS module. *Open: exact plug* |
| 1 | Cable U.FL to SMA female | Bulkhead type with nut, for a 6.6 mm hole |
| 1 | GPS antenna, SMA male | Active, for 1575 MHz (GPS L1), works with 3.3 V. Not RP-SMA. *Open: model* |
| 1 | microSD card | FAT32. *Open: size* |
| 1 | USB power source, 5 V | Such as a power bank. Some switch off by themselves at a small load, try it before a long trip |
| 1 | USB-C cable | |

## Case of the Nest

Files, print settings and assembly are in [`case/`](case/README.md).

| Qty | Part | Details |
|---|---|---|
| 1 | Front | PETG yellow, about 24 g |
| 1 | Back | PETG black, about 20 g |
| 1 | Display frame | PETG black, about 3 g |
| 1 | End strip | PETG black, under 1 g |
| 4 | Screw M3 × 10 mm | Socket head (DIN 912 / ISO 4762) or pan head, no countersunk ones. No nuts or inserts |
| | Glue | For the end strip |

## Scanners

| Qty | Part | Details |
|---|---|---|
| 6 | Seeed Studio XIAO ESP32-C5 | No GPS, SD card or display needed |
| 6 | Cable U.FL to SMA female | Bulkhead type with nut, 10 to 15 cm. Must say U.FL, IPEX1 or MHF1, MHF4 is smaller |
| 6 | Antenna, SMA male | Rod antenna for 2.4 **and** 5 GHz. Not RP-SMA |

Never power a scanner without its antenna.

## Power for the scanners

Building the scanners into their box is not finished, so this part may still change. All six together should stay below
1 A at 5 V. That is calculated, not measured, so connect one scanner first and measure.

| Qty | Part | Details |
|---|---|---|
| 1 | LiPo cell, 3.7 V, 10,000 mAh | MakerFocus 9065115, with protection board and PH2.0 plug, 112 × 65 × 8.8 mm |
| 1 | 5 V module with IP5310 | Charges the cell and gives 5 V at its USB socket |
| 1 | Fuse and main switch | Between cell and module. *Open: models* |
| 1 | Plastic box | About 19 × 10 cm. Nothing is drilled yet |
| 1 | Perfboard | 88.9 × 52.1 mm, carries the scanners |

- The scanners get 5 V and GND at their **5V** and GND pins, never at the battery pads.
- The solder points **5V** and **IN−** of the module are inputs. Take the 5 V for the scanners from its USB socket.
- Check the polarity of the cell before you connect it. PH2.0 plugs are not all wired the same, and the wrong way round
  destroys the module.
- Charge with a plain 5 V, 1 A supply while the scanners are off, and have someone who knows LiPo cells check the wiring.
- Without a cell, each scanner also runs from its own USB-C socket.
