#include <Arduino.h>
#include <SPI.h>
#include <esp_sleep.h>
#include <driver/rtc_io.h>

#include <GxEPD2_4C.h>
#include <gfxfont.h>

#include "fonts/OpenSansSB_12px.h"
#include "fonts/OpenSansSB_14px.h"
#include "fonts/OpenSansSB_16px.h"
#include "fonts/OpenSansSB_18px.h"

// ---------------------------------------------------------------------------
// Touch pins - TTP223 outputs (inverted: idle=HIGH, touch=LOW)
// ---------------------------------------------------------------------------
#define TOUCH_1  7   // GPIO6 - U2 TTP223 OUT (T1 pad)
#define TOUCH_2  6   // GPIO7 - U3 TTP223 OUT (T2 pad)

static const gpio_num_t TOUCH_PINS[] = {(gpio_num_t)TOUCH_1, (gpio_num_t)TOUCH_2};
static const int TOUCH_COUNT = 2;
static const uint64_t TOUCH_MASK = (1ULL << TOUCH_1) | (1ULL << TOUCH_2);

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
// RTC-persistent state
// ---------------------------------------------------------------------------
#define MAX_EVENTS 30

struct TouchEvent {
  uint8_t  padIndex;
  uint32_t bootCount;
};

static RTC_DATA_ATTR TouchEvent events[MAX_EVENTS];
static RTC_DATA_ATTR int       eventCount = 0;
static RTC_DATA_ATTR uint32_t  bootCount  = 0;
static RTC_DATA_ATTR uint32_t  t1Count    = 0;
static RTC_DATA_ATTR uint32_t  t2Count    = 0;

static int  wakePad = -1;
static bool touchStates[2];  // true = touched (pin LOW)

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
// Render
// ---------------------------------------------------------------------------
static void renderDisplay()
{
  const int LEFT = 10;

  epd.setFullWindow();
  epd.firstPage();
  do {
    epd.fillScreen(GxEPD_WHITE);

    // Title bar
    epd.fillRect(0, 0, DISPLAY_WIDTH, 28, GxEPD_BLACK);
    epd.setFont(&OpenSansSB_16px);
    epd.setTextColor(GxEPD_WHITE);
    epd.setCursor(LEFT, 20);
    char title[64];
    snprintf(title, sizeof(title), "TOUCH TEST  TTP223   boot #%lu", bootCount);
    epd.print(title);

    // Two touch pad boxes
    int padW = (DISPLAY_WIDTH - 30) / 2;
    int padH = 140;
    int padY = 44;

    for (int i = 0; i < 2; i++) {
      int x = LEFT + i * (padW + 10);
      bool isWake  = (wakePad == i);
      bool touched = touchStates[i];

      if (isWake) {
        epd.fillRect(x, padY, padW, padH, GxEPD_RED);
        epd.setTextColor(GxEPD_WHITE);
      } else if (touched) {
        epd.fillRect(x, padY, padW, padH, GxEPD_BLACK);
        epd.setTextColor(GxEPD_WHITE);
      } else {
        epd.drawRect(x, padY, padW, padH, GxEPD_BLACK);
        epd.drawRect(x + 1, padY + 1, padW - 2, padH - 2, GxEPD_BLACK);
        epd.setTextColor(GxEPD_BLACK);
      }

      int16_t x1, y1; uint16_t tw, th;
      char buf[32];

      epd.setFont(&OpenSansSB_18px);
      snprintf(buf, sizeof(buf), "TOUCH %d", i + 1);
      epd.getTextBounds(buf, 0, 0, &x1, &y1, &tw, &th);
      epd.setCursor(x + (padW - tw) / 2, padY + 40);
      epd.print(buf);

      epd.setFont(&OpenSansSB_14px);
      snprintf(buf, sizeof(buf), "GPIO%d", (int)TOUCH_PINS[i]);
      epd.getTextBounds(buf, 0, 0, &x1, &y1, &tw, &th);
      epd.setCursor(x + (padW - tw) / 2, padY + 65);
      epd.print(buf);

      epd.setFont(&OpenSansSB_16px);
      const char *status = isWake ? "WAKE!" : (touched ? "TOUCHED" : "idle");
      epd.getTextBounds(status, 0, 0, &x1, &y1, &tw, &th);
      epd.setCursor(x + (padW - tw) / 2, padY + 95);
      epd.print(status);

      epd.setFont(&OpenSansSB_12px);
      uint32_t cnt = (i == 0) ? t1Count : t2Count;
      snprintf(buf, sizeof(buf), "count: %lu", cnt);
      epd.getTextBounds(buf, 0, 0, &x1, &y1, &tw, &th);
      epd.setCursor(x + (padW - tw) / 2, padY + 118);
      epd.print(buf);
    }

    int y = padY + padH + 16;

    // Legend
    epd.setFont(&OpenSansSB_14px);
    epd.setTextColor(GxEPD_BLACK);
    epd.fillRect(LEFT, y - 10, 14, 14, GxEPD_RED);
    epd.setCursor(LEFT + 20, y);
    epd.print("= wake source");
    epd.fillRect(LEFT + 170, y - 10, 14, 14, GxEPD_BLACK);
    epd.setCursor(LEFT + 190, y);
    epd.print("= touched");
    epd.drawRect(LEFT + 330, y - 10, 14, 14, GxEPD_BLACK);
    epd.setCursor(LEFT + 350, y);
    epd.print("= idle");

    y += 24;
    epd.drawLine(LEFT, y, DISPLAY_WIDTH - LEFT, y, GxEPD_BLACK);
    y += 16;

    // Event history
    epd.setCursor(LEFT, y);
    snprintf(title, sizeof(title), "Touch history  (T1: %lu  |  T2: %lu):", t1Count, t2Count);
    epd.print(title);
    y += 22;

    int startIdx = (eventCount > 10) ? eventCount - 10 : 0;
    for (int i = eventCount - 1; i >= startIdx; i--) {
      char line[64];
      snprintf(line, sizeof(line), "#%lu  TOUCH_%d (GPIO%d)",
               events[i].bootCount, events[i].padIndex + 1,
               (int)TOUCH_PINS[events[i].padIndex]);
      epd.setCursor(LEFT, y);
      epd.setTextColor(i == eventCount - 1 ? GxEPD_RED : GxEPD_BLACK);
      epd.print(line);
      y += 20;
      if (y > DISPLAY_HEIGHT - 20) break;
    }

    if (eventCount == 0) {
      epd.setTextColor(GxEPD_BLACK);
      epd.setCursor(LEFT, y);
      epd.print("(first boot - touch a pad to wake)");
    }

  } while (epd.nextPage());
}

