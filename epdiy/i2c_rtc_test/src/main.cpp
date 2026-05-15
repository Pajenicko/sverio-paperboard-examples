#include <Arduino.h>
#include <Wire.h>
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

// I2C (same as original)
#define PIN_SDA 39
#define PIN_SCL 40

// PCF8523T registers
#define PCF8523_ADDR     0x68
#define PCF8523_CONTROL1 0x00
#define PCF8523_SECONDS  0x03

// epdiy state
static EpdiyHighlevelState hl;
static int dispWidth = 0, dispHeight = 0;

void checkError(enum EpdDrawError err)
{
  if (err != EPD_DRAW_SUCCESS) Serial.printf("EPD draw error: %X\n", err);
}

// ---------------------------------------------------------------------------
// BCD helpers
// ---------------------------------------------------------------------------
static uint8_t bcd2dec(uint8_t bcd) { return (bcd >> 4) * 10 + (bcd & 0x0F); }
static uint8_t dec2bcd(uint8_t dec) { return ((dec / 10) << 4) | (dec % 10); }

// ---------------------------------------------------------------------------
// I2C scan
// ---------------------------------------------------------------------------
static int i2cScan(uint8_t *addrs, int maxAddrs)
{
  int found = 0;
  for (uint8_t addr = 1; addr < 127; addr++) {
    Wire.beginTransmission(addr);
    if (Wire.endTransmission() == 0) {
      if (found < maxAddrs) addrs[found] = addr;
      found++;
    }
  }
  return found;
}

// ---------------------------------------------------------------------------
// PCF8523 functions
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

static bool pcf8523_write(uint8_t reg, uint8_t val)
{
  Wire.beginTransmission(PCF8523_ADDR);
  Wire.write(reg);
  Wire.write(val);
  return Wire.endTransmission() == 0;
}

struct RtcTime {
  uint8_t sec, min, hour, day, weekday, month, year;
  bool valid;
};

static RtcTime pcf8523_getTime()
{
  RtcTime t = {};
  uint8_t buf[7];
  if (!pcf8523_read(PCF8523_SECONDS, buf, 7)) { t.valid = false; return t; }
  t.valid  = !(buf[0] & 0x80);
  t.sec    = bcd2dec(buf[0] & 0x7F);
  t.min    = bcd2dec(buf[1] & 0x7F);
  t.hour   = bcd2dec(buf[2] & 0x3F);
  t.day    = bcd2dec(buf[3] & 0x3F);
  t.weekday = buf[4] & 0x07;
  t.month  = bcd2dec(buf[5] & 0x1F);
  t.year   = bcd2dec(buf[6]);
  return t;
}

static bool pcf8523_setTime(uint8_t year, uint8_t month, uint8_t day,
                            uint8_t hour, uint8_t min, uint8_t sec)
{
  Wire.beginTransmission(PCF8523_ADDR);
  Wire.write(PCF8523_SECONDS);
  Wire.write(dec2bcd(sec) & 0x7F);
  Wire.write(dec2bcd(min));
  Wire.write(dec2bcd(hour));
  Wire.write(dec2bcd(day));
  Wire.write(0);
  Wire.write(dec2bcd(month));
  Wire.write(dec2bcd(year));
  return Wire.endTransmission() == 0;
}

// ---------------------------------------------------------------------------
// epdiy text helpers
// ---------------------------------------------------------------------------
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
// Collected data
// ---------------------------------------------------------------------------
static int     scanCount = 0;
static uint8_t scanAddrs[16];
static bool    rtcFound = false;
static RtcTime rtcTime, rtcTime2;
static uint8_t ctrlRegs[3];

