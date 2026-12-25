# Inventatory Scanner R1 firmware coding-agent guide

This document is the authoritative repository-level operating guide for coding
agents (Codex, Gemini CLI, Claude, and autonomous tools) working on the
Inventatory Scanner R1 firmware.

The goal of this guide is to enable autonomous agents to make safe, verified, and
minimal changes without compromising firmware correctness, mutual transport
security, offline data durability, or existing user work.

---

## 1. Agent autonomy boundaries

To prevent irreversible hardware damage, data loss, or repository pollution,
coding agents must operate within explicit operational boundaries:

### Permitted autonomously
- Inspecting source code, configuration headers, tests, and documentation.
- Editing files strictly within the user-assigned task scope.
- Executing non-destructive static checks and firmware compilations (`pio run`,
  `pio test --without-uploading --without-testing`).
- Running non-destructive embedded tests on attached hardware only when explicitly
  requested by the user.
- USB flashing of the Scan R1 with a plain upload that does not erase flash, for example
  `pio run -e waveshare_esp32s3_nano_usb -t upload --upload-port /dev/ttyACM0`. Before
  uploading, check that no other process holds the serial port. Do not stop another
  process to free the port without asking the user first.

### Prohibited without explicit authorization
- **Never erase the device's flash** (`pio run -t erase` or `esptool.py erase_flash`). Erasing removes the stored Wi-Fi and pairing data. A plain USB upload is permitted (see above).
- **Never trigger over-the-air updates** (`tools/ota_serve.py` against a device, or offering an update from the desktop).
- **Never erase NVS partitions or trigger provisioning resets** (`SetupStateStore::clear()`).
- **Never perform destructive electrical or hardware testing**.
- **Never push git branches, open public PRs, create git tags, or publish releases**.
- **Never create git commits** unless the user prompt explicitly requests a commit.
- **Never discard, overwrite, or revert unrelated working-tree modifications**.

> [!CAUTION]
> A general user request to "build", "test", or "verify" firmware grants authority
> to compile binaries and run non-flashing static checks. The USB flashing described
> above is permitted without asking. It does **not** grant authority to erase flash,
> use over-the-air updates, or reset stored credentials.

---

## 2. Authoritative documentation references

Before proposing or modifying firmware behavior, consult the authoritative
specifications in the tree:

