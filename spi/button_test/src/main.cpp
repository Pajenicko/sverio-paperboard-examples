#include <Arduino.h>
#include <SPI.h>
#include <esp_sleep.h>
#include <driver/rtc_io.h>

#include <gfxfont.h>

// Choose display type via build flag: -D DISPLAY_BW for GDEW0583T8 (B/W)
// Default (no flag) = GDEY0583F41 (4-color)
#ifdef DISPLAY_BW
  #include <GxEPD2_BW.h>
  // B/W display has no red — use black as accent color
  #define ACCENT_COLOR GxEPD_BLACK
#else
  #include <GxEPD2_4C.h>
  #define ACCENT_COLOR GxEPD_RED
#endif

#include "fonts/OpenSansSB_14px.h"
#include "fonts/OpenSansSB_16px.h"
#include "fonts/OpenSansSB_18px.h"

// ---------------------------------------------------------------------------
// Pin definitions
// ---------------------------------------------------------------------------
// Buttons: active HIGH, internal RTC pull-down, wake on HIGH
#define BTN_1  8   // GPIO6
#define BTN_2  9   // GPIO7
#define BTN_3  6   // GPIO8
#define BTN_4  7   // GPIO9

static const gpio_num_t BTN_PINS[] = {
  (gpio_num_t)BTN_1, (gpio_num_t)BTN_2,
  (gpio_num_t)BTN_3, (gpio_num_t)BTN_4
};
static const int BTN_COUNT = 4;

static const uint64_t BTN_MASK = (1ULL << BTN_1) | (1ULL << BTN_2) |
                                 (1ULL << BTN_3) | (1ULL << BTN_4);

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

#ifdef DISPLAY_BW
GxEPD2_BW<GxEPD2_583_T8,
           CALC_PAGE_HEIGHT(GxEPD2_583_T8::HEIGHT,
                            GxEPD2_583_T8::WIDTH, 1)>
  epd(GxEPD2_583_T8(PIN_SS, PIN_DC, PIN_RST, PIN_BUSY));
#else
GxEPD2_4C<GxEPD2_583c_GDEY0583F41,
           CALC_PAGE_HEIGHT(GxEPD2_583c_GDEY0583F41::HEIGHT,
                            GxEPD2_583c_GDEY0583F41::WIDTH, 4)>
  epd(GxEPD2_583c_GDEY0583F41(PIN_SS, PIN_DC, PIN_RST, PIN_BUSY));
#endif

// ---------------------------------------------------------------------------
// RTC-persistent wake history
// ---------------------------------------------------------------------------
#define MAX_EVENTS 20

struct WakeEvent {
  uint8_t  btnIndex;
  uint32_t bootCount;
};

static RTC_DATA_ATTR WakeEvent events[MAX_EVENTS];
static RTC_DATA_ATTR int       eventCount = 0;
static RTC_DATA_ATTR uint32_t  bootCount  = 0;

static int  wakeBtn = -1;
static bool btnStates[4];  // true = pressed (HIGH)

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
    snprintf(title, sizeof(title), "BUTTON TEST   boot #%lu   (wake=HIGH, pull-down)", bootCount);
    epd.print(title);

    int y = 52;

    // 4 button boxes
    epd.setFont(&OpenSansSB_18px);
    int boxW = (DISPLAY_WIDTH - 50) / 4;
    int boxH = 80;
    int boxY = y;

    for (int i = 0; i < 4; i++) {
      int boxX = LEFT + i * (boxW + 10);
      bool isWake  = (wakeBtn == i);
      bool pressed = btnStates[i];

      if (isWake) {
        epd.fillRect(boxX, boxY, boxW, boxH, ACCENT_COLOR);
        epd.setTextColor(GxEPD_WHITE);
#ifdef DISPLAY_BW
        // On B/W display: draw inner white border to distinguish wake from pressed
        epd.drawRect(boxX + 3, boxY + 3, boxW - 6, boxH - 6, GxEPD_WHITE);
        epd.drawRect(boxX + 4, boxY + 4, boxW - 8, boxH - 8, GxEPD_WHITE);
#endif
      } else if (pressed) {
        epd.fillRect(boxX, boxY, boxW, boxH, GxEPD_BLACK);
        epd.setTextColor(GxEPD_WHITE);
      } else {
        epd.drawRect(boxX, boxY, boxW, boxH, GxEPD_BLACK);
        epd.setTextColor(GxEPD_BLACK);
      }

      char label[16];
      int16_t x1, y1; uint16_t tw, th;

      snprintf(label, sizeof(label), "BTN%d", i + 1);
      epd.getTextBounds(label, 0, 0, &x1, &y1, &tw, &th);
      epd.setCursor(boxX + (boxW - tw) / 2, boxY + 30);
      epd.print(label);

      epd.setFont(&OpenSansSB_14px);
      snprintf(label, sizeof(label), "GPIO%d", (int)BTN_PINS[i]);
      epd.getTextBounds(label, 0, 0, &x1, &y1, &tw, &th);
      epd.setCursor(boxX + (boxW - tw) / 2, boxY + 52);
      epd.print(label);

      const char *status = isWake ? "WAKE" : (pressed ? "HIGH" : "low");
      epd.getTextBounds(status, 0, 0, &x1, &y1, &tw, &th);
      epd.setCursor(boxX + (boxW - tw) / 2, boxY + 72);
      epd.print(status);

      epd.setFont(&OpenSansSB_18px);
    }

    y = boxY + boxH + 20;

    // Legend
    epd.setFont(&OpenSansSB_14px);
    epd.setTextColor(GxEPD_BLACK);
    epd.fillRect(LEFT, y - 10, 14, 14, ACCENT_COLOR);
