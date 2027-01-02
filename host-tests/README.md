# Host unit tests

This directory builds the firmware and its tests for a desktop computer and runs
them. It needs no hardware, and CI runs it on every change to the firmware.

```sh
make -C host-tests test                              # build and run
make -C host-tests SANITIZE=address,undefined test   # the same, with sanitizers
make -C host-tests CXX=clang++ CC=clang BUILD=build/race SANITIZE=thread race-test   # both cores at once
make -C host-tests OLD=/path/to/old update-test       # an update from an older version, and back
make -C host-tests clean
```

Requirements: a C++17 compiler (GCC or Clang), `make`, and the OpenSSL development
headers (`libssl-dev` on Debian and Ubuntu, `openssl-devel` on Fedora).

It runs on Linux. On Windows, use WSL.

## What runs

| Suite | Source | Purpose |
| --- | --- | --- |
| Shared suite | `../test/*.cpp` | The Unity suite the device also runs. The same files compile for both targets. |
| Host-only suites | `tests/*.cpp` | Tests of one class that need the NVS or network stand-in, and tests of the stand-ins. |
| Flash tests | `nvs/test_*.cpp` | The queue and the pairing on the NVS library that is in the firmware, on a chip whose flash fails. |
| App tests | `app/test_*.cpp` | The whole firmware, `src/main.cpp` included. A test scans labels, presses keys, reads the screen, cuts the power, and checks what the PC booked. |
| Network tests | `app/test_network.cpp` | `PcLink` without the rest: requests, answers and pauses. They are in the app tests because those run both cores. |

`main.cpp` runs the first two in one program, `host_tests`. The flash tests are a second
program, `nvs_tests`, and the app tests a third, `app_tests`.

## App tests

A `Bench` (`app/bench.h`) is one scanner with a PC next to it:

```cpp
APP_TEST(test_app_a_lost_answer_does_not_count_a_scan_twice) {
  Bench bench;
  bench.powerOnAndConnect();
  bench.pc.set([](FakePc::Behaviour& pc) { pc.loseAnswers = true; });
  bench.scanAndPress("1234", "7A");
  ...
  EXPECT_TEXT("1234:+7", bench.pc.stock());
}
```

- **The firmware is a library.** A restart, a power cut or a wake from deep sleep unloads
  it and loads it again, so no variable survives that would be lost on the chip. Flash,
  the two update slots and RTC memory are kept as the chip keeps them.
- **Time is virtual.** It moves only while both cores sleep, so 10 minutes take
  milliseconds and a busy computer cannot fail a test. Code that waits for something
  must call `delay()` or `vTaskDelay()` in its loop, as on the chip.
- **The PC is strict** (`app/fake_pc.h`). It refuses a wrong signature and a repeated
  request number, and books every event id once, like Inventatory does.
- **Both orders of the cores are tested.** The tests run the cores in turns: once with
  core 1 first, once with `--core0-first`. `race-test` runs them really at the same time
  for ThreadSanitizer.

`build/app_tests lost_answer --trace` runs the tests with that text in their name and
prints every screen and log line.

## As long as on the chip

`long` has 64 bits on a PC and 32 bits on the chip, and `millis()` with it. After 49.7 days it
starts again at 0. Only a 32-bit build of the tests shows what happens then. On Ubuntu it needs
`g++-multilib` and `libssl-dev:i386`:

```sh
make -C host-tests CXX="g++ -m32" CC="gcc -m32" BUILD=build/32 build/32/app_tests
host-tests/build/32/app_tests
```

## Comparing two versions

`build/app_tests --record <folder>` writes down every drawing command, every request to the
PC and every write to NVS, in three files per test and without times. A change that should
change nothing gives the same files as the version before it:

```sh
mkdir before after
build/app_tests --record before          # on the old version
build/app_tests --record after           # on the new one, with the same tests
diff -r before after
```

