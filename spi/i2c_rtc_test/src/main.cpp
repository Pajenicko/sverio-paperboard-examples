#include <Arduino.h>
#include <Wire.h>
#include <SPI.h>

#include <GxEPD2_4C.h>
#include <gfxfont.h>

#include "fonts/OpenSansSB_12px.h"
#include "fonts/OpenSansSB_14px.h"
#include "fonts/OpenSansSB_16px.h"
#include "fonts/OpenSansSB_18px.h"

// ---------------------------------------------------------------------------
// Pin definitions
// ---------------------------------------------------------------------------
// I2C
#define PIN_SDA 39
#define PIN_SCL 40

// Display SPI (HSPI)
#define PIN_SS       12
#define PIN_DC       13
#define PIN_RST      14
#define PIN_BUSY     21
#define PIN_SPI_MOSI 10
#define PIN_SPI_CLK  11
#define PIN_SPI_MISO -1
#define PIN_SPI_SS   PIN_SS

// ePaper power
#define ePaperPowerPin 41

// Page buffer
#define BOARD_MAX_PAGE_BUFFER_SIZE (48 * 1024)

// Display
#define DISPLAY_WIDTH  648
#define DISPLAY_HEIGHT 480

// ---------------------------------------------------------------------------
// PCF8523T registers
// ---------------------------------------------------------------------------
#define PCF8523_ADDR     0x68
#define PCF8523_CONTROL1 0x00
#define PCF8523_CONTROL2 0x01
#define PCF8523_CONTROL3 0x02
#define PCF8523_SECONDS  0x03
#define PCF8523_MINUTES  0x04
#define PCF8523_HOURS    0x05
#define PCF8523_DAYS     0x06
#define PCF8523_WEEKDAYS 0x07
#define PCF8523_MONTHS   0x08
#define PCF8523_YEARS    0x09

// ---------------------------------------------------------------------------
// Display setup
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
// BCD helpers
// ---------------------------------------------------------------------------
static uint8_t bcd2dec(uint8_t bcd) { return (bcd >> 4) * 10 + (bcd & 0x0F); }
static uint8_t dec2bcd(uint8_t dec) { return ((dec / 10) << 4) | (dec % 10); }

// ---------------------------------------------------------------------------
// I2C scan – returns number of devices found, fills addrs[]
// ---------------------------------------------------------------------------
static int i2cScan(uint8_t *addrs, int maxAddrs)
{
  int found = 0;
  for (uint8_t addr = 1; addr < 127; addr++) {
    Wire.beginTransmission(addr);
    if (Wire.endTransmission() == 0) {
      if (found < maxAddrs) {
        addrs[found] = addr;
      }
      found++;
    }
  }
  return found;
}

// ---------------------------------------------------------------------------
// PCF8523 read register(s)
// ---------------------------------------------------------------------------
static bool pcf8523_read(uint8_t reg, uint8_t *buf, uint8_t len)
{
  Wire.beginTransmission(PCF8523_ADDR);
  Wire.write(reg);
  if (Wire.endTransmission() != 0) return false;
  Wire.requestFrom((uint8_t)PCF8523_ADDR, len);
  for (uint8_t i = 0; i < len; i++) {
    if (!Wire.available()) return false;
    buf[i] = Wire.read();
  }
  return true;
}

// ---------------------------------------------------------------------------
// PCF8523 write register
// ---------------------------------------------------------------------------
static bool pcf8523_write(uint8_t reg, uint8_t val)
{
  Wire.beginTransmission(PCF8523_ADDR);
  Wire.write(reg);
  Wire.write(val);
  return Wire.endTransmission() == 0;
}

// ---------------------------------------------------------------------------
// PCF8523 read time
// ---------------------------------------------------------------------------
struct RtcTime {
  uint8_t sec, min, hour, day, weekday, month, year;
  bool    valid;     // OS flag (oscillator stopped) cleared = valid
};

