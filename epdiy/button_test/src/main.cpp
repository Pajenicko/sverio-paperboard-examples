#include <Arduino.h>
#include <esp_sleep.h>
#include <driver/rtc_io.h>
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

// Buttons (mapped: 8→12, 9→13, 6→10, 7→11)
#define BTN_1  12
#define BTN_2  13
#define BTN_3  10
#define BTN_4  11

static const gpio_num_t BTN_PINS[] = {
  (gpio_num_t)BTN_1, (gpio_num_t)BTN_2,
  (gpio_num_t)BTN_3, (gpio_num_t)BTN_4
};
static const int BTN_COUNT = 4;

static const uint64_t BTN_MASK = (1ULL << BTN_1) | (1ULL << BTN_2) |
                                 (1ULL << BTN_3) | (1ULL << BTN_4);

// epdiy state
static EpdiyHighlevelState hl;
static int dispWidth = 0, dispHeight = 0;

// RTC-persistent
#define MAX_EVENTS 20
struct WakeEvent { uint8_t btnIndex; uint32_t bootCount; };
static RTC_DATA_ATTR WakeEvent events[MAX_EVENTS];
static RTC_DATA_ATTR int      eventCount = 0;
static RTC_DATA_ATTR uint32_t bootCount  = 0;

static int  wakeBtn = -1;
static bool btnStates[4];

void checkError(enum EpdDrawError err)
{
  if (err != EPD_DRAW_SUCCESS) Serial.printf("EPD draw error: %X\n", err);
}

static void writeText(const char *text, int x, int y, uint8_t *fb, bool inv = false)
{
  EpdFontProperties p = epd_font_properties_default();
  if (inv) { p.bg_color = 15; p.fg_color = 15; }
  epd_write_string(&OpenSans16, text, &x, &y, fb, &p);
}

static void writeCentered(const char *text, int x, int y, uint8_t *fb, bool inv = false)
{
  EpdFontProperties p = epd_font_properties_default();
  p.flags = EPD_DRAW_ALIGN_CENTER;
  if (inv) { p.bg_color = 15; p.fg_color = 15; }
  epd_write_string(&OpenSans16, text, &x, &y, fb, &p);
}

// ---------------------------------------------------------------------------
// Render
// ---------------------------------------------------------------------------
static void renderDisplay()
{
  uint8_t *fb = epd_hl_get_framebuffer(&hl);
  memset(fb, 0xFF, epd_width() * epd_height() / 2);

  // Header
  EpdRect header = {0, 0, dispWidth, 50};
  epd_fill_rect(header, 0x00, fb);
  char title[64];
  snprintf(title, sizeof(title), "BUTTON TEST   boot #%lu   (wake=HIGH, pull-down)", bootCount);
  writeCentered(title, dispWidth / 2, 35, fb, true);

  // 4 button boxes
  int boxW = (dispWidth - 100) / 4;
  int boxH = 100;
  int boxY = 70;

  for (int i = 0; i < 4; i++) {
    int bx = 20 + i * (boxW + 20);
    bool isWake = (wakeBtn == i);
    bool pressed = btnStates[i];

    if (isWake || pressed) {
      epd_fill_rect({bx, boxY, boxW, boxH}, 0x00, fb);
    } else {
      epd_draw_hline(bx, boxY, boxW, 0x00, fb);
      epd_draw_hline(bx, boxY + boxH, boxW, 0x00, fb);
      epd_draw_vline(bx, boxY, boxH, 0x00, fb);
      epd_draw_vline(bx + boxW, boxY, boxH, 0x00, fb);
    }

    char buf[16];
    snprintf(buf, sizeof(buf), "BTN%d", i + 1);
    writeCentered(buf, bx + boxW / 2, boxY + 35, fb, isWake || pressed);
    snprintf(buf, sizeof(buf), "GPIO%d", (int)BTN_PINS[i]);
    writeCentered(buf, bx + boxW / 2, boxY + 60, fb, isWake || pressed);
    const char *st = isWake ? "WAKE" : (pressed ? "HIGH" : "low");
    writeCentered(st, bx + boxW / 2, boxY + 85, fb, isWake || pressed);
  }

  // Event history
  int y = boxY + boxH + 30;
  epd_draw_hline(20, y, dispWidth - 40, 0x00, fb);
  y += 30;

  snprintf(title, sizeof(title), "Wake history (%d events):", eventCount);
  writeText(title, 20, y, fb);
  y += 30;

  int startIdx = (eventCount > 12) ? eventCount - 12 : 0;
  for (int i = eventCount - 1; i >= startIdx; i--) {
    char line[64];
    snprintf(line, sizeof(line), "#%lu  BTN_%d (GPIO%d)",
             events[i].bootCount, events[i].btnIndex + 1,
             (int)BTN_PINS[events[i].btnIndex]);
    writeText(line, 20, y, fb);
    y += 30;
    if (y > dispHeight - 20) break;
  }

  if (eventCount == 0) {
    writeText("(first boot - no wake events yet)", 20, y, fb);
  }

  epd_poweron();
  epd_clear();
  checkError(epd_hl_update_screen(&hl, MODE_EPDIY_WHITE_TO_GL16, epd_ambient_temperature()));
  epd_poweroff();
}