Do it with `--core0-first` too. It records every app test.
`test_app_a_whole_day_through_every_screen` takes one scanner through every mode and the screens
of a normal day, so a new one belongs in it. Screens for a failure are in the tests of that
failure. One that has no test is in no record.

## Flash that fails

NVS answers a failed flash access in ways that nobody would guess, such as an old value that
comes back at a later restart. So `nvs_tests` uses the original library (`vendor/esp-nvs/`,
from ESP-IDF 4.4.7) on a fake chip (`nvs/flash_chip.h`). Each test repeats its story with a
failure at the first access, then at the second, and so on to the last: one read, one write,
everything from there on, or the power. After a restart no stored scan may be missing or
booked twice, the pairing must be the old one, the new one, or none, and no request number
may come back.

A change to how the queue or the pairing is stored needs a story here. The simple stand-in
in `shim/Preferences.h` is too kind for that.

## An update and back

`update-test` builds two versions of the firmware, this one and a checkout of an older one,
and installs one over the other on the same fake flash, with scans waiting. Run it before a
release, against the version that is out there:

```sh
git worktree add ../old <commit of the older version>
make -C host-tests OLD=$(realpath ../old) update-test
```

CI does not run it. The older version must have the queue in its own
partition (0.2.5 or later).

## Stand-ins (`shim/`)

The firmware includes Arduino, ESP-IDF, FreeRTOS and mbedtls headers. The shims provide
only what it calls. `tools/dev-harness/lcd` uses them too. The ones with behaviour:

- `Arduino.h`: a `String` with the Arduino semantics the firmware relies on (length,
  `indexOf`, `substring`, `remove`, `toInt`, `getBytes`, and so on), plus `min`/`max`.
- `Preferences.h`: an in-memory NVS. It enforces the 15-character namespace and key
  limits, and `host_nvs::faults()` fails one read or write, all of them, or cuts the
  power at a chosen write. `losePageAtRead` and `losePageAtWrite` do what the real NVS
  does after a flash error: its keys look missing until the partition is opened again.
  `host_nvs::reboot()` clears the faults and keeps the stored data. `nvs.h` and
  `nvs_flash.h` are the few calls below Preferences that the firmware uses.
- `host_tasks.h`: the clock, the two cores, and how the chip stops.
- `host_board.h`: keypad contacts, pins, battery voltage and the GM65 module.
- `hostnet.h`: access point, mDNS and TCP.
- `host_firmware_slots.h`: the update slots and the bootloader's rollback.
- `BLEDevice.h`: Bluetooth pairing, and the PC on the other side of it.
- `U8g2lib.h`: records the text of every screen. Every text is as wide as on the display, so a
  text that is too long is cut in the tests too. After a change of a font run
  `tools/make_letter_widths.py`.
- `mbedtls/`: HMAC-SHA-256 and signatures backed by OpenSSL.

Every test starts from empty stand-ins, so no test depends on another.

## Adding a test

An app test is an `APP_TEST(test_app_<what>)` in `app/`. It registers itself. Check what
the user would notice: the stock on the PC, the scans in flash, the screen.

A test of one class:

1. Add a file under `tests/` with functions named `test_host_<what>`.
2. Declare each one in `tests/host_suite.cpp` and add a `RUN_TEST` line there.

Device-compatible tests go in `../test/` instead, so the board runs them too.

## Known defects

A test that documents a defect is marked with `TEST_IGNORE_MESSAGE("KNOWN DEFECT: ...")`.
It shows as ignored in every run, and the message explains what to remove once the
defect is fixed. Do not weaken an assertion to make a defect pass.

## Limits

- The shims are stand-ins, not the real libraries. They do not reproduce flash wear. The
  ESP32's 32-bit `unsigned long` shows only in the 32-bit build above, which CI does not run.
  Rules about time in `include/` use `uint32_t`, so they behave the same everywhere.
- The suite does not replace the on-board run (`pio test -e waveshare_esp32s3_nano_usb`),
  which is still required before a hardware release.
