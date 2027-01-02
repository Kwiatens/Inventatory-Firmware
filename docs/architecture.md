# Architecture

How the scanner's firmware is put together. Read it before you change how the scanner behaves. The rules that every change keeps are in [AGENTS.md](../AGENTS.md). More detail is in these pages:

- [behavior.md](behavior.md): what the keys and screens do, battery, energy saving and dock mode
- [storage.md](storage.md): what is in flash, and what happens when flash fails
- [hardware.md](hardware.md): the board, the pins and the flash layout
- [ota-protocol.md](ota-protocol.md): signed updates over Wi-Fi
- [host-tests/README.md](../host-tests/README.md): the tests on the PC
- [Scanner transport](https://github.com/Kwiatens/Inventatory-Software/blob/main/docs/scanner-transport-security.md) in the desktop's repository: requests, answers and signatures

## The parts and what they own

| Part | Owns | Knows nothing about |
|---|---|---|
| `InventatoryScanApp`, `src/app/` | What the user is doing: the state, the open scan, standby, power, an update. It holds the other parts and starts them | How Wi-Fi joins, how a request is signed, how a scan is stored |
| `PcSync`, `src/net/pc_sync.*` | The talk with the PC: when to ask, what an answer means, which scans leave the queue, the name of a scanned part, label prints | Screens and keys |
| `PcLink`, `src/net/pc_link.*` | Wi-Fi, the client, and the task on core 0 that uses both | What the messages mean |
| `InventatoryClient`, `src/net/inventatory_client.*` | Finding the PC with `pc_search.*`, signing, one HTTP exchange at a time. Lives inside `PcLink` | When to send |
| `OutboxStore`, `src/storage/outbox_store.*` | The scans that the PC does not have yet, in the flash partition `outbox` | The network |
| `SetupStateStore`, `BleProvisioning`, `src/setup/` | The pairing in flash and the request numbers. The Bluetooth side of pairing | The rest of the app |
| `DisplayController`, `src/display/` | What is on the screen and for how long | Why |
| `Gm65Scanner`, `src/gm65/` | The scanner module and its UART. `Gm65Setup` gives the module its settings while the app goes on | What a label means |
| Keypad, battery, backlight, device settings, `src/keypad/`, `src/power/`, `src/storage/` | One piece of hardware or one group of settings each | Each other |
| `src/ota/firmware_validity.*` | Whether the running version may stay, and the oldest security counter that an update may have | Where an update comes from |
| `deviceLog`, `src/log/` | The log, over USB and, when it is switched on, over the network | What must never be in it. `tools/check_logging.py` checks that |

Rules without hardware are header files in `include/`: reading labels, the JSON of a request and an answer, signing, the update package, the battery estimate, what fits on the screen. They run in the tests on the PC and on the device.

`tools/` holds the checks that CI runs, the signing tool and a test server for updates. `examples/gmg12864_spi_test/` checks the display alone (`pio run -d examples/gmg12864_spi_test -e waveshare_esp32s3_nano`).

`InventatoryScanApp` is one class in several files:

| File `inventatory_scan_app…` | Holds |
|---|---|
| `.cpp` | Start, the loop, pairing |
| `_input.cpp` | Labels and keys, the queue questions |
| `_sync.cpp` | What the screen shows of the talk with the PC |
| `_ota.cpp` | The signed update |
| `_power.cpp` | Battery, charger, energy saving, power off |
| `_ui.cpp` | Standby and the settings pages |

## The two cores

Core 1 runs `setup()` and `loop()`, and with them every part but one. Core 0 runs `PcLink::run()`, because a request can block for seconds and the keys must not wait for it.

They meet in `PcLink`:

- **A request and its answer.** `send()` hands one request over, `takeAnswer()` brings its answer. `exchange_` says which core may touch the texts, so there is no lock. There is never a second request on its way.
- **A pause.** Core 1 asks with `requestPause()` or `pauseAndWait()`, and the task rests until `resume()`. Only while `paused()` is true may core 1 change the pairing or the scanner's name, or use the client itself.
- **Single facts** such as "Wi-Fi was joined", each one atomic.

One part is used from both: the client takes its request numbers from `SetupStateStore`, on core 0. Core 1 writes the pairing there before the task starts or in a pause. Only the mark that it is complete follows while the task runs, and NVS has a lock of its own for that.

| Pause for | Waits | Wi-Fi |
|---|---|---|
| Standby | No | Off |
| Power off | Up to 1 s. If the task is busy for longer, the scanner powers off anyway | Off |
| Pairing with another PC | Up to 12 s, because a search for the old PC, the connect and a late answer can take 11.5 s | Off |
| Pairing because the network did not start | Up to 1 s, then it tries again | Off |
| Another scanner name, after a repaired queue | Up to 1 s. No request is open then | Off |
| Update | No, `serviceOta()` looks at `paused()` on every pass | Stays |

The Bluetooth stack has its own task while pairing runs. It hands over one pairing under the mutex in `BleProvisioning`.

## Lifetimes

- `InventatoryScanApp` and its members live from the start to the next restart. Nothing is created later except the network task.
- The network task starts after the pairing is known and runs until the power goes. A pause does not end it.
- Bluetooth starts at most once per start of the chip, because its memory is given back after pairing. Whatever needs it again restarts the chip.
- Power off is deep sleep. Waking up is a normal start, and only the RTC memory survives. It has the time of the power off and the channel of the Wi-Fi.
- A new version runs on trial until 30 good seconds have passed, or until the scanner powers off or restarts for a new pairing on purpose. A crash or a power cut before that goes back to the old version. So does one that can start neither the network nor pairing (`working()`).

## A scan, from the label to the stock

1. `Gm65Scanner::poll()` puts the bytes of a label together. `handleScan()` decides what it is, opens the amount, and calls `PcSync::startLookup()` for the name.
2. A, or B to take stock away, calls `queueEvent()`. The scan is in flash with its own id before the screen says so. Without the PC the journey rests here.
3. `PcSync::sendWhenDue()` sends up to four of the oldest scans, every second while something waits and every five seconds otherwise. After the last scan it asks three times every quarter of a second, because the user waits for the result. When five requests in a row got no answer, it asks every six seconds. `PcLink` carries it to core 0, and the client signs it.
4. The PC names the ids it took. `PcSync::takeNews()` takes exactly those off the queue, oldest first and without gaps. A lost answer costs nothing: the same ids go out again, and the PC knows them.
5. The PC sends the result of a scan until the scanner acknowledges it, and the scanner does that once it was on the screen. Results of scans made without the PC are only counted, unless something was wrong with one.

## An update

1. The PC's answer says that it has one, and the Ready screen shows it. Nothing happens until the user asks for it, with D there, from the menu, or with `*` and D. `requestOtaUpdate()` pauses the network task and keeps Wi-Fi.
2. `serviceOta()` asks for the offer, checks the signed header, and asks the user.
3. After A, `installOtaUpdate()` loads it piece by piece from core 1, into the slot that is not in use, and checks the image against the signed header.
4. The scanner restarts into the new version, which is on trial. The queue and the pairing are in flash and stay.
5. When anything fails, `recoverFromOtaFailure()` lets the network task go on, and the old version keeps running.

## Pairing

1. Without a complete pairing in flash, `begin()` starts Bluetooth, and the screen shows a code. Three wrong codes or five minutes lock it until A. If Bluetooth cannot start either, `working()` is false, and only power off is left.
2. The PC sends Wi-Fi and token. `PcLink::tryPairing()` joins that Wi-Fi.
3. The pairing is saved as not complete, Bluetooth ends, and the network task starts. Only then is the pairing complete. A power cut before that asks for pairing again.
4. Pairing with another PC (`confirmReprovision()`) pauses the task, erases the pairing and restarts. The queue stays.

## To change X, read Y

| Change | Read |
|---|---|
| A field of the request or the answer | `include/InventatoryScanSync.h`, `pc_sync.*`, then `_sync.cpp` if the user sees it |
| When the scanner talks to the PC | `PcSync::sendWhenDue()` |
| Wi-Fi, timeouts, the search for the PC | `pc_link.*`, `inventatory_client.*`, `pc_search.*` |
| A key | `handleKey()` in `_input.cpp`, `src/keypad/` for holds |
| A kind of label | `include/InventatoryScanCore.h`, `readLabel()` in `_input.cpp` |
| A screen | `src/display/`, `include/InventatoryScanUiPolicy.h` |
| The settings of the scanner module | `gm65_setup.*` |
| How fast something is, or a test on the real scanner | [bench/README.md](../bench/README.md) |
| A setting | `device_settings_store.*`, `begin()`, `_ui.cpp`, `_input.cpp`, `display_controller.*` |
| What is stored in flash | `src/storage/`, `src/setup/setup_state_store.*`, [storage.md](storage.md) |
| Sleep, standby, power off | `_power.cpp`, `energyNextAction()` in `InventatoryScanUiPolicy.h`, `enterStandby()` in `_ui.cpp` |
| The update | `_ota.cpp`, `include/InventatoryScanFirmwarePackage.h`, `docs/ota-protocol.md` |
