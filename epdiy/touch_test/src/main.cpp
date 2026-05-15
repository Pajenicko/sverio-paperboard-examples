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

// TTP223 touch outputs (mapped: 7→11, 6→10) idle=HIGH, touch=LOW
#define TOUCH_1  11   // T1 pad
#define TOUCH_2  10   // T2 pad

static const gpio_num_t TOUCH_PINS[] = {(gpio_num_t)TOUCH_1, (gpio_num_t)TOUCH_2};
static const int TOUCH_COUNT = 2;
static const uint64_t TOUCH_MASK = (1ULL << TOUCH_1) | (1ULL << TOUCH_2);

// epdiy state
static EpdiyHighlevelState hl;
static int dispWidth = 0, dispHeight = 0;

// RTC-persistent
#define MAX_EVENTS 30
struct TouchEvent { uint8_t padIndex; uint32_t bootCount; };
static RTC_DATA_ATTR TouchEvent events[MAX_EVENTS];
static RTC_DATA_ATTR int       eventCount = 0;
static RTC_DATA_ATTR uint32_t  bootCount  = 0;
static RTC_DATA_ATTR uint32_t  t1Count    = 0;
static RTC_DATA_ATTR uint32_t  t2Count    = 0;

static int  wakePad = -1;
static bool touchStates[2];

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
  snprintf(title, sizeof(title), "TOUCH TEST  TTP223   boot #%lu   (Paperboard)", bootCount);
  writeCentered(title, dispWidth / 2, 35, fb, true);

  // Two touch boxes
  int boxW = (dispWidth - 60) / 2;
  int boxH = 120;
  int boxY = 70;

  for (int i = 0; i < 2; i++) {
    int bx = 20 + i * (boxW + 20);
    bool isWake  = (wakePad == i);
    bool touched = touchStates[i];

    if (isWake || touched) {
      epd_fill_rect({bx, boxY, boxW, boxH}, 0x00, fb);
    } else {
      epd_draw_hline(bx, boxY, boxW, 0x00, fb);
      epd_draw_hline(bx, boxY + boxH, boxW, 0x00, fb);
      epd_draw_vline(bx, boxY, boxH, 0x00, fb);
      epd_draw_vline(bx + boxW, boxY, boxH, 0x00, fb);
      // double border
      epd_draw_hline(bx+1, boxY+1, boxW-2, 0x00, fb);
      epd_draw_hline(bx+1, boxY+boxH-1, boxW-2, 0x00, fb);
      epd_draw_vline(bx+1, boxY+1, boxH-2, 0x00, fb);
      epd_draw_vline(bx+boxW-1, boxY+1, boxH-2, 0x00, fb);
    }

    char buf[32];
    bool inv = isWake || touched;

    snprintf(buf, sizeof(buf), "TOUCH %d", i + 1);
    writeCentered(buf, bx + boxW / 2, boxY + 35, fb, inv);

    snprintf(buf, sizeof(buf), "GPIO%d", (int)TOUCH_PINS[i]);
    writeCentered(buf, bx + boxW / 2, boxY + 60, fb, inv);

    const char *st = isWake ? "WAKE!" : (touched ? "TOUCHED" : "idle");
    writeCentered(st, bx + boxW / 2, boxY + 85, fb, inv);

    uint32_t cnt = (i == 0) ? t1Count : t2Count;
    snprintf(buf, sizeof(buf), "count: %lu", cnt);
    writeCentered(buf, bx + boxW / 2, boxY + 108, fb, inv);
  }

  // History
  int y = boxY + boxH + 25;
  epd_draw_hline(20, y, dispWidth - 40, 0x00, fb);
  y += 30;

  snprintf(title, sizeof(title), "Touch history  (T1: %lu  |  T2: %lu):", t1Count, t2Count);
  writeText(title, 20, y, fb);
  y += 30;

  int startIdx = (eventCount > 10) ? eventCount - 10 : 0;
  for (int i = eventCount - 1; i >= startIdx; i--) {
    char line[64];
    snprintf(line, sizeof(line), "#%lu  TOUCH_%d (GPIO%d)",
             events[i].bootCount, events[i].padIndex + 1,
             (int)TOUCH_PINS[events[i].padIndex]);
    writeText(line, 20, y, fb);
    y += 30;
    if (y > dispHeight - 20) break;
  }

  if (eventCount == 0) {
    writeText("(first boot - touch a pad to wake)", 20, y, fb);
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
  for (int i = 0; i < TOUCH_COUNT; i++) {
    rtc_gpio_init(TOUCH_PINS[i]);
    rtc_gpio_set_direction(TOUCH_PINS[i], RTC_GPIO_MODE_INPUT_ONLY);
    rtc_gpio_pulldown_dis(TOUCH_PINS[i]);  // TTP223 push-pull, no pull needed
    rtc_gpio_pullup_dis(TOUCH_PINS[i]);
  }
  esp_sleep_enable_ext1_wakeup(TOUCH_MASK, ESP_EXT1_WAKEUP_ANY_LOW);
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
  Serial.printf("  TOUCH TEST - TTP223 - boot #%lu (Paperboard)\n", bootCount);
  Serial.println("  T1=GPIO11  T2=GPIO10  idle=HIGH, touch=LOW");
  Serial.println("========================================");

  for (int i = 0; i < TOUCH_COUNT; i++) pinMode((int)TOUCH_PINS[i], INPUT);
  delay(50);
  for (int i = 0; i < TOUCH_COUNT; i++) touchStates[i] = (digitalRead((int)TOUCH_PINS[i]) == LOW);

  esp_sleep_wakeup_cause_t cause = esp_sleep_get_wakeup_cause();

  if (cause == ESP_SLEEP_WAKEUP_EXT1) {
    uint64_t wakeStatus = esp_sleep_get_ext1_wakeup_status();
    Serial.println("[WAKE] Touch detected!");
    for (int i = 0; i < TOUCH_COUNT; i++) {
      if (wakeStatus & (1ULL << (int)TOUCH_PINS[i])) {
        wakePad = i;
        Serial.printf("  >>> TOUCH_%d (GPIO%d) <<<\n", i + 1, (int)TOUCH_PINS[i]);
      }
    }
    if (wakePad == 0) t1Count++;
    if (wakePad == 1) t2Count++;
    if (wakePad >= 0 && eventCount < MAX_EVENTS) {
      events[eventCount].padIndex = wakePad;
      events[eventCount].bootCount = bootCount;
      eventCount++;
    }
  } else {
    Serial.println("[BOOT] First boot / reset");
    t1Count = 0; t2Count = 0; eventCount = 0;
  }

  Serial.printf("T1(GPIO11)=%s  T2(GPIO10)=%s\n",
                touchStates[0] ? "TOUCHED" : "idle",
                touchStates[1] ? "TOUCHED" : "idle");

  delay(50);
  epd_init(&BOARD, &EPAPER_MODEL, EPD_LUT_64K);
  epd_set_vcom(VCOM_VOLTAGE);
  hl = epd_hl_init(WAVEFORM);
  epd_set_rotation(EPD_ROT_LANDSCAPE);
  dispWidth = epd_rotated_display_width();
  dispHeight = epd_rotated_display_height();

  renderDisplay();
  Serial.println("[OK] Display updated");

  // Wait for release (both pins HIGH)
  Serial.print("Waiting for release...");
  while (digitalRead((int)TOUCH_PINS[0]) == LOW ||
         digitalRead((int)TOUCH_PINS[1]) == LOW) delay(50);
  delay(200);
  Serial.println(" OK");

  configureRtcWake();
  Serial.println("Sleeping... touch to wake.\n");
  Serial.flush();
  delay(100);
  esp_deep_sleep_start();
}

void loop() {}