// ---------------------------------------------------------------------------
// Render
// ---------------------------------------------------------------------------
static void renderResults()
{
  uint8_t *fb = epd_hl_get_framebuffer(&hl);
  memset(fb, 0xFF, epd_width() * epd_height() / 2);

  // Header
  EpdRect header = {0, 0, dispWidth, 50};
  epd_fill_rect(header, 0x00, fb);
  writeCentered("I2C / RTC TEST  (PCF8523T)  -  Paperboard", dispWidth / 2, 35, fb, true);

  int y = 80;
  char buf[128];

  // I2C scan
  snprintf(buf, sizeof(buf), "I2C Scan (SDA=%d, SCL=%d): %d device(s)", PIN_SDA, PIN_SCL, scanCount);
  writeText(buf, 20, y, fb);
  y += 30;

  for (int i = 0; i < scanCount && i < 16; i++) {
    snprintf(buf, sizeof(buf), "  0x%02X%s", scanAddrs[i],
             scanAddrs[i] == PCF8523_ADDR ? "  <-- PCF8523" : "");
    writeText(buf, 20, y, fb);
    y += 30;
  }
  if (scanCount == 0) {
    writeText("  No I2C devices found!", 20, y, fb);
    y += 30;
  }

  y += 10;
  epd_draw_hline(20, y, dispWidth - 40, 0x00, fb);
  y += 30;

  if (!rtcFound) {
    writeText("PCF8523 not found at 0x68!", 20, y, fb);
  } else {
    // Status
    snprintf(buf, sizeof(buf), "CTRL1=0x%02X  CTRL2=0x%02X  CTRL3=0x%02X", ctrlRegs[0], ctrlRegs[1], ctrlRegs[2]);
    writeText(buf, 20, y, fb);
    y += 30;

    snprintf(buf, sizeof(buf), "Oscillator: %s", rtcTime.valid ? "running [OK]" : "STOPPED [!]");
    writeText(buf, 20, y, fb);
    y += 30;

    // Time
    snprintf(buf, sizeof(buf), "RTC Time:  %02d:%02d:%02d  %02d.%02d.20%02d",
             rtcTime.hour, rtcTime.min, rtcTime.sec, rtcTime.day, rtcTime.month, rtcTime.year);
    writeText(buf, 20, y, fb);
    y += 30;

    snprintf(buf, sizeof(buf), "+2s:       %02d:%02d:%02d  %s",
             rtcTime2.hour, rtcTime2.min, rtcTime2.sec,
             (rtcTime2.sec != rtcTime.sec) ? "[clock ticking OK]" : "[NOT ticking!]");
    writeText(buf, 20, y, fb);
    y += 30;

    // Register dump
    epd_draw_hline(20, y, dispWidth - 40, 0x00, fb);
    y += 30;
    writeText("Register dump (0x00-0x13):", 20, y, fb);
    y += 30;

    uint8_t regs[20];
    if (pcf8523_read(0x00, regs, 20)) {
      for (int row = 0; row < 2; row++) {
        char line[128];
        int pos = snprintf(line, sizeof(line), "  %02X:", row * 10);
        for (int col = 0; col < 10; col++)
          pos += snprintf(line + pos, sizeof(line) - pos, " %02X", regs[row * 10 + col]);
        writeText(line, 20, y, fb);
        y += 30;
      }
    }
  }

  epd_poweron();
  epd_clear();
  checkError(epd_hl_update_screen(&hl, MODE_EPDIY_WHITE_TO_GL16, epd_ambient_temperature()));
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
  Serial.println("  I2C / RTC TEST - PCF8523T (Paperboard)");
  Serial.printf("  SDA=GPIO%d  SCL=GPIO%d\n", PIN_SDA, PIN_SCL);
  Serial.println("========================================\n");

  delay(50);
  epd_init(&BOARD, &EPAPER_MODEL, EPD_LUT_64K);
  epd_set_vcom(VCOM_VOLTAGE);
  hl = epd_hl_init(WAVEFORM);
  epd_set_rotation(EPD_ROT_LANDSCAPE);
  dispWidth = epd_rotated_display_width();
  dispHeight = epd_rotated_display_height();

  // I2C
  Wire.begin(PIN_SDA, PIN_SCL);
  Wire.setClock(100000);
  Serial.println("[OK] I2C initialized");

  // Scan
  scanCount = i2cScan(scanAddrs, 16);
  for (int i = 0; i < scanCount; i++)
    Serial.printf("  Found 0x%02X%s\n", scanAddrs[i],
                  scanAddrs[i] == PCF8523_ADDR ? " <-- PCF8523" : "");

  // RTC test
  Wire.beginTransmission(PCF8523_ADDR);
  rtcFound = (Wire.endTransmission() == 0);

  if (rtcFound) {
    Serial.println("[OK] PCF8523 found");
    pcf8523_read(PCF8523_CONTROL1, ctrlRegs, 3);
    rtcTime = pcf8523_getTime();
    Serial.printf("  Time: %02d:%02d:%02d  OS=%s\n",
                  rtcTime.hour, rtcTime.min, rtcTime.sec, rtcTime.valid ? "OK" : "STOPPED");

    if (!rtcTime.valid) {
      Serial.println("  Starting oscillator, setting demo time...");
      pcf8523_write(PCF8523_CONTROL1, 0x00);
      pcf8523_write(0x02, 0x00); // CTRL3 battery switchover
      pcf8523_setTime(26, 3, 16, 12, 0, 0);
      delay(100);
      rtcTime = pcf8523_getTime();
    }

    delay(2000);
    rtcTime2 = pcf8523_getTime();
    Serial.printf("  +2s: %02d:%02d:%02d %s\n", rtcTime2.hour, rtcTime2.min, rtcTime2.sec,
                  (rtcTime2.sec != rtcTime.sec) ? "[ticking]" : "[NOT ticking]");
  } else {
    Serial.println("[FAIL] PCF8523 not found");
  }

  renderResults();
  Serial.println("[OK] Display updated\nDone.");
}

void loop() { delay(10000); }
