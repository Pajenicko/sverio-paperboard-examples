# Sverio Paperboard SPI – Examples

Examples for the [**Sverio Paperboard SPI** driver board](https://pajenicko.cz/sverio-paperboard-spi-ridici-deska).

The SPI variant drives SPI e-paper modules (e.g. GoodDisplay **GDEY0583F41**, 4-color 648×480) through the [GxEPD2](https://github.com/MultiTricker/GXEPD2) library — fetched automatically by PlatformIO via `lib_deps`. No submodule setup needed.

## Pinout (ESP32-S3)

### Display SPI (HSPI)
| Signal | GPIO |
|--------|-----:|
| CS     | 12 |
| DC     | 13 |
| RST    | 14 |
| BUSY   | 21 |
| MOSI   | 10 |
| SCK    | 11 |
| MISO   | — (not used) |
| ePaper power enable | 41 (active LOW) |

### Battery
| Signal | GPIO |
|--------|-----:|
| ENABLE_BATTERY (PMOS gate) | 2 |
| VBAT (ADC1_CH0)            | 1 |

### Peripheral modules
| Module       | Signals                                              |
|--------------|------------------------------------------------------|
| **I²C** (RTC) | SDA = GPIO39, SCL = GPIO40                          |
| **Touch**    | T1 = GPIO6, T2 = GPIO7 (idle HIGH, touch LOW)        |
| **Buttons**  | BTN1..4 = GPIO6..9 (active HIGH, RTC pull-down)      |
| **microSD**  | CS = GPIO12, MOSI = GPIO11, SCK = GPIO10, MISO = GPIO13 — uses FSPI on a separate bus from the display |

> Note: touch/button/SD pins overlap. Use only one peripheral module at a time, or pick the EPDIY variant where these are remapped to separate GPIOs.

## Examples

- **[battery_test](battery_test)** — calibrated battery voltage reading, drawn on the display.
- **[button_test](button_test)** — deep-sleep wake on any of 4 buttons; default env uses the 4-color GDEY0583F41, `button_test_bw` env uses the B/W GDEW0583T8.
- **[i2c_rtc_test](i2c_rtc_test)** — I²C scanner + PCF8523 RTC read.
- **[sd_card_test](sd_card_test)** — mounts microSD on a separate SPI bus and prints the directory tree.
- **[touch_test](touch_test)** — deep-sleep wake on TTP223 touch.

## Build

```sh
cd <example>
pio run -t upload
pio device monitor
```
