#include <Arduino.h>
#include <driver/adc.h>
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

// ---------------------------------------------------------------------------
// Battery pin definitions (same HW as SPI variant)
// ---------------------------------------------------------------------------
#define ENABLE_BATTERY  2
#define VBAT_PIN        ADC1_CHANNEL_0  // GPIO1 on ESP32-S3

// Calibration: linear regression from measured raw ADC vs actual mV
// mV = CAL_SLOPE * raw + CAL_INTERCEPT  (R²=0.9956, max error ~34 mV)
#define CAL_SLOPE       4.27f
#define CAL_INTERCEPT   487.0f

// epdiy state
static EpdiyHighlevelState hl;
static int dispWidth = 0, dispHeight = 0;

// ---------------------------------------------------------------------------
// Display helpers
// ---------------------------------------------------------------------------
void checkError(enum EpdDrawError err)
{
  if (err != EPD_DRAW_SUCCESS) Serial.printf("EPD draw error: %X\n", err);
}

static void writeText(const char *text, int x, int y, uint8_t *fb)
{
  EpdFontProperties p = epd_font_properties_default();
  epd_write_string(&OpenSans16, text, &x, &y, fb, &p);
}

// ---------------------------------------------------------------------------
// Draw a battery icon (grayscale)
// ---------------------------------------------------------------------------
static void drawBatteryIcon(int x, int y, int w, int h, float voltage, uint8_t *fb)
{
  float pct = (voltage - 3.0f) / (4.2f - 3.0f) * 100.0f;
  if (pct < 0) pct = 0;
  if (pct > 100) pct = 100;

  // Battery body outline
  EpdRect body = {x, y, w, h};
  epd_draw_rect(body, 0x00, fb);
  EpdRect body2 = {x + 1, y + 1, w - 2, h - 2};
  epd_draw_rect(body2, 0x00, fb);

  // Battery tip
  int tipW = 10, tipH = h / 3;
  EpdRect tip = {x + w, y + (h - tipH) / 2, tipW, tipH};
  epd_fill_rect(tip, 0x00, fb);

  // Fill level
  int margin = 4;
  int fillW = (int)((w - 2 * margin) * pct / 100.0f);
  uint8_t fillGray = (pct < 20) ? 0x40 : 0x00;  // lighter gray for low battery
  if (fillW > 0) {
    EpdRect fill = {x + margin, y + margin, fillW, h - 2 * margin};
    epd_fill_rect(fill, fillGray, fb);
  }
}

// ---------------------------------------------------------------------------
// Draw a horizontal bar graph
// ---------------------------------------------------------------------------
static void drawBarGraph(int x, int y, int w, int h, float voltage, uint8_t *fb)
{
  float vMin = 2.5f, vMax = 4.5f;
  float fillPct = (voltage - vMin) / (vMax - vMin);
  if (fillPct < 0) fillPct = 0;
  if (fillPct > 1) fillPct = 1;

  // Outer rect
  EpdRect outer = {x, y, w, h};
  epd_draw_rect(outer, 0x00, fb);

  // Fill
  int fillW = (int)((w - 4) * fillPct);
  if (fillW > 0) {
    uint8_t gray = (voltage < 3.2f) ? 0x40 : 0x00;
    EpdRect fill = {x + 2, y + 2, fillW, h - 4};
    epd_fill_rect(fill, gray, fb);
  }

  // Scale marks at 3.0V, 3.5V, 4.0V, 4.2V
  float marks[] = {3.0f, 3.5f, 4.0f, 4.2f};
  for (int i = 0; i < 4; i++) {
    int mx = x + (int)(w * (marks[i] - vMin) / (vMax - vMin));
    EpdRect tick = {mx, y + h, 2, 8};
    epd_fill_rect(tick, 0x00, fb);

    char lbl[8];
    snprintf(lbl, sizeof(lbl), "%.1f", marks[i]);
    int lx = mx - 15, ly = y + h + 24;
    EpdFontProperties p = epd_font_properties_default();
    epd_write_string(&OpenSans16, lbl, &lx, &ly, fb, &p);
  }
}