static RtcTime pcf8523_getTime()
{
  RtcTime t = {};
  uint8_t buf[7];
  if (!pcf8523_read(PCF8523_SECONDS, buf, 7)) {
    t.valid = false;
    return t;
  }
  t.valid  = !(buf[0] & 0x80); // bit 7 of seconds = OS flag
  t.sec     = bcd2dec(buf[0] & 0x7F);
  t.min     = bcd2dec(buf[1] & 0x7F);
  t.hour    = bcd2dec(buf[2] & 0x3F);
  t.day     = bcd2dec(buf[3] & 0x3F);
  t.weekday = buf[4] & 0x07;
  t.month   = bcd2dec(buf[5] & 0x1F);
  t.year    = bcd2dec(buf[6]);
  return t;
}

// ---------------------------------------------------------------------------
// PCF8523 set time (clears OS flag)
// ---------------------------------------------------------------------------
static bool pcf8523_setTime(uint8_t year, uint8_t month, uint8_t day,
                            uint8_t hour, uint8_t min, uint8_t sec)
{
  Wire.beginTransmission(PCF8523_ADDR);
  Wire.write(PCF8523_SECONDS);
  Wire.write(dec2bcd(sec) & 0x7F);  // clear OS flag
  Wire.write(dec2bcd(min));
  Wire.write(dec2bcd(hour));
  Wire.write(dec2bcd(day));
  Wire.write(0); // weekday
  Wire.write(dec2bcd(month));
  Wire.write(dec2bcd(year));
  return Wire.endTransmission() == 0;
}

// ---------------------------------------------------------------------------
// PCF8523 read control registers for diagnostics
// ---------------------------------------------------------------------------
struct RtcStatus {
  uint8_t ctrl1, ctrl2, ctrl3;
  bool    ok;
};