// ---------------------------------------------------------------------------
// RTC wake config
// ---------------------------------------------------------------------------
static void configureRtcWake()
{
  for (int i = 0; i < BTN_COUNT; i++) {
    rtc_gpio_init(BTN_PINS[i]);
    rtc_gpio_set_direction(BTN_PINS[i], RTC_GPIO_MODE_INPUT_ONLY);
    rtc_gpio_pulldown_en(BTN_PINS[i]);
    rtc_gpio_pullup_dis(BTN_PINS[i]);
  }
  esp_sleep_enable_ext1_wakeup(BTN_MASK, ESP_EXT1_WAKEUP_ANY_HIGH);
}

// ---------------------------------------------------------------------------
// setup()
// ---------------------------------------------------------------------------
void setup()
{
  Serial.begin(115200);
  delay(500);
  bootCount++;

  Serial.println("\n========================================");
  Serial.printf("  BUTTON TEST - boot #%lu (Paperboard)\n", bootCount);
  Serial.println("  GPIO12/13/10/11, RTC pull-down, wake=HIGH");
  Serial.println("========================================");

  for (int i = 0; i < BTN_COUNT; i++) pinMode((int)BTN_PINS[i], INPUT_PULLDOWN);
  delay(50);
  for (int i = 0; i < BTN_COUNT; i++) btnStates[i] = (digitalRead((int)BTN_PINS[i]) == HIGH);

  esp_sleep_wakeup_cause_t cause = esp_sleep_get_wakeup_cause();

  if (cause == ESP_SLEEP_WAKEUP_EXT1) {
    uint64_t wakeStatus = esp_sleep_get_ext1_wakeup_status();
    Serial.println("[WAKE] Button press!");
    for (int i = 0; i < BTN_COUNT; i++) {
      if (wakeStatus & (1ULL << (int)BTN_PINS[i])) {
        wakeBtn = i;
        Serial.printf("  >>> BTN_%d (GPIO%d) <<<\n", i + 1, (int)BTN_PINS[i]);
      }
    }
    if (wakeBtn >= 0 && eventCount < MAX_EVENTS) {
      events[eventCount].btnIndex = wakeBtn;
      events[eventCount].bootCount = bootCount;
      eventCount++;
    }
  } else {
    Serial.println("[BOOT] First boot / reset");
    eventCount = 0;
  }

  Serial.println("Button states:");
  for (int i = 0; i < BTN_COUNT; i++)
    Serial.printf("  GPIO%d = %s %s\n", (int)BTN_PINS[i],
                  btnStates[i] ? "HIGH" : "LOW", (wakeBtn == i) ? "<-- WAKE" : "");

  delay(50);
  epd_init(&BOARD, &EPAPER_MODEL, EPD_LUT_64K);
  epd_set_vcom(VCOM_VOLTAGE);
  hl = epd_hl_init(WAVEFORM);
  epd_set_rotation(EPD_ROT_LANDSCAPE);
  dispWidth = epd_rotated_display_width();
  dispHeight = epd_rotated_display_height();

  renderDisplay();
  Serial.println("[OK] Display updated");

  // Wait for release
  Serial.print("Waiting for release...");
  bool done = false;
  while (!done) {
    done = true;
    for (int i = 0; i < BTN_COUNT; i++)
      if (digitalRead((int)BTN_PINS[i]) == HIGH) { done = false; break; }
    delay(50);
  }
  delay(100);
  Serial.println(" OK");

  configureRtcWake();
  Serial.println("Sleeping... press any button.\n");
  Serial.flush();
  delay(100);
  esp_deep_sleep_start();
}

void loop() {}