// ---------------------------------------------------------------------------
// Render
// ---------------------------------------------------------------------------
static void renderDisplay(float voltage, uint32_t rawAvg, uint32_t millivolts)
{
  uint8_t *fb = epd_hl_get_framebuffer(&hl);
  memset(fb, 0xFF, dispWidth * dispHeight / 2);

  float pct = (voltage - 3.0f) / (4.2f - 3.0f) * 100.0f;
  if (pct < 0) pct = 0;
  if (pct > 100) pct = 100;

  const int LEFT = 20;
  int y = 40;
  char buf[64];

  // Header
  EpdRect header = {0, 0, dispWidth, 50};
  epd_fill_rect(header, 0x00, fb);
  {
    int tx = LEFT, ty = 36;
    EpdFontProperties p = epd_font_properties_default();
    p.bg_color = 15; p.fg_color = 15;
    epd_write_string(&OpenSans16, "BATTERY VOLTAGE TEST  (Paperboard parallel)", &tx, &ty, fb, &p);
  }

  y = 80;

  // Battery icon
  drawBatteryIcon(LEFT, y, 250, 100, voltage, fb);

  // Voltage text
  snprintf(buf, sizeof(buf), "%.3f V", voltage);
  {
    int tx = 300, ty = y + 45;
    writeText(buf, tx, ty, fb);
  }

  snprintf(buf, sizeof(buf), "%.0f %%", pct);
  {
    int tx = 300, ty = y + 80;
    writeText(buf, tx, ty, fb);
  }

  y += 130;

  // Separator
  EpdRect sep = {LEFT, y, dispWidth - 2 * LEFT, 2};
  epd_fill_rect(sep, 0x00, fb);
  y += 30;

  // Details
  snprintf(buf, sizeof(buf), "ADC raw (avg 16x):  %lu", rawAvg);
  writeText(buf, LEFT, y, fb); y += 36;

  snprintf(buf, sizeof(buf), "Calibrated:         %lu mV", millivolts);
  writeText(buf, LEFT, y, fb); y += 36;

  snprintf(buf, sizeof(buf), "Calibration:        mV = %.2f * raw + %.0f", CAL_SLOPE, CAL_INTERCEPT);
  writeText(buf, LEFT, y, fb); y += 36;

  snprintf(buf, sizeof(buf), "Enable pin:         GPIO%d", ENABLE_BATTERY);
  writeText(buf, LEFT, y, fb); y += 36;

  snprintf(buf, sizeof(buf), "ADC channel:        ADC1_GPIO1");
  writeText(buf, LEFT, y, fb); y += 46;

  // Bar graph
  EpdRect sep2 = {LEFT, y, dispWidth - 2 * LEFT, 2};
  epd_fill_rect(sep2, 0x00, fb);
  y += 20;

  writeText("Voltage range:", LEFT, y, fb);
  y += 30;

  drawBarGraph(LEFT, y, dispWidth - 2 * LEFT, 40, voltage, fb);

  // Clear display first, then render
  epd_poweron();
  epd_clear();
  checkError(epd_hl_update_screen(&hl, MODE_GC16, 25));
  epd_poweroff();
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
  Serial.println("  Paperboard parallel e-paper");
  Serial.println("  ADC1_GPIO1, enable GPIO2");
  Serial.println("========================================");

  // Init display
  epd_init(&BOARD, &ED060XC3, EPD_LUT_64K);
  hl = epd_hl_init(WAVEFORM);
  dispWidth = epd_width();
  dispHeight = epd_height();

  epd_set_vcom(VCOM_VOLTAGE);

  // Measure battery voltage
  adc1_config_width(ADC_WIDTH_BIT_12);
  adc1_config_channel_atten(VBAT_PIN, ADC_ATTEN_DB_12);

  pinMode(ENABLE_BATTERY, OUTPUT);
  digitalWrite(ENABLE_BATTERY, HIGH);
  delay(200);

  uint32_t rawSum = 0;
  const int samples = 16;
  for (int i = 0; i < samples; i++) {
    rawSum += adc1_get_raw(VBAT_PIN);
    delay(5);
  }

  digitalWrite(ENABLE_BATTERY, LOW);

  uint32_t rawAvg = rawSum / samples;
  uint32_t millivolts = (uint32_t)(CAL_SLOPE * rawAvg + CAL_INTERCEPT);
  float volt = millivolts / 1000.0f;

  float pct = (volt - 3.0f) / (4.2f - 3.0f) * 100.0f;
  if (pct < 0) pct = 0;
  if (pct > 100) pct = 100;

  Serial.printf("  ADC raw (avg %dx): %lu\n", samples, rawAvg);
  Serial.printf("  Calibrated:        %lu mV\n", millivolts);
  Serial.printf("  Voltage:           %.3f V\n", volt);
  Serial.printf("  Battery:           %.0f %%\n", pct);

  // Show on display
  Serial.println("\n[..] Rendering display...");
  renderDisplay(volt, rawAvg, millivolts);
  Serial.println("[OK] Display updated");

  // Deep sleep for 60 seconds, then re-measure
  Serial.println("Entering deep sleep for 60s...\n");
  Serial.flush();
  delay(100);

  esp_sleep_enable_timer_wakeup(60 * 1000000ULL);
  esp_deep_sleep_start();
}

void loop() {}