#ifdef DISPLAY_BW
    epd.drawRect(LEFT + 2, y - 8, 10, 10, GxEPD_WHITE);
#endif
    epd.setCursor(LEFT + 20, y);
    epd.print("= wake source");
    epd.fillRect(LEFT + 160, y - 10, 14, 14, GxEPD_BLACK);
    epd.setCursor(LEFT + 180, y);
    epd.print("= pressed");
    epd.drawRect(LEFT + 310, y - 10, 14, 14, GxEPD_BLACK);
    epd.setCursor(LEFT + 330, y);
    epd.print("= released");

    y += 28;

    // Event history
    epd.drawLine(LEFT, y, DISPLAY_WIDTH - LEFT, y, GxEPD_BLACK);
    y += 16;
    epd.setCursor(LEFT, y);
    snprintf(title, sizeof(title), "Wake history (%d events):", eventCount);
    epd.print(title);
    y += 22;

    int startIdx = (eventCount > 12) ? eventCount - 12 : 0;
    for (int i = eventCount - 1; i >= startIdx; i--) {
      char line[64];
      snprintf(line, sizeof(line), "#%lu  BTN_%d (GPIO%d)",
               events[i].bootCount, events[i].btnIndex + 1,
               (int)BTN_PINS[events[i].btnIndex]);
      epd.setCursor(LEFT, y);
      epd.setTextColor(i == eventCount - 1 ? ACCENT_COLOR : GxEPD_BLACK);
      epd.print(line);
      y += 20;
      if (y > DISPLAY_HEIGHT - 20) break;
    }

    if (eventCount == 0) {
      epd.setTextColor(GxEPD_BLACK);
      epd.setCursor(LEFT, y);
      epd.print("(first boot - no wake events yet)");
    }

  } while (epd.nextPage());
}

// ---------------------------------------------------------------------------
// Configure RTC GPIOs for deep sleep wake on HIGH with pull-down
// ---------------------------------------------------------------------------
static void configureRtcWake()
{
  for (int i = 0; i < BTN_COUNT; i++) {
    rtc_gpio_init(BTN_PINS[i]);
    rtc_gpio_set_direction(BTN_PINS[i], RTC_GPIO_MODE_INPUT_ONLY);
    rtc_gpio_pulldown_en(BTN_PINS[i]);    // pull-down active in RTC domain
    rtc_gpio_pullup_dis(BTN_PINS[i]);     // no pull-up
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
  Serial.printf("  BUTTON TEST - boot #%lu\n", bootCount);
  Serial.println("  GPIO6/7/8/9, RTC pull-down, wake=HIGH");
  Serial.println("========================================");

  // Read current button states (HIGH = pressed)
  for (int i = 0; i < BTN_COUNT; i++) {
    pinMode((int)BTN_PINS[i], INPUT_PULLDOWN);
  }
  delay(50);
  for (int i = 0; i < BTN_COUNT; i++) {
    btnStates[i] = (digitalRead((int)BTN_PINS[i]) == HIGH);
  }

  // Check wake reason
  esp_sleep_wakeup_cause_t cause = esp_sleep_get_wakeup_cause();

  if (cause == ESP_SLEEP_WAKEUP_EXT1) {
    uint64_t wakeStatus = esp_sleep_get_ext1_wakeup_status();
    Serial.println("\n[WAKE] Button press!");

    for (int i = 0; i < BTN_COUNT; i++) {
      if (wakeStatus & (1ULL << (int)BTN_PINS[i])) {
        wakeBtn = i;
        Serial.printf("  >>> BTN_%d (GPIO%d) <<<\n", i + 1, (int)BTN_PINS[i]);
      }
    }
    Serial.printf("  Raw status: 0x%llX\n", wakeStatus);

    if (wakeBtn >= 0 && eventCount < MAX_EVENTS) {
      events[eventCount].btnIndex = wakeBtn;
      events[eventCount].bootCount = bootCount;
      eventCount++;
    }
  } else {
    Serial.println("\n[BOOT] First boot / reset");
    wakeBtn = -1;
    eventCount = 0;
  }

  // Print states
  Serial.println("\nButton states (HIGH=pressed, LOW=released):");
  for (int i = 0; i < BTN_COUNT; i++) {
    Serial.printf("  GPIO%d (BTN_%d) = %s %s\n",
                  (int)BTN_PINS[i], i + 1,
                  btnStates[i] ? "HIGH (pressed)" : "LOW (released)",
                  (wakeBtn == i) ? "<-- WAKE" : "");
  }

  // Show on display
  Serial.println("\n[..] Rendering display...");
  ePaperPowerOn();
  initDisplay();
  renderDisplay();
  digitalWrite(ePaperPowerPin, HIGH);
  Serial.println("[OK] Display updated");

  // Wait for button release (all pins LOW)
  Serial.println("Waiting for release...");
  bool done = false;
  while (!done) {
    done = true;
    for (int i = 0; i < BTN_COUNT; i++) {
      if (digitalRead((int)BTN_PINS[i]) == HIGH) { done = false; break; }
    }
    delay(50);
  }
  delay(100);

  // Configure RTC pull-downs and enter deep sleep
  configureRtcWake();

  Serial.println("Entering deep sleep... press any button.\n");
  Serial.flush();
  delay(100);

  esp_deep_sleep_start();
}

void loop() {}