- `README.md`: overview, build and test commands, and the documentation map. The hardware pinout is in section 3 of this file.
- `SECURITY.md`: how to report a vulnerability.
- `docs/ota-protocol.md`: the signed update package and pull protocol.
- [Shared transport v1 protocol specification](https://github.com/Kwiatens/Inventatory-Software/blob/main/docs/scanner-transport-security.md): replay counter
  mechanics and 8 KiB response-body bounds.

Do not guess protocol or hardware requirements when an authoritative document exists.

---

## 3. Project overview and hardware specifications

Inventatory Scanner R1 is an embedded C++17 firmware application running on the
Waveshare ESP32-S3-Nano microcontroller board.

### Target microcontroller
- **MCU**: Espressif ESP32-S3 (dual-core Xtensa LX7, 240 MHz).
- **Internal RAM**: ~320 KB internal SRAM.
- **External PSRAM**: 8 MB in the ESP32-S3R8 package, not enabled in the build. Dynamic heap memory is
  still strictly constrained to internal SRAM.
- **Flash**: 16 MB SPI flash (W25Q128) on Quad I/O (`qio`, 80 MHz). `partitions.csv` uses the first 6.3 MB.
- **USB**: Native USB CDC enabled at boot (`ARDUINO_USB_CDC_ON_BOOT=1`).
- **Wireless**: Wi-Fi 4 (802.11 b/g/n, 2.4 GHz) and Bluetooth Low Energy (BLE 5.0).

### Flash partition layout (`partitions.csv`)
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

*Historical build reference*: At git revision `5a35df1`, a release build consumed
1,450,997 bytes of flash (88.6% of the 1,638,400-byte `app0` of that time) and 77,300 bytes of boot RAM (23.6% of
internal SRAM). These figures represent point-in-time measurements, not fixed limits.

### Pinned hardware wiring and peripherals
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
| **Charger LED signal** | The UPS module's charging signal, high while the cell charges (`hardware::kChargingLedPin`), through a 1 MOhm / 1 MOhm divider | `4` (header A3, left pin 4; ADC1 channel 3) | Read with the ADC, about 2.2 V lit and about 0 V dark (`kChargeLedLitAboveMv`). No pull resistor: a pull-down pulled the signal to 0 V. A digital wake on this pad needs at least about 2.5 V, so dock sleep stays off (`kDockSleepWakeReliable`) |
| | Charge-done (green) | Not read | The green pad is no longer connected. Charged is worked out from the cell voltage with the LED dark |
| **LCD backlight** | Backlight on/off through an external transistor (`hardware::kBacklightPin`) | `38` (header MOSI, right pin 14) | Active high (`kBacklightOnLevel`). The board has no backlight driver, so the transistor and its gate pull-down must be added |
| **Charger input sense** | Midpoint of a 1 MOhm / 1 MOhm divider on the charger's 5 V input, read with the ADC (`hardware::kConnectorSensePin`) | `2` (header A1, left pin 5; ADC1 channel 1) | About 2.5 V plugged in, 0 V unplugged. No pull resistor. Read with `analogReadMilliVolts`, not as a digital input. GPIO1-10 are the only pins readable while Wi-Fi runs |

GPIO0, GPIO3, GPIO45 and GPIO46 are boot straps or the RGB LED, and GPIO48 drives the board's SCK LED.
Do not assign them. GPIO19/20 are USB, and GPIO26-37 are flash and in-package PSRAM.

---

## 4. Mandatory invariants vs. implementation choices

To maintain architectural integrity while allowing bug fixes and improvements,
agents must distinguish between immutable invariants and mutable implementation details:

### Mandatory invariants (Must never be broken)
1. **Zero sensitive logging**: Passwords, Wi-Fi credentials, pairing tokens,
   HMAC keys, raw GM65 UART receive buffers, and decoded barcode payloads must
   never be output to Serial or network debug messages. Enforced in CI by `tools/check_logging.py`. The device log can also be sent
   over the air (`deviceLog`), so every line the firmware writes must pass this rule.
2. **Mutual authentication & directional keys**: Every `POST /api/v1/device/sync`
   request must be signed with HMAC-SHA-256 using the derived `client-to-server`
   key. Every response must verify the MAC using the derived `server-to-client`
   key.
3. **Replay resistance & monotonic counters**: Request counters must increment
   monotonically and be reserved in NVS before transmission. A gap at every start keeps
   them from repeating when NVS fails.
4. **Strict response bounds**: Response bodies must not exceed 8,192 bytes
   (`kMaxHttpBodyBytes`). Exact decimal `Content-Length` is mandatory; chunked
   transfer encoding is rejected. Headers must not exceed 1,024 bytes.
5. **Fail-closed parsing**: Any signature mismatch, malformed JSON, truncated
   body, or unknown status string invalidates the entire response.
6. **Data durability**: Committed outbox events must survive power loss, resets,
   and network failures. An event must remain queued until the server's acceptance
   is confirmed and the queue index update is durably committed to NVS.
7. **Concurrency boundaries**: No U8g2 display rendering or keypad polling may
   occur from Core 0 (Network worker). No blocking network calls may occur from
   Core 1 (UI loop), except the signed firmware update exception in section 6.
8. **NVS namespace safety**: NVS namespace identifiers must not exceed 15
   characters (plus null terminator). Calling `clear()` on the outbox namespace
   is prohibited.
9. **Memory safety**: Bounded buffers on all external inputs (raw GM65 UART
   frames <= 1,024 bytes, accepted decoded barcode payloads <= 512 bytes, and
   manufacturer part numbers <= 64 chars). No unbounded heap allocations.

### Implementation choices (May evolve with proper justification)
- The internal breakdown of helper methods across `inventatory_scan_app_*.cpp`.
- The specific choice of synchronization primitives (e.g. FreeRTOS mutexes vs. queues).
- The exact layout of individual UI screens, provided they fit the 128x64 display.
- Optimization of NVS slot representations, provided backward compatibility and
  atomic commitments are preserved.

---

## 5. Subsystem architecture and repository map

```text
├── boards/                     # Custom PlatformIO board definitions
│   └── waveshare_esp32s3_nano.json
├── docs/                       # Protocol spec, wiring notes, error-screen images
├── examples/                   # Standalone smoke-test examples
│   └── gmg12864_spi_test/      # Independent SPI display verification
├── include/                    # Protocol definitions and core parsing algorithms
│   ├── InventatoryScanCore.h   # Barcode parsing, AIM stripping, DataMatrix decoding
│   ├── InventatoryScanErrorCodes.h # Error codes shown on the LCD (numbers run 01, 02, ... with no gap per area)
│   ├── InventatoryScanHttp.h   # HTTP status constants and bounding limits
│   ├── InventatoryScanOutbox.h # Outbox serialization structures and queue models
│   ├── InventatoryScanSecurity.h # HMAC-SHA-256 and directional key derivation
│   ├── InventatoryScanSync.h   # JSON sync request/response data models
│   └── InventatoryScanUiPolicy.h # Display truncation and scan preemption policies
├── partitions.csv              # Flash partition map (NVS, app0, app1, outbox)
├── platformio.ini              # Pinned build environments and direct dependencies
├── src/
│   ├── main.cpp                # Boot entrypoint, CDC init, lifecycle orchestration
│   ├── app/                    # Central application state machine & workers
│   │   ├── inventatory_scan_app.h/.cpp       # State machine, power modes, orchestration
│   │   ├── inventatory_scan_app_input.cpp   # Keypad dispatch, quantity composition
│   │   ├── inventatory_scan_app_network.cpp # FreeRTOS network task & HTTP client
│   │   ├── inventatory_scan_app_ota.cpp     # Signed update: offer, consent, download, recovery
│   │   └── inventatory_scan_app_ui.cpp      # View-model mapping and LCD updates
│   ├── config/                 # Pinned pins, versioning, and configuration
│   │   ├── config.example.h    # Tracked template for private settings
│   │   ├── config.h            # Private, uncommitted build configuration (ignored)
│   │   ├── hardware.h          # LCD GPIO, contrast, and recovery constants
│   │   ├── ota_keys.h          # Public keys trusted to sign updates (two slots; empty = no Wi-Fi updates)
│   │   └── version.h           # Firmware version, product, hardware and security counter
│   ├── display/                # Graphic LCD driver subsystem (U8g2)
│   │   ├── display_controller.h/.cpp # Contrast persistence & frame scheduling
│   │   ├── display_model.h     # UI view models, menu trees, connectivity states
│   │   ├── display_renderer.h/.cpp # U8g2 rendering routines, layout, fonts
│   │   └── display_style.h     # UI typography, icons, and layout geometry
│   ├── gm65/                   # GM65 1D/2D imaging scanner UART driver
│   │   └── gm65_scanner.h/.cpp # UART serial polling, configuration, hardware trigger
│   ├── log/                    # Device log: serial mirror and the over-the-air UDP broadcast
│   ├── keypad/                 # Keypad matrix driver
│   │   └── keypad.h/.cpp       # 4x4 matrix scanning, debouncing, key event dispatch
│   ├── ota/                    # OTA image confirmation and rollback report
│   │   └── firmware_validity.h/.cpp  # Confirms a pending image after a healthy start or before a deliberate power off;
│   │                                 # stores the minimum security counter once an update is confirmed
│   ├── net/                    # HTTP client and transport
│   │   └── inventatory_client.h/.cpp # Endpoint discovery, HMAC signing, HTTP transport
│   ├── setup/                  # BLE provisioning
│   │   ├── ble_provisioning.h/.cpp   # Arduino BLE (Bluedroid) service, passkey pairing
│   │   └── setup_state_store.h/.cpp  # NVS store for Wi-Fi and pairing secrets
│   ├── power/                  # LiPo voltage sense (battery_monitor)
│   └── storage/                # Persistent NVS storage engines
│       ├── device_settings_store.h/.cpp # Contrast, display options, counters
│       └── outbox_store.h/.cpp # 128-slot durable FIFO outbox queue (FW-001)
├── test/
│   └── test_inventatory_scan_core.cpp # Embedded Unity unit test suite
└── tools/
    ├── check_error_codes.py    # Error-code numbering, use, test catalogue and public reference check
    ├── check_logging.py        # Zero sensitive logging check (CI)
    ├── dev-harness/            # LCD contact sheet, drawn by the real display code
    ├── device_log_listener.py  # Shows the over-the-air device log when it is enabled for bench work
    ├── ota_serve.py            # Serves a signed .ota to a paired scanner, for tests without the desktop
    ├── sign_firmware.py        # Signing key, package signing and checking (owner's PC only, never CI)
    └── test_ota_tools.py       # Tests for the two tools above
```

---

## 6. Concurrency and FreeRTOS task boundaries

The firmware utilizes both ESP32-S3 cores using FreeRTOS:

### Core 1: Application and UI thread (Main loop)
- Runs standard Arduino `setup()` and `loop()`.
- Owns `InventatoryScanApp` state transitions.
- Polls GM65 UART and parses barcode symbologies.
- Scans and debounces the 4x4 keypad matrix.
- Drives U8g2 display rendering and contrast updates.
- Runs the signed firmware update (`serviceOta()`, `src/app/inventatory_scan_app_ota.cpp`):
  the offer request, then, after the user presses A, the chunk download into the inactive
  partition. This is the only blocking network exception on Core 1. It uses `client_`
  only when an update was requested with setup complete and saved Wi-Fi,
  `networkPauseAcknowledged_` is true (the worker has stopped using `client_`), and Wi-Fi
  is connected. Progress is drawn between chunks.

### Core 0: Background network worker task
- Runs `networkTaskEntry` pinned to Core 0 with dedicated stack (8,192 bytes).
- Manages background Wi-Fi connection and reconnect backoff.
- Resolves mDNS service endpoints (`_inventatory._tcp`).
- Executes blocking HTTP sync requests (`client_.postSync`).
- Dispatches offline outbox events.

### Cross-core synchronization rules
1. **Display isolation**: Core 0 (Network worker) must **never** call `display_`,
   U8g2 methods, or keypad polling. All visual updates and hardware input remain
   on Core 1.
2. **Non-blocking UI**: Core 1 must **never** initiate blocking network calls,
   except the signed firmware update under Core 1 above. Jobs are passed to Core 0 via
   `queueSyncJob()`.
3. **Shared state protection**: Multi-field structures between Core 0 and Core 1
   are protected by `networkMutex_`. Lock contention must be minimal; do not hold
   `networkMutex_` during network I/O or display rendering.
4. **Atomic flags**: Single-variable state (`networkStarted_`, `networkPaused_`,
   `networkPauseAcknowledged_`, `powerMode_`, `wifiStarted_`, `lastSyncAttempt_`,
   `networkMutex_`) uses `std::atomic<T>`.
5. **Task lifecycle handshake**: When entering BLE provisioning or a firmware update,
   Core 1 signals `networkPaused_ = true` and must await `networkPauseAcknowledged_`
   before touching shared NVS namespaces or modifying radio states.

---

## 7. Data durability, failure handling, and NVS persistence

Offline durability is managed by `OutboxStore` in its own ESP32 Non-Volatile Storage
(NVS) partition, `outbox` (`0x40000` / 256 KiB). Everything else uses the default
`nvs` partition (`0x5000` / 20 KiB).

### NVS storage layout & namespace rules
- **Namespaces**:
  - `inv_outbox`: Offline scan queue, in `outbox`. Older firmware kept it in `nvs`, in 16
    slots: `load()` copies such a queue, and the old one rules until the new header is
    stored. The old copy is erased only when this firmware is confirmed, so a rollback finds
    it. After a takeover the event numbers jump by a million: older firmware that runs again
    counts on from the old end, and two scans must never share an id. Scans it made are
    added behind the others at the next update.
  - `inv_setup`: Provisioned Wi-Fi credentials and 32-byte pairing token.
  - `inv_device`: Persisted display contrast and device preferences.
  - `inv_ota`: The minimum security counter for signed updates (`min_counter`).
- **Failed reads**: `Preferences` answers a failed read with the default value, as if the key were missing. Never
  overwrite, erase or ask for something because of one such read: repeat it with `readSucceeds()`
  (`src/storage/nvs_retry.h`), and let a value that must not be lost read as invalid, not as zero.
- **Failed lookups**: after one failed flash access NVS (ESP-IDF 4.4) gives up the page. Its keys look missing, however
  often they are asked for, until the partition is opened again. Before a missing key in `outbox` counts as missing,
  `OutboxStore::lookUp()` asks `nvs_get_stats()`, which fails while a page is given up. `OutboxStore::reload()` opens
  the partition again. `nvs` is shared with the Wi-Fi driver, so only a restart opens that one again. After a failed
  write there, a new pairing shows `SAVE FAILED`, an erased one shows `PAI-04`, and the scanner restarts. Before that
  nothing of ours writes to `nvs`, and opening a new namespace writes too: it could take the last free page, and the
  Arduino core erases a partition without one.
- **Hidden pages**: one failed read while NVS opens a partition can hide its newest page, and `nvs_get_stats()` still
  reports no error. So a queue or a pairing that seems to be missing at the start is looked for again after another
  opening (`OutboxStore::load()`, `SetupStateStore::open()`).
- **Old values that come back**: a value written while a page is given up leaves its old copy on that page, and the
  copy can win at a later restart. So a write counts only when flash still answers after it
  (`OutboxStore::written()`), and after one that does not count, `ready()` opens the partition again before the next
  write. `reload()` gets rid of a copy: it writes the header once more and opens the partition again. For the same
  reason the request number in `inv_setup` jumps by about a million at every start, and is written again until the number
  that is found is the saved one (`SetupStateStore::startCounter()`): the PC refuses a number that it has seen. Test
  every change here with `host-tests/nvs/`, which runs the original NVS library.
- **A header that is gone**: one failed write of `hdr` can erase the old value too (`Storage::writeMultiPageBlob`), and
  so can one failed read while the partition opens (`Storage::eraseOrphanDataBlobs`). The scans are still there, so
  `findStoredQueue()` goes on with the last header of this start, or finds the queue by the numbers of its scans.
- **15-character namespace limit**: NVS namespace strings must not exceed 15
  characters plus null terminator. Longer strings fail silently with `KEY_TOO_LONG`.
- **Per-record keys**: Each event is stored under its own key (`e0` through `e127`),
  coordinated by a small header (`hdr`). `peek()` reads it from flash, so a long queue
  takes no RAM. A repair writes into the other set, `f0` through `f127`, and the header version says which set is live (5 for `e`, 6 for `f`).
- **Event ids**: `<device id>-<sequence>`. The desktop deduplicates on this id, so a
  sequence must never restart at a value already used. A new outbox (no `hdr` and no scans) starts
  at `freshOutboxSequenceStart(esp_random())`, which is a random odd value below 2^31.
- **Header validation**: A header is trusted only when its size, magic, version and
  every field are in range (`outboxHeaderFieldsValid`). Out-of-range values are never
  clamped. Versions 5 and 6 are this layout (see the repair rule above). A header of any
  other version is read through its first 16 bytes (magic,
  version, count, head, reserved, event sequence), which every layout keeps at the same
  offsets (`static_assert`s in `outbox_store.h` and `outbox_store.cpp`). If it holds no
  scans, it is replaced by this layout's empty header and keeps its event sequence, so
  an update does not block scanning. If it holds scans, or has no usable sequence, it is
  left untouched, the queue is marked unreadable, and the repair menu is the only way to
  remove it. A future layout must keep the first 16 bytes as they are, or add a migration.

### Outbox failure handling and persistence guarantees
Agents must observe the three distinct failure domains:

1. **Rejecting invalid operations**:
   - An event with an empty code, a code exceeding 64 characters, or a quantity
     delta of `0` is rejected immediately (`EnqueueResult::Rejected`) without
     mutating NVS or in-memory state.
2. **Handling scans that cannot be persisted**:
   - If the queue is at capacity (`kCapacity = 128`), enqueue returns
     `EnqueueResult::QueueFull`.
   - If NVS rejects a write, enqueue returns `EnqueueResult::StorageFailed`.
   - In both failure cases, `queueEvent()` displays an explicit failure screen
     on the LCD (`QUEUE FULL` or `STORAGE ERROR`) and aborts.
   - **Requirement**: A scan that cannot be durably stored must **never** be
     presented to the user as successfully queued.
3. **Retaining previously committed events**:
   - Outbox popping uses a two-phase staged commit:
     1. The server response is validated (correct HMAC, matching request counter,
        valid JSON).
     2. `prepareOutboxPop()` calculates the staged head and count.
     3. `writeHeader()` commits the updated queue header to NVS **before** memory
        state is updated or the slot payload is erased.
     4. If the NVS header write fails, the pop aborts and the event remains queued.
   - **Requirement**: Committed events must survive Wi-Fi drops, server 4xx/5xx
     errors, authentication rejections, malformed server responses, unexpected
     MCUs resets, and NVS write errors.
   - **Blocked head**: if the desktop keeps rejecting the oldest event (authenticated
     4xx or 5xx, or the head never appears in `acceptedEventIds`, five times in a row),
     the Ready screen shows "Sync blocked". The rule is `BlockedHeadTracker`. Only an operator-confirmed Menu action
     (`3  Discard stuck scan`, then `A`) removes it, through the same staged `pop()`.
     Events are never dropped automatically.
4. **Power-loss recovery**:
   - Enqueue writes the record slot **first** and the header **second**. A power cut
     leaves an unreferenced slot that is overwritten later; it never produces a
     header pointing to unwritten data.
   - Pop writes the header **first** and erases the slot **second**. A power cut
     leaves an orphaned slot outside the queue range, safely ignored on reboot.
   - Calling `prefs_.clear()` on `inv_outbox` is strictly prohibited. `eraseOldQueue()` may clear
     the old place in `nvs`, only when all of it is in `outbox` and the firmware is confirmed.
   - Operator-confirmed repair of a queue that cannot be read writes the salvaged
     events into the other slot set, then commits the header, then erases the old slots.
     The live queue is untouched until the header commit, so a power cut before it leaves
     the queue unreadable and repairable again. A power cut after it leaves the salvaged
     queue, so no event is lost or queued twice. The repair never clears the namespace.
   - Operator-confirmed discard of an unreadable header writes the empty header first and
     erases both slot sets afterwards.

---

## 8. Transport v1 security and protocol invariants

The firmware interacts with the desktop application via `POST /api/v1/device/sync`.
The security architecture is defined in `InventatoryScanSecurity.h` and must be
preserved:

### Mutual authentication & key derivation
- **Root pairing secret**: A 32-byte cryptographic random secret (represented as
  64 hexadecimal characters) provisioned via BLE. Pairing uses a passkey shown on the device LCD that changes after every attempt; three failed attempts or a five-minute advertising window lock pairing until `A` is pressed on the device.
- **Directional keys**:
  - Request key: `HMAC-SHA256(rootToken, "Inventatory Scanner R1 transport v1 client-to-server")`
  - Response key: `HMAC-SHA256(rootToken, "Inventatory Scanner R1 transport v1 server-to-client")`
- **Request MAC calculation**: Computed over:
  `"Inventatory Scanner R1/v1\nrequest\n" + method + '\n' + path + '\n' + deviceId + '\n' + counter + '\n' + body`
- **Response MAC calculation**: Computed over:
  `"Inventatory Scanner R1/v1\nresponse\n" + counter + '\n' + status + '\n' + body`
- **Constant-time comparison**: Response MAC verification must use constant-time
  comparison (`transportMacMatches`) to prevent timing side-channels.

### Replay protection & request counters
- Request counters are unsigned 64-bit integers (`uint64_t`).
- The device saves a number ahead of every counter that it uses (`SetupStateStore::startCounter`). Each start skips a block
  of about a million and uses the next one, so a reset or a failed write skips counters but does not reuse one. The
  saved number counts only after it was read back, because a failed write can leave an older one next to it. Failed
  requests are retried with newly incremented counters.
- The desktop rejects any request with a counter less than or equal to the highest
  accepted counter.

### Bounded response contract
- **Max HTTP response body**: Exactly 8,192 bytes (`kMaxHttpBodyBytes`).
- **Max HTTP response headers**: Exactly 1,024 bytes (`kMaxHttpHeaderBytes`).
- **Transfer encoding**: Chunked transfer encoding is rejected. Decimal
  `Content-Length` header is mandatory and must match the received body length.
- **Fail-closed response handling**: Responses violating size limits or containing
  invalid HMACs, unknown status strings, or malformed JSON are dropped. The outbox
  event is retained for subsequent retry.

---

## 9. Display and UI interaction model

- **Display**: 128x64 GMG12864-06D SPI LCD driven by U8g2.
- **Noise mitigation**: High-frequency SPI noise can corrupt ST7565 column/page
  pointers. The display controller re-applies top-of-frame recovery commands
  every 250 ms (`kLcdStartLineRecoveryIntervalMs`) without re-transmitting the
  full framebuffer.
- **Text layout**: The screen width is 128 pixels. Text must be clipped or
  truncated using `InventatoryScanUiPolicy.h` helpers (`displayClippedPrefixLength`).
- **Keypad controls**:
  - `A`: Confirm action, Add stock (+qty), or lower display contrast.
  - `B`: Remove stock (-qty), or raise display contrast.
  - `C`: Menu toggle from Ready; Back, Cancel, or Dismiss elsewhere.
  - `D`: Move quantity cursor; advance to next Quick Labels page.
  - `#`: Short press deletes selected quantity digit, and on the main screen or in the menu opens the
    scanner fault screen while the fault mark shows; holding `#` (from the idle screen only) opens the "Pair with new PC?"
    confirmation; `A` confirms the reset.
  - `D` hold (about 1.8 s, `*` not pressed): toggles standby; ignored unless on the idle screen, and does not enter standby while an OTA update is requested.
  - `*` hold (`D` not pressed): after 1 s a warning shows a countdown bar, and releasing `*`
    or pressing `D` or `#` cancels it. Holding to 4 s powers off into deep sleep: the `›i` sinks behind the
    glass, and the chip sleeps once `*` is released. Ignored unless on the idle screen, during setup, or
    during an OTA request. `*` is armed only after it has been seen released since boot. A press of `*`
    wakes the chip, which restarts the firmware and blooms the mark in on the boot splash.
  - `*` + `D` hold (about 1.8 s): requests an OTA update; ignored if setup is incomplete.
  - `0`-`9`: Numeric digit entry or direct menu selection.
- **Scan responsiveness**: The scanner remains active while ordinary menus are open;
  scanning immediately aborts menu navigation and returns to the inventory workflow.
  Scanning is paused only during BLE pairing, standby, destructive confirmation
  dialogs, OTA updates, or active label printing.
- **Top bar battery**: The right-hand slot cycles through the status, the battery level and
  the runtime estimate (`headerPageAt`). The time left is the charge over the average awake load, so it means time left
  awake. It counts down with the clock and moves toward a new estimate by at most 3% a minute, so it never jumps. It is
  rounded: minutes under an hour, "2h 15m" under 3 hours, whole hours under a day, then days ("1.8 d left"). A "~"
  marks a charge estimate that is still uncertain (`kBatteryApproximateSigma`), or a charge time from the prior rate.
  While the dock supplies power the status reads "Charging", or "Charged" once the cell is full and the
  charger LED is dark. A bolt sits left of the battery icon while the dock supplies power. The dock connect and
  disconnect show a short full-screen card (`showBatteryCard`); it appears on the Ready screen only.
- **Top bar fault mark**: A two-pixel `!` sits at the right corner of the top bar while the scanner is not
  running (`scannerFaultShown`). It is hidden in standby. While it shows, the main screen and the menu
  offer `# Fault info`, and that screen gives the code (`kScannerFaultCode`, `SCN-01`) and what to check.
  The mark is drawn for any standing problem (`problemMark`), not only the scanner.
- **Standing problems**: The scanner, an unreadable queue (`STO-03`), a blocked sync (`SYN-01`) and a
  battery reading that cannot be trusted (`PWR-01`) each have a code. While several stand, the main screen
  and the fault screen show one code at a time and move to the next every `kFaultRotateMs`
  (`faultRotationIndex`). `#` explains the code on show.
- **Battery safety**: A reading outside `kBatteryMinimumValidMv` to `kBatteryMaximumValidMv` is an
  unreadable divider or a wrong reading and never warns or powers off. After `kBatteryTripSamples`
  such readings in a row it is a standing problem (`PWR-01`). A low or empty battery is a warning with no
  code. Low and critical thresholds need `kBatteryTripSamples`
  consecutive one-second samples. The low warning latches and powers off after 60 s unless the dock connects.
  A low cell that is not docked is refused at boot with a notice, then the chip sleeps again. The
  refusal uses the estimate, and the voltage only at or below `kBatteryFloorMv`: a load sags the reading, so a
  sagged reading at boot does not refuse a cell the gauge holds above the low threshold. The percent comes from `BatteryGauge`, a
  one-state Kalman filter: the load the firmware draws is counted out, and every 10 s the voltage, smoothed and corrected for
  the load's sag (`kBatteryInternalMilliohms`), corrects it by how far each can be trusted. A radio burst barely moves it, and
  the charger's raised voltage is never read. On battery the shown percent falls one point per 30 s at most and rises only
  past a 3-point margin. The gauge learns one scale for the load guesses (`load_ppm`), over spans
  of 10% of the cell; a span in progress is stored (`learn_used`, `learn_corr`) and goes on after less than 30 min off. At boot, the time off (kept in RTC
  memory through deep sleep) decides the weight of the first reading: after 30 min or more off, or an unknown time, it is a
  resting voltage and a stored charge that disagrees is replaced. While charging, a stored charge is only lowered, by more
  than `kBatteryRestoreTolerancePercent`. Undocked, a cell at or below `kBatteryFloorMv` is critical whatever the percent says.
- **Device log over the air**: off in a release (`kLogOverAirEnabled` is false), because any host on the network can
  read it. Set to true for bench work: each line of the serial log is then also broadcast as one UDP datagram on
  `kLogUdpPort` (5140) to the local network, as `<milliseconds> <text>`. `tools/device_log_listener.py` shows it on a
  PC on the same Wi-Fi. While Wi-Fi is down the newest lines are kept (`kLogLineSlots`).
- **Backlight**: `Off`, `On`, or an Auto idle timeout (1, 3, 5, 10 min), set under Device
  settings / Display. The warnings and pairing keep the backlight on whatever the setting says.
- **Energy saving**: a switch under Device settings / Energy, off by default. When on, the device
  sleeps (standby) after 1, 3, 5, 10 or 30 min idle, and turns off (deep sleep) after 1, 5, 10 or
  30 min or 1 hour asleep, or never. The delays are counted from the last key press or scan and
  from the moment it sleeps. Only the Ready screen with nothing in progress starts the sequence, so
  a menu, a quantity being typed, an error, a warning or an update keeps the device awake. Before
  each step a 30 s countdown shows on screen. A key press or a scan cancels it: a key press does
  nothing else, a scan is handled as usual. A device asleep on this timer wakes on a short key press.
  After the automatic power off only `*` wakes it, and it restarts. Holding `D` still toggles
  standby as before. On the charger (charging or charged) the device is never put to sleep by this timer.
- **Battery capacity**: page 2 of the Energy screen (`D` moves between the two pages). Type the capacity in mAh,
  100 to 9999, and `A` saves it; `C` leaves it unchanged. Stored under `batt_mah` in `inv_device`, default 3400. The
  stored charge is a share of the cell (`soc_ppm` in `inv_battery`) and the charge rate is on the 1300 mAh reference scale
  (`kBatteryReferenceCapacityUah`), so a change keeps the
  shown percent.
- **Dock mode**: row 4 of the Energy screen, off by default and independent of the energy saving
  switch. While it is on, the device goes to standby about 5 s after the charger is plugged in
  (`kDockPowerOffDelayMs`), and taking the charger off brings it back at once. Standby keeps the chip awake
  and polls the charger input every `kChargerSampleIntervalMs`, because a deep sleep cannot be woken by the
  charger pins with the current divider. Dock mode is skipped while a menu or a quantity is in progress.
- **Charge state**: the charger LED signal (GPIO 4) says charging; the charger input (GPIO 2) says plugged in.
  Charged is plugged in, the LED dark and the cell at or above `kBatteryChargedMv`. A plugged-in charger that is
  not charging does not protect a low cell: the discharge thresholds still apply. A plug-in does not wake a
  device that is off until the charger pins reach at least about 2.6 V.

---

## 10. Build, test, and verification workflows

### Clean-checkout setup
Bootstrap the uncommitted private build configuration:
```powershell
Copy-Item src/config/config.example.h src/config/config.h
```

### Build firmware targets
```powershell
# Build standard USB firmware (default environment)
pio run -e waveshare_esp32s3_nano_usb
```

Updates over Wi-Fi are signed packages of this same image (docs/ota-protocol.md).

### Unity test image compile-only check (no device required)
Compiles the embedded Unity test image to verify types, syntax, and links without
requiring connected hardware:
```powershell
pio test -e waveshare_esp32s3_nano_usb --without-uploading --without-testing
```

Hardware assertion execution uploads and runs the Unity assertions on an
attached Scan R1 board:
```powershell
pio test -e waveshare_esp32s3_nano_usb
```

### Host unit tests (no device required)
Builds the same Unity suite for the desktop, with stand-ins for the Arduino, ESP-IDF, NVS and
mbedtls APIs (`host-tests/shim/`), and runs it. It also runs the whole firmware, `src/main.cpp`
included, against a fake keypad, scanner module, PC and flash (`host-tests/app/`), and the queue and the
pairing on the original NVS library with failing flash (`host-tests/nvs/`):
```bash
make -C host-tests test
make -C host-tests SANITIZE=address,undefined test   # what CI runs
make -C host-tests CXX=clang++ CC=clang BUILD=build/race SANITIZE=thread race-test   # data races
```
This executes assertions on a 64-bit host. It does not exercise the ESP32 toolchain,
real flash or hardware timing.

### Error-code catalogue check
Run after any change to `include/InventatoryScanErrorCodes.h`, to a code's use in `src/`,
or to the public reference. CI runs it without the site path. The site path also checks the
public reference lists the same codes, in the same order:
```bash
python3 tools/check_error_codes.py
python3 tools/check_error_codes.py --site path/to/Inventatory-Site/src/content/docs/docs/scanner/error-codes.md
```
A gap fails the check: `SCN-01` followed by `SCN-03` is an error. To remove a code, renumber the rest
of its area and update the public reference and this file in the same change. The removal goes in the pull request's Changelog section.

### Standalone display smoke test
```powershell
pio run -d examples/gmg12864_spi_test -e waveshare_esp32s3_nano
```

### CI security audit checks
Verify the zero sensitive logging policy. The check reads each source file whole, so a logging call split
over several lines is covered, and it fails on any `deviceLog`, `Serial` or `sendDebugMessage` call that
names a barcode, Wi-Fi credential, token, OTA password or pairing passkey:
```bash
python3 tools/check_logging.py
```

### Verification hierarchy (Reporting rules)
When reporting verification results, agents must distinguish between verification tiers:
1. **Compilation / Static build**: Proves syntax and link validity. Does **not**
   prove runtime behavior or assertion success.
2. **Automated Unity compilation**: Proves test harness compiles. Does **not**
   mean tests ran unless executed on hardware or on the host.
2a. **Host execution** (`make -C host-tests test`): Executes the shared suite and the
   host-only durability tests on the desktop. It proves the logic, not the device
   build, real NVS or hardware timing.
3. **Embedded hardware execution** (`pio test -e waveshare_esp32s3_nano_usb`):
   Executes assertions on a physical ESP32-S3 over serial.
4. **End-to-end integration**: Validates live HTTP/HMAC exchange against the
   Inventatory desktop application.

Agents must state explicitly which level was executed and must never claim a test
"passed" if it was only compiled.

---

## 11. Audit rules, testing and releases

Rules that came out of the firmware audit. Keep them:

- Refuse HTTP host names with non-DNS characters (`isSafeHttpHostName`). Wipe derived
  keys with `wipeSecret`.
- Never call `WiFiClient::setTimeout` (it takes seconds). Use `connect()` with 1500 ms;
  the host shim fails the build otherwise.
- BLE pairing uses `ESP_BLE_SM_ONLY_ACCEPT_SPECIFIED_SEC_AUTH`. No legacy pairing.
- Draw `esp_random()` only after the radio has started (`BLEDevice::init`).
- Call `WiFi.persistent(false)` before any `WiFi.mode()`. Erase `nvs.net80211` at boot
  and on re-pair.
- Drop a pinned mDNS answer after three unsigned exchanges.
- Cut UTF-8 only at character boundaries. Refuse `\u0000` and repeated member names in
  sync responses, and a NUL in any BLE field.
- Clear `networkPauseAcknowledged_` before requesting a new pause. BLE status is written
  only from Core 1.
- Refuse a label QTY above 99999: the amount field has five digits.
- A 5xx, or a signed but unreadable 200, counts toward "Sync blocked".
- Confirm a pending OTA image before a deliberate power-off or re-pair restart. A
  start-up refusal leaves it pending.
- Device logging over the air stays off in a release build.

Testing:

- Unit tests run on the host (`host-tests/`) and as Unity tests on the board (`test/`).
  Host shims must never be more permissive than the real libraries. Use the fake clock.
- A change to what the user sees, or to when a scan is stored, sent or removed, gets an app test in
  `host-tests/app/` (`APP_TEST`, see `host-tests/README.md`).
- A host test of one class goes in `host-tests/tests/`, registered with its `register…Tests()` and
  `RUN_TEST`. Each test starts from empty NVS. No real time, sockets or unseeded
  randomness.
- A bug fix gets a test first, and it must fail without the fix.
- Keep locals in `test/` small (8 KiB loop stack). Read frame sizes from objdump
  (`entry a1, N`).
- A known defect uses `TEST_IGNORE_MESSAGE("KNOWN DEFECT: …")`. Never weaken an
  assertion. A release branch has no ignored test without an issue.
- Also run `python3 -m unittest discover -s tools -p 'test_*.py'`. After a package
  format change run `python3 test/make_firmware_package_vectors.py`. Coverage:
  `make -C host-tests coverage`.
- Both the device build and the host suite must pass before a merge.

Releases:

1. Bump `INVENTATORY_FIRMWARE_VERSION` in `src/config/version.h`. Raise
   `INVENTATORY_FIRMWARE_SECURITY_COUNTER` only for a security fix.
2. Run the host tests from a clean checkout and the history secret scan, then tag
   `vX.Y.Z`.
3. Take the CI artifact `firmware-<commit>` and check its sha256.
4. Sign on the owner's PC only, never in CI: `tools/sign_firmware.py sign`, then `verify`.
   Attach `firmware.bin`, its checksum and `firmware.ota`.
5. The private key never leaves the owner's PC. If it leaks, ship a release that trusts a
   new key in the second slot of `src/config/ota_keys.h`.

Never register a self-hosted runner. CI has no hardware job; hardware tests run on the
bench by hand.

Agents must not declare the firmware "release-ready" based solely on compilation
success or static analysis.

---

## 12. Change and commit standards

- **Format**: `type(scope): subject`. Imperative, lowercase after the colon, no full
  stop, 72 characters or fewer. A breaking change gets `!` after the scope.
- **Never** put prompts, conversation ids, local paths, credentials, device ids or real
  inventory data in commits, branch names or pull requests.
- **SPDX header**: every new first-party C, C++ or Python file starts with
  `// SPDX-FileCopyrightText: <year> Paweł Kwiatkowski` and
  `// SPDX-License-Identifier: GPL-3.0-only` (after a shebang, `#` in Python).
  Third-party code keeps its own licence and is listed in `THIRD_PARTY_NOTICES.md`.

- **Allowed types**: `feat`, `fix`, `refactor`, `perf`, `style`, `test`, `docs`,
  `build`, `ci`, `chore`, `revert`.
- **Allowed scopes**: the shared scopes `build`, `docs`, `project` and `release`,
  and the firmware scopes `app`, `display`, `keypad`, `net`, `ota`, `scan`,
  `security`, `setup` and `storage`.
- **Formatting**: Imperative present tense, lowercase start, no trailing period,
  72 characters or fewer.
- **Content**: Describe the change. Never include prompts, conversation IDs,
  credentials, device identifiers, or local paths. Do not commit build artifacts
  (`.pio/`, `src/config/config.h`).
- **Changelog**: Do not edit `CHANGELOG.md` in a feature branch. The completion summary (section 13)
  proposes the entry you would add, in Keep a Changelog form and plain user terms. The maintainer rewrites
  it, and the approved wording goes in the pull request's Changelog section, copied as written. Release
  notes are collected from those sections into `CHANGELOG.md` at release time.

---

## 13. Task completion and reporting requirements

When concluding any task, the agent must provide a factual summary containing:
1. **Summary of changes**: What was changed, why, and the rationale.
2. **Modified files**: Clickable file links to all touched paths.
3. **Verification executed**: Exact commands executed and their output (e.g. build
   succeeded, RAM/flash usage).
4. **Unexecuted checks**: Explicit list of checks that could not be run (e.g.
   physical hardware tests, live desktop sync) and why.
5. **Known discrepancies or remaining risks**: Any residual architectural
   concerns or unverified release-gate items.
6. **Changelog proposal**: For a user-visible change, the entry you would add (section 12), in Keep a
   Changelog form and plain user terms, for the maintainer to rewrite. Otherwise, state that the change is
   not user-visible.

---

## 14. Pre-commit checklist

- [ ] Authority: Checked `README.md`, `SECURITY.md`, and section 11.
- [ ] Autonomy: No flash erase, OTA deployment, or credential resets performed. Any USB upload was a plain upload, as section 1 allows.
- [ ] Memory safety: Zero dynamic `String` loops, bounded buffers, zero PSRAM respected.
- [ ] Concurrency: No display calls from Core 0 worker; no blocking network calls on Core 1.
- [ ] Persistence: NVS namespaces <= 15 chars; outbox pop staged before commit; pop failure retains event.
- [ ] Durability: Newly captured scans that fail NVS write show error banner and are not queued.
- [ ] Security: HMAC mutual auth, directional keys, monotonic counter reservation preserved.
- [ ] Zero logging: `python3 tools/check_logging.py` passes (no raw barcodes, UART buffers, or secrets logged).
- [ ] Verification: `make -C host-tests test` passes, `python3 tools/check_error_codes.py` passes, `pio test ... --without-uploading --without-testing` passes, and firmware builds pass.
- [ ] Working tree: No modified `config.h`, `.pio/`, `.bin` files, or unrelated user edits in diff.
- [ ] Changelog: `CHANGELOG.md` is not edited on this branch. The proposed entry is in the completion summary, and the approved wording is in the pull request's Changelog section.
- [ ] Commit format: Follows section 12. New source files carry the SPDX header.
