#ifndef CONFIG_H
#define CONFIG_H

// ---- Display: GDEY0583F41 - 4C ACeP, 648x480, 5.83" ----
#define DISPLAY_WIDTH 648
#define DISPLAY_HEIGHT 480

// Display SPI pins (HSPI)
#define PIN_SS 12
#define PIN_DC 13
#define PIN_RST 14
#define PIN_BUSY 21
#define PIN_SPI_MOSI 10
#define PIN_SPI_CLK 11
#define PIN_SPI_MISO -1
#define PIN_SPI_SS PIN_SS

// ---- SD Card SPI pins (SPI1) ----
#define SD_SPI_CS   6
#define SD_SPI_MOSI 7
#define SD_SPI_SCK  8
#define SD_SPI_MISO 9

// ePaper power control (active LOW)
#define ePaperPowerPin 41

// Page buffer size for GxEPD2
#define BOARD_MAX_PAGE_BUFFER_SIZE (48 * 1024)

#endif // CONFIG_H
