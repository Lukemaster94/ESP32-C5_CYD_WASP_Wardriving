// TFT_eSPI User_Setup.h for the ESP32-2432S028R (classic CYD) with an ST7789
// panel — usually the version with both a micro-USB and a USB-C port.
#define ST7789_DRIVER
#define TFT_RGB_ORDER TFT_BGR
#define TFT_INVERSION_OFF
#define TFT_WIDTH  240
#define TFT_HEIGHT 320
#define TFT_MISO  12
#define TFT_MOSI  13
#define TFT_SCLK  14
#define TFT_CS    15
#define TFT_DC     2
#define TFT_RST   -1   // panel reset is tied to the ESP32 reset; GPIO 4 is the red LED
#define USE_HSPI_PORT  // TFT_eSPI defaults to VSPI, which the Nest uses for the SD card
#define LOAD_GLCD
#define LOAD_FONT2
#define LOAD_FONT4
#define SPI_FREQUENCY       40000000
#define SPI_READ_FREQUENCY  20000000
