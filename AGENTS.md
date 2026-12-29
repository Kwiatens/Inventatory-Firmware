# Rules for coding agents

These rules hold for every change to the Scanner R1 firmware, whoever or whatever writes it. This page has
only rules. How the firmware works is in [docs/architecture.md](docs/architecture.md), which also lists the
other pages. Read the page about the part you change, and don't guess what a page can tell you.

## What an agent may do

Without asking:

- Read everything, and edit files that belong to the task. Keep the change as small as the task.
- Build, run the host tests and the checks in `tools/`.
- Upload over USB with a plain upload that does not erase flash, for example
  `pio run -e waveshare_esp32s3_nano_usb -t upload --upload-port /dev/ttyACM0`. First check that no other
  process holds the serial port, and do not stop one without asking.

Only when the user asks for exactly that:

- **Never erase flash** (`pio run -t erase`, `esptool.py erase_flash`). It removes Wi-Fi and the pairing.
- **Never erase an NVS partition or reset the pairing** (`SetupStateStore::clear()`).
- **Never start an update over Wi-Fi** (`tools/ota_serve.py` against a device, or an offer from the desktop).
- **Never run tests on attached hardware**, and never do an electrical test that can damage something.
- **Never commit, push, open a pull request, tag or publish a release.**
- **Never discard, overwrite or revert changes that are not yours.**

"Build", "test" or "verify" means compiling and running tests on the PC. It is no permission for anything in
the second list.

## Never break these

1. **Nothing secret in the log.** Passwords, Wi-Fi details, tokens, keys, raw bytes from the GM65 and the
   text of a label never reach `deviceLog` or `Serial`. The log can also go over the network.
   `tools/check_logging.py` checks it.
2. **Every request and every answer is signed**, each direction with its own key. An answer is compared in
   constant time (`transportMacMatches`).
3. **A request number never comes back.** It only goes up and is saved in flash before it is used. A gap at
   every start keeps numbers from repeating when flash fails.
4. **Answers have a size limit:** 8,192 bytes of body (`kMaxHttpBodyBytes`), 1,024 bytes of headers
   (`kMaxHttpHeaderBytes`). `Content-Length` is required and must be exact. Chunked answers are refused.
5. **One mistake makes the whole answer invalid:** a wrong signature, broken JSON, a cut body or an unknown
   status. The scans stay in the queue.
6. **A stored scan survives everything:** a power cut, a reset, lost Wi-Fi, a refusal and a failed write. It
   leaves the queue only after the PC took it and the shorter queue is in flash.
7. **A scan that could not be stored is never shown as stored.**
8. **Every input has a limit:** 1,024 bytes for a GM65 frame, 512 for a label, 64 characters for a part
   number, 99999 for an amount. No memory that grows without one.

## The two cores

- **Core 1 has the screen, the keys and the scanner module.** Core 0 never calls `display_`, U8g2 or the
  keypad.
- **Core 1 never waits for the network.** Requests go out with `PcLink::send()` and answers come back with
  `PcLink::takeAnswer()`. The one exception is the signed update, which calls `PcLink::postFirmware()` from
  core 1, only while `PcLink::paused()` is true, and draws its progress between the pieces.
- **`PcLink` owns the network:** Wi-Fi, the client and everything both cores share about it. `src/app/` never
  includes `WiFi.h`. The task on core 0 knows `PcLink` and nothing else of the app.
- **Pause first.** Core 1 changes the scanner's name or the pairing, writes to the namespace `inv_setup`,
  switches the radio or uses the client only while the task rests: `pauseAndWait()`, or `requestPause()` and
  then `paused()`. The task takes its request numbers from that namespace. The one exception is
  `SetupStateStore::commit()` after pairing.
- **Shared data.** One value that both cores use is a `std::atomic`. Several that belong together have one
  owner at a time, and an atomic says which core that is (`exchange_` in `PcLink`). Never hold a mutex during
  network traffic or while drawing.
