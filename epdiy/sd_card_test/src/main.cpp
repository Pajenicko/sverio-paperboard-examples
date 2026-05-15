#include <Arduino.h>
#include <SPI.h>
#include <SD.h>
#include <FS.h>
#include <driver/i2c.h>
#include <epdiy.h>

#include "opensans16.h"

#define WAVEFORM EPD_BUILTIN_WAVEFORM
#define BOARD    sverio_paperboard_v1

#ifndef EPAPER_MODEL
  #define EPAPER_MODEL ED060XC3
#endif

#if (EPAPER_MODEL == ED060XC3)
  #define VCOM_VOLTAGE 100
#else
  #define VCOM_VOLTAGE 1500
#endif

// SD Card SPI pins (mapped: 6→10, 7→11, 8→12, 9→13)
#define SD_SPI_CS   10
#define SD_SPI_MOSI 11
#define SD_SPI_SCK  12
#define SD_SPI_MISO 13

// ---------------------------------------------------------------------------
// epdiy state
// ---------------------------------------------------------------------------
static EpdiyHighlevelState hl;
static int dispWidth  = 0;
static int dispHeight = 0;

static SPIClass sdSPI(FSPI);

// ---------------------------------------------------------------------------
// Tree data
// ---------------------------------------------------------------------------
static constexpr int MAX_LINES = 40;
static int totalEntries = 0;

struct TreeLine {
  int  depth;
  char name[64];
  bool isDir;
};
static TreeLine *treeLines = nullptr;

// ---------------------------------------------------------------------------
// Collect directory tree
// ---------------------------------------------------------------------------
static void collectTree(fs::FS &fs, const char *dirname, int depth)
{
  if (totalEntries >= MAX_LINES - 2) return;
  File root = fs.open(dirname);
  if (!root || !root.isDirectory()) return;

  File entry = root.openNextFile();
  while (entry && totalEntries < MAX_LINES - 2) {
    TreeLine &line = treeLines[totalEntries];
    line.depth = depth;
    line.isDir = entry.isDirectory();
    strncpy(line.name, entry.name(), sizeof(line.name) - 1);
    line.name[sizeof(line.name) - 1] = '\0';
    const char *slash = strrchr(line.name, '/');
    if (slash) memmove(line.name, slash + 1, strlen(slash + 1) + 1);
    totalEntries++;

    if (entry.isDirectory()) collectTree(fs, entry.path(), depth + 1);
    entry = root.openNextFile();
  }
}

// ---------------------------------------------------------------------------
// epdiy helpers
// ---------------------------------------------------------------------------
static void writeText(const char *text, int x, int y, uint8_t *fb, bool inverted = false)
{
  EpdFontProperties props = epd_font_properties_default();
  if (inverted) { props.bg_color = 15; props.fg_color = 15; }
  epd_write_string(&OpenSans16, text, &x, &y, fb, &props);
}

static void writeCentered(const char *text, int x, int y, uint8_t *fb, bool inverted = false)
{
  EpdFontProperties props = epd_font_properties_default();
  props.flags = EPD_DRAW_ALIGN_CENTER;
  if (inverted) { props.bg_color = 15; props.fg_color = 15; }
  epd_write_string(&OpenSans16, text, &x, &y, fb, &props);
}

void checkError(enum EpdDrawError err)
{
  if (err != EPD_DRAW_SUCCESS) Serial.printf("EPD draw error: %X\n", err);
}

static void updateDisplay(uint8_t *fb)
{
  epd_poweron();
  epd_clear();
  checkError(epd_hl_update_screen(&hl, MODE_EPDIY_WHITE_TO_GL16, epd_ambient_temperature()));
  epd_poweroff();
}

// ---------------------------------------------------------------------------
// Render no card
// ---------------------------------------------------------------------------
static void renderNoCard(uint8_t *fb)
{
  memset(fb, 0xFF, epd_width() * epd_height() / 2);
  EpdRect header = {0, 0, dispWidth, 50};
  epd_fill_rect(header, 0x00, fb);
  writeCentered("SD CARD TEST", dispWidth / 2, 35, fb, true);
  writeCentered("SD card not detected!", dispWidth / 2, dispHeight / 2, fb);
  char buf[64];
  snprintf(buf, sizeof(buf), "CS=%d  MOSI=%d  SCK=%d  MISO=%d",
           SD_SPI_CS, SD_SPI_MOSI, SD_SPI_SCK, SD_SPI_MISO);
  writeCentered(buf, dispWidth / 2, dispHeight / 2 + 40, fb);
  updateDisplay(fb);
}

