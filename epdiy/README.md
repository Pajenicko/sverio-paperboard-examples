# Sverio Paperboard EPDIY – Examples

Examples for the [**Sverio Paperboard EPDIY** driver board](https://pajenicko.cz/sverio-paperboard-ridici-deska-epdiy).

The EPDIY variant drives parallel e-paper panels (e.g. ED060XC3, ED097TC2…) through [epdiy](https://github.com/pajenicko/epdiy) — Pajenicko's fork with the `sverio_paperboard_v1` board definition added. The fork is fetched automatically by PlatformIO via `lib_deps` — no submodule init needed.

## Pinout (ESP32-S3)

Parallel e-paper signals are handled internally by the epdiy `sverio_paperboard_v1` board definition.

### Battery
| Signal | GPIO |
|--------|-----:|
| ENABLE_BATTERY (PMOS gate) | 2 |
| VBAT (ADC1_CH0)            | 1 |

### Peripheral modules (remapped vs SPI variant)
| Module       | Signals                                              |
|--------------|------------------------------------------------------|
| **Touch**    | T1 = GPIO11, T2 = GPIO10 (idle HIGH, touch LOW)      |
| **Buttons**  | BTN1 = GPIO12, BTN2 = GPIO13, BTN3 = GPIO10, BTN4 = GPIO11 (active HIGH, RTC pull-down) |
| **microSD**  | CS = GPIO10, MOSI = GPIO11, SCK = GPIO12, MISO = GPIO13 (FSPI) |

> The touch/button/SD modules share pins (GPIO10–13) — use only one at a time.

> **RTC module not supported on EPDIY.** The PCF8523 RTC sits at I²C address `0x68`, which is already used by the EPDIY power-management IC (TPS65185). Use the RTC module only with the SPI driver board. If you need a hardware clock on EPDIY, use an RTC at a different I²C address.

## E-paper panel

Default panel: `ED060XC3`. Override via build flag:

```ini
build_flags =
    -D EPAPER_MODEL=ED097TC2
```

`VCOM_VOLTAGE` is set automatically in `main.cpp` based on `EPAPER_MODEL`.

## Examples

- **[battery_test](battery_test)** — calibrated battery voltage reading, drawn with `epd_*` primitives.
- **[button_test](button_test)** — deep-sleep wake on any of 4 buttons; remembers last button + press count across sleeps using RTC memory.
- **[sd_card_test](sd_card_test)** — mounts microSD on FSPI and prints the directory tree.
- **[touch_test](touch_test)** — deep-sleep wake on TTP223 touch.

> No `i2c_rtc_test` here — see the RTC compatibility note above. The SPI variant has it: [`spi/i2c_rtc_test`](../spi/i2c_rtc_test).

## Build

```sh
cd <example>
pio run -t upload
pio device monitor
```
