#include <Arduino.h>
#include <SPI.h>
#include <driver/adc.h>

#include <GxEPD2_4C.h>
#include <gfxfont.h>

#include "fonts/OpenSansSB_14px.h"
#include "fonts/OpenSansSB_16px.h"
#include "fonts/OpenSansSB_18px.h"

// ---------------------------------------------------------------------------
// Pin definitions (SVERIO_PAPERBOARD_SPI)
// ---------------------------------------------------------------------------
#define ENABLE_BATTERY  2
#define VBAT_PIN        ADC1_CHANNEL_0  // GPIO1 on ESP32-S3

// Calibration: linear regression from measured raw ADC vs actual mV
// mV = CAL_SLOPE * raw + CAL_INTERCEPT  (R²=0.9946, max error ~40 mV)
#define CAL_SLOPE       4.20f
#define CAL_INTERCEPT   623.0f

// Display SPI (HSPI)
#define PIN_SS       12
#define PIN_DC       13
#define PIN_RST      14
#define PIN_BUSY     21
#define PIN_SPI_MOSI 10
#define PIN_SPI_CLK  11
#define PIN_SPI_MISO -1
#define PIN_SPI_SS   PIN_SS

#define ePaperPowerPin 41
#define BOARD_MAX_PAGE_BUFFER_SIZE (48 * 1024)
#define DISPLAY_WIDTH  648
#define DISPLAY_HEIGHT 480

// ---------------------------------------------------------------------------
// Display
// ---------------------------------------------------------------------------
static SPIClass displaySPI(HSPI);

#define CALC_PAGE_HEIGHT(h, w, bpp) \
  (((BOARD_MAX_PAGE_BUFFER_SIZE * 8) / ((w) * (bpp)) >= (h)) \
     ? (h) \
     : ((BOARD_MAX_PAGE_BUFFER_SIZE * 8) / ((w) * (bpp))))

GxEPD2_4C<GxEPD2_583c_GDEY0583F41,
           CALC_PAGE_HEIGHT(GxEPD2_583c_GDEY0583F41::HEIGHT,
                            GxEPD2_583c_GDEY0583F41::WIDTH, 4)>
  epd(GxEPD2_583c_GDEY0583F41(PIN_SS, PIN_DC, PIN_RST, PIN_BUSY));

// ---------------------------------------------------------------------------
// Battery measurement - calibrated linear approximation
// ---------------------------------------------------------------------------
struct BatteryReading {
  float    voltage;    // calibrated voltage in V
  uint32_t rawAvg;     // averaged raw ADC value
  uint32_t millivolts; // calibrated mV (from linear fit)
};