- **Time.** `millis()` has 32 bits and starts again at 0 after 49.7 days. Compare `now - then` with a limit,
  as unsigned numbers. A signed `deadline - now` is right only while the deadline is near, so clear it when it
  has passed.

## Flash

Read [docs/storage.md](docs/storage.md) before you change any of this.

- `nvs`, `otadata` and `outbox` keep their offsets in `partitions.csv`, or a USB upload loses the pairing and
  the queue.
- A namespace has at most 15 characters. A longer one fails silently.
- Never overwrite, erase or ask for something because one read failed. Repeat it with `readSucceeds()`, and
  let a value that must not be lost read as invalid, not as zero.
- A missing key in `outbox` counts as missing only after `OutboxStore::lookUp()` said so.
- A write to the queue, or of the request number, counts only when flash still answers after it.
- When the pairing could not be saved or erased, write nothing more to `nvs` and restart.
- Store a new scan first and the header second. When scans leave the queue, write the header first and erase
  second.
- An event number never starts again at one that was used. The desktop would take the scan for an old one.
- A header with a value out of range is not trusted and never corrected. A new layout keeps the size of
  the header and its first 16 bytes, or comes with a migration.
- Never call `clear()` on the queue. The old place in `nvs` is cleared only by `eraseOldQueue()`, when all of it
  is in `outbox` and the firmware is confirmed, or when the user gave up a queue that nobody can read.
- Only the user gives up scans, by repairing the queue or skipping a stuck scan. Never drop one automatically.
- Test every change here with `host-tests/nvs/`, which runs the original NVS library.

## Network, pairing and updates

