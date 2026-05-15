#include <Arduino.h>
#include <SPI.h>
#include <SD.h>
#include <FS.h>

#include <GxEPD2_4C.h>
#include <gfxfont.h>

#include "config.h"
#include "fonts/OpenSansSB_12px.h"
#include "fonts/OpenSansSB_14px.h"
#include "fonts/OpenSansSB_16px.h"
#include "fonts/OpenSansSB_18px.h"

// ---------------------------------------------------------------------------
// SPI buses
// ---------------------------------------------------------------------------
static SPIClass displaySPI(HSPI);
static SPIClass sdSPI(FSPI);

// ---------------------------------------------------------------------------
// Display  (GDEY0583F41 – 4-color ACeP, 648x480)
// ---------------------------------------------------------------------------
#define CALC_PAGE_HEIGHT(h, w, bpp) \
  (((BOARD_MAX_PAGE_BUFFER_SIZE * 8) / ((w) * (bpp)) >= (h)) \
     ? (h) \
     : ((BOARD_MAX_PAGE_BUFFER_SIZE * 8) / ((w) * (bpp))))

GxEPD2_4C<GxEPD2_583c_GDEY0583F41,
           CALC_PAGE_HEIGHT(GxEPD2_583c_GDEY0583F41::HEIGHT,
                            GxEPD2_583c_GDEY0583F41::WIDTH, 4)>
  epd(GxEPD2_583c_GDEY0583F41(PIN_SS, PIN_DC, PIN_RST, PIN_BUSY));

// ---------------------------------------------------------------------------
// Tree data
// ---------------------------------------------------------------------------
static constexpr int LINE_HEIGHT = 16;
static constexpr int LEFT_MARGIN = 8;
static constexpr int TOP_MARGIN  = 36;
static constexpr int INDENT_PX   = 14;
static constexpr int MAX_LINES   = (DISPLAY_HEIGHT - TOP_MARGIN) / LINE_HEIGHT;

static int totalEntries = 0;

struct TreeLine {
  int  depth;
  char name[64];
  bool isDir;
};
static TreeLine *treeLines = nullptr;

// ---------------------------------------------------------------------------
// Collect directory tree (recursive)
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
// Display helpers
// ---------------------------------------------------------------------------
static void ePaperPowerOn()
{
  pinMode(ePaperPowerPin, OUTPUT);
  digitalWrite(ePaperPowerPin, LOW);
  delay(500);
}

static void initDisplay()
{
  displaySPI.begin(PIN_SPI_CLK, PIN_SPI_MISO, PIN_SPI_MOSI, PIN_SPI_SS);
  epd.epd2.selectSPI(displaySPI, SPISettings(4000000, MSBFIRST, SPI_MODE0));
  epd.init(115200, false, 2, false);
  epd.setRotation(2);
  epd.setTextWrap(false);
}

// ---------------------------------------------------------------------------
// Render "no card" screen
// ---------------------------------------------------------------------------
static void renderNoCard()
{
  epd.setFullWindow();
  epd.firstPage();
  do {
    epd.fillScreen(GxEPD_WHITE);

    epd.fillRect(0, 0, DISPLAY_WIDTH, 28, GxEPD_BLACK);
    epd.setFont(&OpenSansSB_16px);
    epd.setTextColor(GxEPD_WHITE);
    epd.setCursor(LEFT_MARGIN, 20);
    epd.print("SD CARD TEST");

    epd.setFont(&OpenSansSB_18px);
    epd.setTextColor(GxEPD_RED);
    int16_t x1, y1; uint16_t w, h;
    const char *msg = "SD card not detected!";
    epd.getTextBounds(msg, 0, 0, &x1, &y1, &w, &h);
    epd.setCursor((DISPLAY_WIDTH - w) / 2, DISPLAY_HEIGHT / 2);
    epd.print(msg);

  } while (epd.nextPage());
}

