#pragma once

// CYD ESP32-2432S028R
// ILI9341 alternative driver
// Hardware reference configuration.

#define ILI9341_2_DRIVER

#define TFT_WIDTH 240
#define TFT_HEIGHT 320

#define TFT_MISO 12
#define TFT_MOSI 13
#define TFT_SCLK 14
#define TFT_CS   15
#define TFT_DC    2
#define TFT_RST  -1

#define TFT_BL 21
#define TFT_BACKLIGHT_ON HIGH

#define USE_HSPI_PORT

#define SPI_FREQUENCY 55000000

#define LOAD_GLCD
#define LOAD_FONT2