The exact strings and limits are in the desktop's
[scanner transport page](https://github.com/Kwiatens/Inventatory-Software/blob/main/docs/scanner-transport-security.md).
A change there needs a change in both repositories.

- Refuse host names with characters that DNS does not know (`isSafeHttpHostName`). Wipe derived keys with
  `wipeSecret`.
- Never call `WiFiClient::setTimeout`, it takes seconds. Use `connect()` with 500 ms, three times. The host tests do not
  compile otherwise.
- Try all addresses of a PC in turn, because one with Docker or a VPN has some that lead nowhere. Drop an address at
  once after a wrong signature. Search again after three exchanges without an answer, but not before each address had
  its turn.
- A 5xx, or a signed answer that cannot be read, counts toward "Sync blocked".
- Refuse `\u0000` and repeated names in an answer, and a NUL in any field from Bluetooth. Cut UTF-8 only
  between characters.
- Pairing uses `ESP_BLE_SM_ONLY_ACCEPT_SPECIFIED_SEC_AUTH`, no legacy pairing. The code changes after every
  try. Three wrong ones or five minutes lock pairing until `A` is pressed.
- The Bluetooth status is written only from core 1.
- Call `esp_random()` for a secret only after the radio has started (`BLEDevice::init`).
- Call `WiFi.persistent(false)` before any `WiFi.mode()`. Erase `nvs.net80211` at start and when pairing again.
- Confirm a new version that is still on trial before the scanner powers off or restarts for a new pairing. A
  start that was refused leaves it on trial.
- The log over the air stays off in a release (`kLogOverAirEnabled`).

## Hardware

- GPIO 0, 3, 19, 20, 26 to 37, 45, 46 and 48 are taken by the board. Never use them.
- An analog input must be GPIO 1 to 10. The others cannot be read while Wi-Fi runs.
- PSRAM is off. Everything has to fit into the internal RAM.
- The image must fit the older scanners with 1,638,400 bytes per slot. CI checks it.

## Code

- New behavior goes to the part that owns it. `InventatoryScanApp` decides what the user is doing and tells the
  other parts. It does not learn how they work.
- Rules without hardware go to `include/`, so the PC and the scanner run the same tests on them.
- The screen has 128 x 64 pixels. Text is cut with the helpers in `InventatoryScanUiPolicy.h`
  (`displayClippedPrefixLength`).
- A compiler warning in our code fails the build. Fix the cause, do not switch the warning off.
- A change that moves a responsibility, a pin, a key or a layout in flash changes its page in
  `docs/` in the same pull request.
- A new error code goes into `include/InventatoryScanErrorCodes.h` and the public reference. The numbers of an
  area have no gaps, so removing one renumbers the rest in the same change. `tools/check_error_codes.py`
  checks it.
- Third-party code keeps its own licence and is listed in `THIRD_PARTY_NOTICES.md`.
- Every new C, C++ or Python file starts like this, with one sentence that says what the file is for:

```cpp
// Inventatory Scan R1
// Keeps scans in flash until the PC has received them.
//
// SPDX-FileCopyrightText: 2026 Paweł Kwiatkowski
// SPDX-License-Identifier: GPL-3.0-only
```

In Python the lines start with `#` and come after the shebang.

## Tests

- A bug fix gets a test first, and the test must fail without the fix.
- A change to what the user sees, or to when a scan is stored, sent or removed, gets an app test in
  `host-tests/app/`. [host-tests/README.md](host-tests/README.md) shows how.
- A host test of one class goes in `host-tests/tests/`. Every test starts from empty NVS and uses the fake
  clock. No real time, no sockets, no randomness without a seed.
- A stand-in must never allow more than the real library does.
- Tests in `test/` also run on the board, where the stack has 8 KiB. Keep their locals small, and read frame
  sizes from objdump (`entry a1, N`).
- A known defect uses `TEST_IGNORE_MESSAGE("KNOWN DEFECT: …")`. Never weaken an assertion. A release has no
  ignored test without an issue.

Before a merge, all of these pass:

```bash
make -C host-tests test
make -C host-tests SANITIZE=address,undefined test
make -C host-tests CXX=clang++ CC=clang BUILD=build/race SANITIZE=thread race-test
python3 tools/check_logging.py
python3 tools/check_error_codes.py      # --site <error-codes.md> also compares the public reference
python3 -m unittest discover -s tools -p 'test_*.py'
pio run -e waveshare_esp32s3_nano_usb
pio test -e waveshare_esp32s3_nano_usb --without-uploading --without-testing
```

After a change to the update package, also run `python3 test/make_firmware_package_vectors.py`.

Say what you changed, in which files, which commands ran and what they said. "It compiles", "it passes on the
PC", "it passes on the scanner" and "it works with the real desktop" are four different things, and the first
two never mean that the firmware is ready for a release. Name the checks that did not run, and the risks that
are left.

## Commits

- `type(scope): subject`, in the imperative, lowercase after the colon, no full stop, at most 72 characters. A
  breaking change gets `!` after the scope.
- Types: `feat`, `fix`, `refactor`, `perf`, `style`, `test`, `docs`, `build`, `ci`, `chore`, `revert`.
- Scopes: `app`, `display`, `keypad`, `net`, `ota`, `scan`, `security`, `setup`, `storage`, `build`, `docs`,
  `project`, `release`.
- Never put prompts, conversation ids, local paths, credentials, device ids or real inventory data into a
  commit, a branch name or a pull request.
- Never commit `.pio/`, a `.bin` file or `src/config/config.h`.
- The maintainer writes `CHANGELOG.md`. Leave it alone.

## Releases

1. Raise `INVENTATORY_FIRMWARE_VERSION` in `src/config/version.h`. Raise
   `INVENTATORY_FIRMWARE_SECURITY_COUNTER` only for a security fix.
2. Run the host tests from a clean checkout and scan the history for secrets, then tag `vX.Y.Z`.
3. Take the CI artifact `firmware-<commit>` and check its sha256.
4. Sign on the owner's PC, never in CI: `tools/sign_firmware.py sign`, then `verify`. Attach `firmware.bin`,
   its checksum and `firmware.ota`.
5. The private key never leaves the owner's PC. If it leaks, ship a release that trusts a new key in the second
   slot of `src/config/ota_keys.h`.

CI has no hardware job, and never gets a self-hosted runner. Hardware tests run on the bench, by hand.