// ---------------------------------------------------------------------------
// Render tree
// ---------------------------------------------------------------------------
static void renderTree(uint64_t cardSize)
{
  epd.setFullWindow();
  epd.firstPage();
  do {
    epd.fillScreen(GxEPD_WHITE);

    // Title bar
    epd.fillRect(0, 0, DISPLAY_WIDTH, 28, GxEPD_BLACK);
    epd.setFont(&OpenSansSB_16px);
    epd.setTextColor(GxEPD_WHITE);
    epd.setCursor(LEFT_MARGIN, 20);

    char title[64];
    float sizeMB = cardSize / (1024.0 * 1024.0);
    if (sizeMB > 1024)
      snprintf(title, sizeof(title), "SD CARD  %.1f GB  |  %d entries", sizeMB / 1024.0, totalEntries);
    else
      snprintf(title, sizeof(title), "SD CARD  %.0f MB  |  %d entries", sizeMB, totalEntries);
    epd.print(title);

    // Tree lines
    epd.setTextColor(GxEPD_BLACK);
    for (int i = 0; i < totalEntries && i < MAX_LINES - 1; i++) {
      TreeLine &tl = treeLines[i];
      int y = TOP_MARGIN + i * LINE_HEIGHT + 12;
      int x = LEFT_MARGIN + tl.depth * INDENT_PX;

      epd.setFont(tl.isDir ? &OpenSansSB_14px : &OpenSansSB_12px);
      epd.setTextColor(GxEPD_BLACK);
      epd.setCursor(x, y);

      if (tl.depth > 0) epd.print(tl.isDir ? "> " : "- ");
      if (tl.isDir) {
        epd.print("["); epd.print(tl.name); epd.print("]");
      } else {
        epd.print(tl.name);
      }
    }

    if (totalEntries >= MAX_LINES - 2) {
      epd.setFont(&OpenSansSB_12px);
      epd.setTextColor(GxEPD_RED);
      epd.setCursor(LEFT_MARGIN, TOP_MARGIN + (MAX_LINES - 1) * LINE_HEIGHT + 12);
      epd.print("... (more entries, display full)");
    }

  } while (epd.nextPage());
}

// ---------------------------------------------------------------------------
// setup()
// ---------------------------------------------------------------------------
void setup()
{
  Serial.begin(115200);
  delay(500);
  Serial.println("\n========================================");
  Serial.println("  SD CARD TEST - Sverio Paperboard");
  Serial.println("========================================");

  treeLines = (TreeLine *)ps_malloc(MAX_LINES * sizeof(TreeLine));
  if (!treeLines) treeLines = (TreeLine *)malloc(MAX_LINES * sizeof(TreeLine));

  // Display
  ePaperPowerOn();
  initDisplay();
  Serial.println("[OK] Display initialized");

  // SD card
  sdSPI.begin(SD_SPI_SCK, SD_SPI_MISO, SD_SPI_MOSI, SD_SPI_CS);

  if (!SD.begin(SD_SPI_CS, sdSPI, 4000000)) {
    Serial.println("[FAIL] SD card not detected");
    renderNoCard();
    digitalWrite(ePaperPowerPin, HIGH);
    return;
  }

  uint8_t cardType = SD.cardType();
  uint64_t cardSize = SD.cardSize();
  const char *typeStr = cardType == CARD_SDHC ? "SDHC" : cardType == CARD_SD ? "SD" : "MMC";
  Serial.printf("[OK] SD: %s, %.1f MB\n", typeStr, cardSize / (1024.0 * 1024.0));

  collectTree(SD, "/", 0);
  Serial.printf("[OK] %d entries\n", totalEntries);

  for (int i = 0; i < totalEntries; i++) {
    TreeLine &tl = treeLines[i];
    for (int d = 0; d < tl.depth; d++) Serial.print("  ");
    Serial.printf("%s%s\n", tl.isDir ? "[D] " : "    ", tl.name);
  }

  renderTree(cardSize);
  Serial.println("[OK] Display updated");

  SD.end();
  digitalWrite(ePaperPowerPin, HIGH);
  Serial.println("Done.");
}

void loop()
{
  delay(10000);
}