static RtcStatus pcf8523_getStatus()
{
  RtcStatus s = {};
  uint8_t buf[3];
  s.ok = pcf8523_read(PCF8523_CONTROL1, buf, 3);
  if (s.ok) {
    s.ctrl1 = buf[0];
    s.ctrl2 = buf[1];
    s.ctrl3 = buf[2];
  }
  return s;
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

static void ePaperPowerOff()
{
  digitalWrite(ePaperPowerPin, HIGH);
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
// Rendering data – collected before display render
// ---------------------------------------------------------------------------
static int     scanCount = 0;
static uint8_t scanAddrs[16];
static bool    rtcFound = false;
static RtcTime rtcTime;
static RtcStatus rtcStatus;
static RtcTime rtcTime2;  // second read to show clock is ticking
static char    serialLog[2048];
static int     serialLogLen = 0;

static void logf(const char *fmt, ...)
{
  char buf[256];
  va_list args;
  va_start(args, fmt);
  int n = vsnprintf(buf, sizeof(buf), fmt, args);
  va_end(args);
  Serial.print(buf);
  if (serialLogLen + n < (int)sizeof(serialLog)) {
    memcpy(serialLog + serialLogLen, buf, n);
    serialLogLen += n;
  }
}

// ---------------------------------------------------------------------------
// Render results on e-paper
// ---------------------------------------------------------------------------
static void renderResults()
{
  const int LEFT   = 10;
  const int COL2   = 340;

  epd.setFullWindow();
  epd.firstPage();
  do {
    epd.fillScreen(GxEPD_WHITE);

    // ---- Title bar ----
    epd.fillRect(0, 0, DISPLAY_WIDTH, 28, GxEPD_BLACK);
    epd.setFont(&OpenSansSB_16px);
    epd.setTextColor(GxEPD_WHITE);
    epd.setCursor(LEFT, 20);
    epd.print("I2C / RTC TEST  (PCF8523T)");

    int y = 52;

    // ---- I2C Scan results ----
    epd.setFont(&OpenSansSB_14px);
    epd.setTextColor(GxEPD_BLACK);
    epd.setCursor(LEFT, y);
    char buf[128];
    snprintf(buf, sizeof(buf), "I2C Scan (SDA=%d, SCL=%d): %d device(s)",
             PIN_SDA, PIN_SCL, scanCount);
    epd.print(buf);
    y += 22;

    epd.setFont(&OpenSansSB_12px);
    for (int i = 0; i < scanCount && i < 16; i++) {
      snprintf(buf, sizeof(buf), "  0x%02X%s",
               scanAddrs[i],
               scanAddrs[i] == PCF8523_ADDR ? "  <-- PCF8523" : "");
      epd.setCursor(LEFT, y);
      epd.print(buf);
      y += 18;
    }
    if (scanCount == 0) {
      epd.setTextColor(GxEPD_RED);
      epd.setCursor(LEFT, y);
      epd.print("  No I2C devices found!");
      epd.setTextColor(GxEPD_BLACK);
      y += 18;
    }

    y += 8;

    // ---- Separator ----
    epd.drawLine(LEFT, y, DISPLAY_WIDTH - LEFT, y, GxEPD_BLACK);
    y += 14;

    if (!rtcFound) {
      epd.setFont(&OpenSansSB_18px);
      epd.setTextColor(GxEPD_RED);
      epd.setCursor(LEFT, y);
      epd.print("PCF8523 not found at 0x68!");
      y += 28;
    } else {
      // ---- RTC Status ----
      epd.setFont(&OpenSansSB_14px);
      epd.setTextColor(GxEPD_BLACK);
      epd.setCursor(LEFT, y);
      epd.print("PCF8523 Status:");
      y += 22;

      epd.setFont(&OpenSansSB_12px);
      snprintf(buf, sizeof(buf), "  CTRL1=0x%02X  CTRL2=0x%02X  CTRL3=0x%02X",
               rtcStatus.ctrl1, rtcStatus.ctrl2, rtcStatus.ctrl3);
      epd.setCursor(LEFT, y);
      epd.print(buf);
      y += 18;

      snprintf(buf, sizeof(buf), "  Oscillator: %s",
               rtcTime.valid ? "running [OK]" : "STOPPED [!]");
      epd.setCursor(LEFT, y);
      epd.setTextColor(rtcTime.valid ? GxEPD_BLACK : GxEPD_RED);
      epd.print(buf);
      epd.setTextColor(GxEPD_BLACK);
      y += 24;

      // ---- Time ----
      epd.setFont(&OpenSansSB_14px);
      epd.setCursor(LEFT, y);
      epd.print("RTC Time:");
      y += 22;

      // First read
      epd.setFont(&OpenSansSB_18px);
      snprintf(buf, sizeof(buf), "  %02d:%02d:%02d  %02d.%02d.20%02d",
               rtcTime.hour, rtcTime.min, rtcTime.sec,
               rtcTime.day, rtcTime.month, rtcTime.year);
      epd.setCursor(LEFT, y);
      epd.print(buf);
      y += 28;

      // Second read (after 2s delay)
      epd.setFont(&OpenSansSB_12px);
      snprintf(buf, sizeof(buf), "  +2s: %02d:%02d:%02d  %s",
               rtcTime2.hour, rtcTime2.min, rtcTime2.sec,
               (rtcTime2.sec != rtcTime.sec) ? "[clock ticking OK]" : "[NOT ticking!]");
      epd.setCursor(LEFT, y);
      epd.setTextColor((rtcTime2.sec != rtcTime.sec) ? GxEPD_BLACK : GxEPD_RED);
      epd.print(buf);
      epd.setTextColor(GxEPD_BLACK);
      y += 24;

      // ---- Register dump ----
      y += 4;
      epd.drawLine(LEFT, y, DISPLAY_WIDTH - LEFT, y, GxEPD_BLACK);
      y += 14;

      epd.setFont(&OpenSansSB_14px);
      epd.setCursor(LEFT, y);
      epd.print("Register dump (0x00-0x13):");
      y += 22;

      uint8_t regs[20];
      if (pcf8523_read(0x00, regs, 20)) {
        epd.setFont(&OpenSansSB_12px);
        for (int row = 0; row < 2; row++) {
          char line[128];
          int pos = snprintf(line, sizeof(line), "  %02X:", row * 10);
          for (int col = 0; col < 10; col++) {
            pos += snprintf(line + pos, sizeof(line) - pos, " %02X", regs[row * 10 + col]);
          }
          epd.setCursor(LEFT, y);
          epd.print(line);
          y += 18;
        }
      }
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

  logf("\n========================================\n");
  logf("  I2C / RTC TEST - PCF8523T\n");
  logf("  SDA=GPIO%d  SCL=GPIO%d\n", PIN_SDA, PIN_SCL);
  logf("========================================\n\n");

  // ---- Power on e-paper ----
  ePaperPowerOn();
  initDisplay();
  logf("[OK] Display initialized\n");

  // ---- Init I2C ----
  Wire.begin(PIN_SDA, PIN_SCL);
  Wire.setClock(100000);  // 100 kHz standard mode
  logf("[OK] I2C initialized (100 kHz)\n\n");

  // ---- I2C bus scan ----
  logf("--- I2C BUS SCAN ---\n");
  scanCount = i2cScan(scanAddrs, 16);
  if (scanCount == 0) {
    logf("  No devices found!\n");
    logf("  Check: SDA=GPIO%d, SCL=GPIO%d, pull-ups present?\n", PIN_SDA, PIN_SCL);
  } else {
    for (int i = 0; i < scanCount; i++) {
      logf("  Found device at 0x%02X%s\n", scanAddrs[i],
           scanAddrs[i] == PCF8523_ADDR ? "  <-- PCF8523" : "");
    }
  }
  logf("\n");

  // ---- PCF8523 test ----
  logf("--- PCF8523 RTC TEST ---\n");

  // Check if RTC responds
  Wire.beginTransmission(PCF8523_ADDR);
  rtcFound = (Wire.endTransmission() == 0);

  if (!rtcFound) {
    logf("[FAIL] PCF8523 not found at 0x%02X\n", PCF8523_ADDR);
  } else {
    logf("[OK] PCF8523 found at 0x%02X\n", PCF8523_ADDR);

    // Read status
    rtcStatus = pcf8523_getStatus();
    if (rtcStatus.ok) {
      logf("  CTRL1=0x%02X  CTRL2=0x%02X  CTRL3=0x%02X\n",
           rtcStatus.ctrl1, rtcStatus.ctrl2, rtcStatus.ctrl3);
    }

    // Read time (first)
    rtcTime = pcf8523_getTime();
    logf("  Time: %02d:%02d:%02d  Date: %02d.%02d.20%02d  OS=%s\n",
         rtcTime.hour, rtcTime.min, rtcTime.sec,
         rtcTime.day, rtcTime.month, rtcTime.year,
         rtcTime.valid ? "OK" : "STOPPED");

    // If oscillator stopped, try to start it
    if (!rtcTime.valid) {
      logf("  [!] Oscillator stopped - starting and setting demo time...\n");
      // Clear STOP bit in CTRL1, set battery switchover in CTRL3
      pcf8523_write(PCF8523_CONTROL1, 0x00);  // clear STOP, CAP_SEL=7pF
      pcf8523_write(PCF8523_CONTROL3, 0x00);  // battery switchover enabled
      pcf8523_setTime(26, 3, 16, 12, 0, 0);   // 2026-03-16 12:00:00
      delay(100);
      rtcTime = pcf8523_getTime();
      logf("  After set: %02d:%02d:%02d  OS=%s\n",
           rtcTime.hour, rtcTime.min, rtcTime.sec,
           rtcTime.valid ? "OK" : "still stopped");
    }

    // Wait 2 seconds and read again to verify clock is ticking
    logf("  Waiting 2s to verify clock...\n");
    delay(2000);
    rtcTime2 = pcf8523_getTime();
    logf("  +2s:  %02d:%02d:%02d  %s\n",
         rtcTime2.hour, rtcTime2.min, rtcTime2.sec,
         (rtcTime2.sec != rtcTime.sec) ? "[clock ticking OK]" : "[NOT ticking!]");

    // Register dump
    logf("\n  Register dump (0x00-0x13):\n");
    uint8_t regs[20];
    if (pcf8523_read(0x00, regs, 20)) {
      for (int row = 0; row < 2; row++) {
        logf("    %02X:", row * 10);
        for (int col = 0; col < 10; col++) {
          logf(" %02X", regs[row * 10 + col]);
        }
        logf("\n");
      }
    }
  }

  logf("\n");

  // ---- Render on display ----
  logf("[..] Rendering on display...\n");
  renderResults();
  logf("[OK] Display updated\n");

  ePaperPowerOff();
  logf("Done. Halting.\n");
}

// ---------------------------------------------------------------------------
// loop()
// ---------------------------------------------------------------------------
void loop()
{
  delay(10000);
}
