<!-- SPDX-FileCopyrightText: 2026 Paweł Kwiatkowski -->
<!-- SPDX-License-Identifier: GPL-3.0-only -->

# Hardware

The board, its flash and its pins. How the parts are connected is in [wiring.md](wiring.md).

## The board
- **MCU**: Espressif ESP32-S3 (dual-core Xtensa LX7, 240 MHz).
- **Internal RAM**: ~320 KB internal SRAM.
- **External PSRAM**: 8 MB in the ESP32-S3R8 package, not enabled in the build. Dynamic heap memory is
  still strictly constrained to internal SRAM.
- **Flash**: 16 MB SPI flash (W25Q128) on Quad I/O (`qio`, 80 MHz). `partitions.csv` uses the first 6.3 MB.
- **USB**: Native USB CDC enabled at boot (`ARDUINO_USB_CDC_ON_BOOT=1`).
- **Wireless**: Wi-Fi 4 (802.11 b/g/n, 2.4 GHz) and Bluetooth Low Energy (BLE 5.0).

## Flash layout, `partitions.csv`
| Partition | Type | SubType | Flash Offset | Size (Hex) | Size (Dec / Human) | Purpose |
| --- | --- | --- | ---: | ---: | ---: | --- |
| `nvs` | `data` | `nvs` | `0x009000` | `0x005000` | 20,480 B (20 KiB) | Preferences, pairing |
| `otadata` | `data` | `ota` | `0x00e000` | `0x002000` | 8,192 B (8 KiB) | OTA boot state & slot selection |
| `app0` | `app` | `ota_0` | `0x010000` | `0x300000` | 3,145,728 B (3 MiB) | Primary application firmware |
| `app1` | `app` | `ota_1` | `0x310000` | `0x300000` | 3,145,728 B (3 MiB) | Secondary OTA update slot |
| `outbox` | `data` | `nvs` | `0x610000` | `0x040000` | 262,144 B (256 KiB) | Offline scan queue |

The partition table changes only with a USB upload. A Wi-Fi update writes the inactive slot and keeps the
table on the board. `nvs`, `otadata` and `outbox` must keep their offsets, or a USB upload loses the pairing and
the queued scans. On a board that got this firmware over Wi-Fi and
still has an older table, `ensureQueuePartition()` claims the `outbox` area at run time, and the update slots stay
at 1,638,400 bytes. If the queue cannot be opened, an unconfirmed update goes back to the previous image. CI fails when
the image passes that size (`tools/check_firmware_size.py`).

## Pins
Authoritative pin assignments are defined in `src/config/hardware.h` and
`src/config/config.example.h`:

| Peripheral | Signal | GPIO | Notes |
| --- | --- | ---: | --- |
| **GMG12864-06D SPI LCD** | SCL (Clock) | `13` (A6) | ST7565R, 3.3V, software SPI via U8g2 |
| | RS / DC (Command) | `11` (A4) | Command/data select |
| | RESET | `12` (A5) | Must share electrical ground with ESP32-S3 |
| | CS (Chip Select) | `21` (D10) | Active low |
| | SI / MOSI (Data) | `14` (A7) | SPI data out |
| **GM65 Barcode Scanner** | ESP32 TX (`GM65_TX_PIN`) | `43` (D1/TXD) | ESP32 transmit -> GM65 RX; confirm GM65 TX is 3.3V logic |
| | ESP32 RX (`GM65_RX_PIN`) | `44` (D0/RXD) | ESP32 receive <- GM65 TX |
| **4x4 Keypad Matrix** | Columns 1-4 | `5, 6, 7, 8` (D2-D5) | Scanned by first-party code in `src/keypad/keypad.cpp`; all RTC GPIOs |
| | Rows 1-4 | `9, 10, 17, 18` (D6-D9) | Scanned and debounced on Core 1; all RTC GPIOs |
| **Power key (`*`)** | Wake column (column 1) / drive row (row 4) | `5` / `18` | Deep sleep: row 4 held low, other rows held high, column 1 wakes on low (ext1 ANY_LOW) |
| **LiPo sense** | Divider midpoint (`BATTERY_ADC_PIN`) | `1` (A0, ADC1) | BAT+ -> 100 kOhm -> pin -> 100 kOhm -> GND, 100 nF to GND; ADC2 cannot be used with Wi-Fi |
| **Charger LED signal** | The UPS module's charging signal, high while the cell charges (`hardware::kChargingLedPin`), through a 1 MOhm / 1 MOhm divider | `4` (header A3, left pin 4; ADC1 channel 3) | Read with the ADC, about 2.2 V lit and about 0 V dark (`kSignalHighAboveMv`). No pull resistor: a pull-down pulled the signal to 0 V. A digital wake on this pad needs at least about 2.5 V, so dock mode uses standby and never deep sleep |
| | Charge-done (green) | Not read | The green pad is no longer connected. Charged is worked out from the cell voltage with the LED dark |
| **LCD backlight** | Backlight on/off through an external transistor (`hardware::kBacklightPin`) | `38` (header MOSI, right pin 14) | Active high (`kBacklightOnLevel`). The board has no backlight driver, so the transistor and its gate pull-down must be added |
| **Charger input sense** | Midpoint of a 1 MOhm / 1 MOhm divider on the charger's 5 V input, read with the ADC (`hardware::kConnectorSensePin`) | `2` (header A1, left pin 5; ADC1 channel 1) | About 2.5 V plugged in, 0 V unplugged. No pull resistor. Read with `analogReadMilliVolts`, not as a digital input. GPIO1-10 are the only pins readable while Wi-Fi runs |

GPIO0, GPIO3, GPIO45 and GPIO46 are boot straps or the RGB LED, and GPIO48 drives the board's SCK LED.
Do not assign them. GPIO19/20 are USB, and GPIO26-37 are flash and in-package PSRAM.
