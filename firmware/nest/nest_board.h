#pragma once

// ── Nest board selection ─────────────────────────────────────────────────────
// Default: ESP32-2432S028R (classic CYD, resistive XPT2046 touch).
// For the original W.A.S.P. board, uncomment the next line or build with
// -DWASP_BOARD_JC2432W328C.
//
// #define WASP_BOARD_JC2432W328C

#ifndef WASP_BOARD_JC2432W328C
#define WASP_BOARD_2432S028R
#endif

#ifdef WASP_BOARD_2432S028R

#define WASP_BOARD_NAME "ESP32-2432S028R"

// XPT2046 resistive touch. It sits on its own pins, and both free hardware SPI
// hosts are taken (display = HSPI, SD = VSPI), so it is driven in software.
#define TOUCH_XPT2046
#define TOUCH_CLK   25
#define TOUCH_MOSI  32
#define TOUCH_CS    33
#define TOUCH_MISO  39

// GPS on connector CN1: module TX -> IO22 or IO27, VCC -> 3.3V, GND -> GND.
// The Nest listens on both pins in turn until it hears the module, so swapped
// wires work too. The other pin goes to the module's RX. It is driven only once
// satellite systems were chosen under Setup > More > GPS.
#define NEST_GPS_RX      22
#define NEST_GPS_RX_ALT  27
#define NEST_GPS_BAUD  9600

#else

#define WASP_BOARD_NAME "JC2432W328C"

// CST820 capacitive touch on I²C. INT is GPIO 21, which conflicts with the TFT
// backlight, so touch is polled.
#define TOUCH_CST820
#define TOUCH_SDA   33
#define TOUCH_SCL   32
#define TOUCH_RST   25
#define CST820_ADDR 0x15

#endif