// ---------------------------------------------------------------------------
// Render tree
// ---------------------------------------------------------------------------
static void renderTree(uint8_t *fb, uint64_t cardSize)
{
  memset(fb, 0xFF, epd_width() * epd_height() / 2);

  // Header
  EpdRect header = {0, 0, dispWidth, 50};
  epd_fill_rect(header, 0x00, fb);
  char title[80];
  float sizeMB = cardSize / (1024.0 * 1024.0);
  if (sizeMB > 1024)
    snprintf(title, sizeof(title), "SD CARD  %.1f GB  |  %d entries", sizeMB / 1024.0, totalEntries);
  else
    snprintf(title, sizeof(title), "SD CARD  %.0f MB  |  %d entries", sizeMB, totalEntries);
  writeCentered(title, dispWidth / 2, 35, fb, true);

  // Tree lines (OpenSans16 height ~36px, need 30px+ spacing)
  int lineH = 32;
  int y = 80;
  for (int i = 0; i < totalEntries && y < dispHeight - 30; i++) {
    TreeLine &tl = treeLines[i];
    int x = 20 + tl.depth * 20;
    char line[80];
    if (tl.isDir)
      snprintf(line, sizeof(line), "%s[%s]", tl.depth > 0 ? "> " : "", tl.name);
    else
      snprintf(line, sizeof(line), "%s%s", tl.depth > 0 ? "- " : "", tl.name);
    writeText(line, x, y, fb);
    y += lineH;
  }

  if (totalEntries >= MAX_LINES - 2) {
    writeText("... (more entries)", 20, y, fb);
  }

  updateDisplay(fb);
}

// ---------------------------------------------------------------------------
// setup()
// ---------------------------------------------------------------------------
void setup()
{
  Serial.begin(115200);
  delay(500);
  Serial.println("\n========================================");
  Serial.println("  SD CARD TEST - Paperboard (parallel)");
  Serial.println("========================================");

  treeLines = (TreeLine *)ps_malloc(MAX_LINES * sizeof(TreeLine));
  if (!treeLines) treeLines = (TreeLine *)malloc(MAX_LINES * sizeof(TreeLine));

  // Init display
  delay(50);
  epd_init(&BOARD, &EPAPER_MODEL, EPD_LUT_64K);
  epd_set_vcom(VCOM_VOLTAGE);
  hl = epd_hl_init(WAVEFORM);
  epd_set_rotation(EPD_ROT_LANDSCAPE);
  dispWidth = epd_rotated_display_width();
  dispHeight = epd_rotated_display_height();
  Serial.printf("[OK] Display: %dx%d\n", dispWidth, dispHeight);

  // I2C scan via ESP-IDF (epdiy owns I2C_NUM_0 on GPIO39/40)
  Serial.println("\n--- I2C BUS SCAN (GPIO39/40) ---");
  int found = 0;
  for (uint8_t addr = 1; addr < 127; addr++) {
    i2c_cmd_handle_t cmd = i2c_cmd_link_create();
    i2c_master_start(cmd);
    i2c_master_write_byte(cmd, (addr << 1) | I2C_MASTER_WRITE, true);
    i2c_master_stop(cmd);
    esp_err_t err = i2c_master_cmd_begin(I2C_NUM_0, cmd, 50 / portTICK_PERIOD_MS);
    i2c_cmd_link_delete(cmd);
    if (err == ESP_OK) {
      Serial.printf("  0x%02X", addr);
      if (addr == 0x20) Serial.print(" (PCA9555)");
      if (addr == 0x68) Serial.print(" (TPS65185? PCF8523?)");
      Serial.println();
      found++;
    }
  }
  Serial.printf("  Total: %d devices\n", found);
  Serial.println("--- END SCAN ---\n");

  uint8_t *fb = epd_hl_get_framebuffer(&hl);

  // SD card
  sdSPI.begin(SD_SPI_SCK, SD_SPI_MISO, SD_SPI_MOSI, SD_SPI_CS);

  if (!SD.begin(SD_SPI_CS, sdSPI, 4000000)) {
    Serial.println("[FAIL] SD card not detected");
    renderNoCard(fb);
    return;
  }

  uint64_t cardSize = SD.cardSize();
  const char *typeStr = SD.cardType() == CARD_SDHC ? "SDHC" : SD.cardType() == CARD_SD ? "SD" : "MMC";
  Serial.printf("[OK] SD: %s, %.1f MB\n", typeStr, cardSize / (1024.0 * 1024.0));

  collectTree(SD, "/", 0);
  Serial.printf("[OK] %d entries\n", totalEntries);

  for (int i = 0; i < totalEntries; i++) {
    TreeLine &tl = treeLines[i];
    for (int d = 0; d < tl.depth; d++) Serial.print("  ");
    Serial.printf("%s%s\n", tl.isDir ? "[D] " : "    ", tl.name);
  }

  renderTree(fb, cardSize);
  Serial.println("[OK] Display updated");
  SD.end();
}

void loop() { delay(10000); }