static BatteryReading readBattery()
{
  adc1_config_width(ADC_WIDTH_BIT_12);
  adc1_config_channel_atten(VBAT_PIN, ADC_ATTEN_DB_12);

  // Enable measurement path via PMOS gate
  pinMode(ENABLE_BATTERY, OUTPUT);
  digitalWrite(ENABLE_BATTERY, HIGH);
  delay(200);

  // Take multiple samples for stability
  uint32_t rawSum = 0;
  const int samples = 16;
  for (int i = 0; i < samples; i++) {
    rawSum += adc1_get_raw(VBAT_PIN);
    delay(5);
  }

  // Disable measurement path
  digitalWrite(ENABLE_BATTERY, LOW);

  BatteryReading r;
  r.rawAvg = rawSum / samples;
  r.millivolts = (uint32_t)(CAL_SLOPE * r.rawAvg + CAL_INTERCEPT);
  r.voltage = r.millivolts / 1000.0f;
  return r;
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
// Draw a battery icon
// ---------------------------------------------------------------------------
static void drawBatteryIcon(int x, int y, int w, int h, float voltage)
{
  // Battery percentage estimate (3.0V = 0%, 4.2V = 100%)
  float pct = (voltage - 3.0f) / (4.2f - 3.0f) * 100.0f;
  if (pct < 0) pct = 0;
  if (pct > 100) pct = 100;

  // Battery body outline
  epd.drawRect(x, y, w, h, GxEPD_BLACK);
  // Battery tip
  int tipW = 8, tipH = h / 3;
  epd.fillRect(x + w, y + (h - tipH) / 2, tipW, tipH, GxEPD_BLACK);

  // Fill level
  int innerMargin = 3;
  int fillW = (int)((w - 2 * innerMargin) * pct / 100.0f);
  uint16_t fillColor = (pct < 20) ? GxEPD_RED : GxEPD_BLACK;
  if (fillW > 0) {
    epd.fillRect(x + innerMargin, y + innerMargin,
                 fillW, h - 2 * innerMargin, fillColor);
  }
}

// ---------------------------------------------------------------------------
// Render
// ---------------------------------------------------------------------------
static void renderDisplay(float voltage, uint32_t rawAvg, uint32_t millivolts)
{
  const int LEFT = 10;
  float pct = (voltage - 3.0f) / (4.2f - 3.0f) * 100.0f;
  if (pct < 0) pct = 0;
  if (pct > 100) pct = 100;

  epd.setFullWindow();
  epd.firstPage();
  do {
    epd.fillScreen(GxEPD_WHITE);

    // Title bar
    epd.fillRect(0, 0, DISPLAY_WIDTH, 28, GxEPD_BLACK);
    epd.setFont(&OpenSansSB_16px);
    epd.setTextColor(GxEPD_WHITE);
    epd.setCursor(LEFT, 20);
    epd.print("BATTERY VOLTAGE TEST   (SVERIO Paperboard SPI)");

    int y = 60;

    // Big battery icon
    drawBatteryIcon(LEFT, y, 200, 80, voltage);

    // Voltage in large text
    epd.setFont(&OpenSansSB_18px);
    epd.setTextColor(GxEPD_BLACK);
    char buf[32];
    snprintf(buf, sizeof(buf), "%.3f V", voltage);
    epd.setCursor(230, y + 35);
    epd.print(buf);

    // Percentage
    snprintf(buf, sizeof(buf), "%.0f %%", pct);
    epd.setCursor(230, y + 65);
    if (pct < 20) epd.setTextColor(GxEPD_RED);
    epd.print(buf);
    epd.setTextColor(GxEPD_BLACK);

    y += 110;

    // Details section
    epd.drawLine(LEFT, y, DISPLAY_WIDTH - LEFT, y, GxEPD_BLACK);
    y += 24;

    epd.setFont(&OpenSansSB_14px);

    snprintf(buf, sizeof(buf), "ADC raw (avg 16x):  %lu", rawAvg);
    epd.setCursor(LEFT, y);
    epd.print(buf);
    y += 24;

    snprintf(buf, sizeof(buf), "Calibrated:         %lu mV", millivolts);
    epd.setCursor(LEFT, y);
    epd.print(buf);
    y += 24;

    snprintf(buf, sizeof(buf), "Calibration:        mV = %.2f * raw + %.0f", CAL_SLOPE, CAL_INTERCEPT);
    epd.setCursor(LEFT, y);
    epd.print(buf);
    y += 24;

    snprintf(buf, sizeof(buf), "Enable pin:         GPIO%d", ENABLE_BATTERY);
    epd.setCursor(LEFT, y);
    epd.print(buf);
    y += 24;

    snprintf(buf, sizeof(buf), "ADC channel:        ADC1_GPIO1");
    epd.setCursor(LEFT, y);
    epd.print(buf);
    y += 36;

    // Voltage bar graph
    epd.drawLine(LEFT, y - 12, DISPLAY_WIDTH - LEFT, y - 12, GxEPD_BLACK);
    epd.setFont(&OpenSansSB_16px);
    epd.setCursor(LEFT, y);
    epd.print("Voltage range:");
    y += 20;

    int barX = LEFT;
    int barW = DISPLAY_WIDTH - 2 * LEFT;
    int barH = 30;

    // Background bar with scale marks
    epd.drawRect(barX, y, barW, barH, GxEPD_BLACK);

    // Scale: 2.5V to 4.5V
    float vMin = 2.5f, vMax = 4.5f;
    float fillPct = (voltage - vMin) / (vMax - vMin);
    if (fillPct < 0) fillPct = 0;
    if (fillPct > 1) fillPct = 1;
    int fillBarW = (int)((barW - 4) * fillPct);

    uint16_t barColor = (pct < 20) ? GxEPD_RED : GxEPD_BLACK;
    if (fillBarW > 0) {
      epd.fillRect(barX + 2, y + 2, fillBarW, barH - 4, barColor);
    }

    // Scale labels
    y += barH + 16;
    epd.setFont(&OpenSansSB_14px);
    epd.setCursor(barX, y);
    epd.print("2.5V");

    // Mark 3.0V (empty)
    int mark3 = barX + (int)(barW * (3.0f - vMin) / (vMax - vMin));
    epd.setCursor(mark3 - 10, y);
    epd.setTextColor(GxEPD_RED);
    epd.print("3.0V");
    epd.setTextColor(GxEPD_BLACK);

    // Mark 4.2V (full)
    int mark42 = barX + (int)(barW * (4.2f - vMin) / (vMax - vMin));
    epd.setCursor(mark42 - 10, y);
    epd.print("4.2V");

    epd.setCursor(barX + barW - 30, y);
    epd.print("4.5V");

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
  Serial.println("  BATTERY VOLTAGE TEST");
  Serial.println("  SVERIO Paperboard SPI");
  Serial.println("  ADC1_GPIO1, enable GPIO2");
  Serial.println("========================================");

  // Measure battery voltage
  BatteryReading bat = readBattery();

  float pct = (bat.voltage - 3.0f) / (4.2f - 3.0f) * 100.0f;
  if (pct < 0) pct = 0;
  if (pct > 100) pct = 100;

  Serial.printf("  ADC raw (avg 16x): %lu\n", bat.rawAvg);
  Serial.printf("  Calibrated:        %lu mV\n", bat.millivolts);
  Serial.printf("  Voltage:           %.3f V\n", bat.voltage);
  Serial.printf("  Battery:           %.0f %%\n", pct);

  // Show on display
  Serial.println("\n[..] Rendering display...");
  ePaperPowerOn();
  initDisplay();
  renderDisplay(bat.voltage, bat.rawAvg, bat.millivolts);
  digitalWrite(ePaperPowerPin, HIGH);
  Serial.println("[OK] Display updated");

  // Deep sleep for 60 seconds, then re-measure
  Serial.println("Entering deep sleep for 60s...\n");
  Serial.flush();
  delay(100);

  esp_sleep_enable_timer_wakeup(60 * 1000000ULL);
  esp_deep_sleep_start();
}

void loop() {}
