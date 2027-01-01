# Case for the Nest

![Front and back of the case with the GPS antenna](../docs/nest-case.jpg)

*Computer rendering from the STL files, the antenna is simplified.*

A printed case for the CYD and the GPS module. It is 113 × 65 × 17 mm, yellow in front and black behind, with an SMA
socket for the GPS antenna at the top. The scanners do not go into it. All other parts are in the [parts list](../BOM.md).

> **This version has not been printed yet.** An earlier version was printed and fits the CYD and the GPS module. Since
> then the lettering, grips, grooves, GPS windows and cable duct have changed. They were only checked on the computer,
> so have someone with printing experience look over the files and print the front first.

| Part | Files | Color | Walls | Filament |
|---|---|---|---|---|
| Front | [3MF](front.3mf), [STL](front.stl) | Yellow | 6 | about 25 g |
| Back | [3MF](back.3mf), [STL](back.stl) | Black | 5 | about 21 g |
| Display frame | [3MF](display-frame.3mf), [STL](display-frame.stl) | Black | 3 | about 3 g |
| End strip | [3MF](end-strip.3mf), [STL](end-strip.stl) | Black | 3 | under 1 g |

Print everything in PETG with 0.2 mm layers, **100 % infill and supports on**. The 3MF files already hold walls, infill and
supports. STL files hold no settings, so set them yourself. All files are in millimeters and lie the right way round.

Before putting it together, take the supports out of the four screw pockets in the back, and out of the SMA hole, the
openings and the engraved lines of the front.

## Does it fit your board?

It is made for the CYD ESP32-2432S028R with micro-USB **and** USB-C: board 86 × 50 mm, holes 78 × 42 mm apart. Other
versions of the board have their sockets elsewhere. The space for the GPS is made for a 14 × 16 mm ATGM336H board, 5.5 mm
high, with wires soldered on directly. A pin header does not fit.

## Putting it together

1. Solder the four wires to the GPS module and plug the small antenna connector onto it.
2. Put the SMA socket through the 6.6 mm hole in the front and tighten its nut. Hold the socket while you do, so that
   the cable does not twist.
3. Lay the display frame into the front and press the end strip into its recess next to the SMA socket. If it sits
   loose, add a drop of glue.
4. Put in the CYD and the GPS module, metal can down. Lay the wires into the duct in the back and plug them into **CN1**.
   Go by the labels on the board, because a similar connector sits next to it.
5. Switch it on before you close it and check that the GPS is found.
6. Close it with four M3 × 10 mm screws from behind. They cut their thread into the plastic, so start them straight and
   tighten them by hand only.

The SD card is reached from the side, **BOOT** and **RST** through two small holes in the back with a paper clip. Take the
antenna off for transport, it works as a lever on the case. The Waveshare Q25 is thicker than the case, so with it the
case does not lie flat on a table.

The case was designed for this project, in the style of the W.A.S.P. picture. It contains no files from other case models.