// ---------------------------------------------------------------------------
// Configure RTC GPIOs for deep sleep wake on LOW (touch = LOW)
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
  Serial.printf("  TOUCH TEST - TTP223 - boot #%lu\n", bootCount);
  Serial.println("  T1=GPIO6 (U2)  T2=GPIO7 (U3)");
  Serial.println("  Output: idle=HIGH, touch=LOW");
  Serial.println("========================================");

  // Read touch states (LOW = touched)
  for (int i = 0; i < TOUCH_COUNT; i++) {
    pinMode((int)TOUCH_PINS[i], INPUT);
  }
  delay(50);
  for (int i = 0; i < TOUCH_COUNT; i++) {
    touchStates[i] = (digitalRead((int)TOUCH_PINS[i]) == LOW);
  }

  // Wake reason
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
    t1Count = 0;
    t2Count = 0;
    eventCount = 0;
  }

  Serial.printf("T1(GPIO6)=%s  T2(GPIO7)=%s\n",
                touchStates[0] ? "TOUCHED" : "idle",
                touchStates[1] ? "TOUCHED" : "idle");
  Serial.printf("Counters: T1=%lu  T2=%lu\n", t1Count, t2Count);

  // Display
  Serial.println("[..] Rendering display...");
  ePaperPowerOn();
  initDisplay();
  renderDisplay();
  digitalWrite(ePaperPowerPin, HIGH);
  Serial.println("[OK] Display updated");

  // Wait for touch release (both pins back to HIGH)
  Serial.print("Waiting for release...");
  while (digitalRead((int)TOUCH_PINS[0]) == LOW ||
         digitalRead((int)TOUCH_PINS[1]) == LOW) {
    delay(50);
  }
  delay(200);
  Serial.println(" OK");

  // Deep sleep
  configureRtcWake();
  Serial.println("Sleeping... touch a pad to wake.\n");
  Serial.flush();
  delay(100);
  esp_deep_sleep_start();
}

void loop() {}
