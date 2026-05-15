# Sverio Paperboard – Examples

Reference firmware examples for the **Sverio Paperboard** family of ESP32-S3 e-paper carrier boards from [Pajenicko](https://pajenicko.cz).

Each example demonstrates one peripheral module (touch, buttons, RTC, microSD, battery monitoring) together with rendering on the board's e-paper display. The two top-level folders mirror the two driver-board variants:

| Folder    | Board                          | Display interface                                | E-paper library |
|-----------|--------------------------------|--------------------------------------------------|-----------------|
| [`spi/`](spi)     | Sverio Paperboard **SPI**      | SPI (e.g. GoodDisplay GDEY0583F41 4-color, GDEW0583T8 B/W) | [GxEPD2](https://github.com/MultiTricker/GXEPD2) (MultiTricker dev fork) |
| [`epdiy/`](epdiy) | Sverio Paperboard **EPDIY**    | Parallel (e.g. ED060XC3 6")                       | [epdiy](https://github.com/pajenicko/epdiy) (Pajenicko fork with `sverio_paperboard_v1` board) |

## Hardware

Driver boards:

- **Sverio Paperboard SPI** — driver board for SPI e-paper modules — https://pajenicko.cz/sverio-paperboard-spi-ridici-deska
- **Sverio Paperboard EPDIY** — driver board for parallel e-paper panels — https://pajenicko.cz/sverio-paperboard-ridici-deska-epdiy

Plug-in modules (shared by both driver boards):

- **Touch module** — TTP223 ×2 — https://pajenicko.cz/sverio-paperboard-dotykovy-modul-ttp223-touch-2x
- **Button module** — 4× tactile switches — https://pajenicko.cz/sverio-paperboard-tlacitkovy-modul-button-board-4x
- **RTC module** — PCF8523 (I²C) — https://pajenicko.cz/sverio-paperboard-rtc-modul-pcf8523-i2c — *SPI driver board only; not compatible with the EPDIY driver board because of an I²C address collision (PCF8523 and the EPDIY power-management IC TPS65185 both sit at `0x68`).*
- **microSD module** — SPI µSD card adapter — https://pajenicko.cz/sverio-paperboard-modul-ctecky-microsd-usd-card-adapter-spi

## Examples

Most examples exist in both `spi/` and `epdiy/` variants. The code is intentionally minimal and self-contained — no shared application library, only the e-paper driver.

| Example         | Module          | SPI | EPDIY | What it does                                                                                       |
|-----------------|-----------------|:---:|:-----:|----------------------------------------------------------------------------------------------------|
| `battery_test`  | (built-in)      | ✓   | ✓     | Reads battery voltage via calibrated ADC on GPIO1 (enable on GPIO2), draws gauge + bar graph.       |
| `button_test`   | Button board    | ✓   | ✓     | Wakes from deep sleep on button press; shows which button was pressed and the press count.          |
| `touch_test`    | Touch board     | ✓   | ✓     | Wakes from deep sleep on TTP223 touch; shows which pad was touched.                                 |
| `i2c_rtc_test`  | RTC board       | ✓   | —     | Scans I²C bus, reads PCF8523, displays time/date. **SPI driver board only** — see RTC note above.   |
| `sd_card_test`  | microSD board   | ✓   | ✓     | Mounts the SD card, walks the filesystem, renders the directory tree on the display.                |

## Build

All examples use [PlatformIO](https://platformio.org). Open any example folder in VS Code with the PlatformIO extension, or build from the command line:

```sh
cd spi/battery_test          # or epdiy/battery_test, etc.
pio run -t upload
pio device monitor
```

External dependencies are pulled in automatically via `lib_deps` — no submodule init or manual cloning needed.

### Target

All examples target the **ESP32-S3** (16 MB flash, octal PSRAM, `qio_opi` flash). Board ID in PlatformIO: `esp32-s3-devkitc-1`.

### E-paper panel selection

- **SPI** — default panel is the GDEY0583F41 (4-color, 648×480). The `button_test` includes an extra `_bw` environment for the GDEW0583T8 (B/W) panel; build with `pio run -e button_test_bw`.
- **EPDIY** — default panel is `ED060XC3` (6", 1024×758). To target another panel pass it via build flag:
  ```ini
  build_flags = -D EPAPER_MODEL=ED097TC2
  ```

## Repository layout

```
sverio-paperboard-examples/
├── README.md
├── .gitignore
├── epdiy/
│   ├── README.md
│   ├── battery_test/
│   ├── button_test/
│   ├── sd_card_test/
│   └── touch_test/
└── spi/
    ├── README.md
    ├── battery_test/
    ├── button_test/
    ├── i2c_rtc_test/
    ├── sd_card_test/
    └── touch_test/
```

## License

The underlying e-paper driver libraries keep their own licenses:

- **GxEPD2** — GPL-3.0
- **epdiy** — LGPL-3.0

A license for the example sources in this repo will be added later.
