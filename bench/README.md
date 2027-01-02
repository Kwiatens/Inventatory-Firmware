# Bench build

The normal firmware with a test link over USB. A script on the PC scans labels, presses keys, reads the screen, pulls
the reset pin and measures how long things take, on a real scanner. No real stock is touched, because a test PC stands in
for Inventatory.

`src/` holds no test code. The linker puts the functions in `bench/src/` in front of a few functions of the firmware and
its libraries, and only in the environment `bench` (`platformio.ini`). A release is built without this folder.

## The whole round

Connect the scanner by USB, start this and leave the scanner alone until the table is there:

```sh
python3 tools/bench/round.py quick      # about 15 minutes, after a bigger change
python3 tools/bench/round.py full       # about 3 hours, before a release
```

It builds the bench build from your checkout, installs it next to the normal firmware, runs the tests and puts the normal
firmware back, also when a test fails or you press Ctrl+C. The table says what failed, and everything that the tests
printed is in the folder below the table.

It keeps a copy of the scanner's whole flash in `~/.local/share/inventatory-bench/`, for the day when more goes wrong than
it can repair. The first round makes the copy, which takes 4 minutes. It holds your Wi-Fi password and the pairing, so
keep it private.

If the computer crashes in the middle, the bench build stays on the scanner. The next round puts the normal firmware back
first, or you do it yourself with `tools/bench/install.py restore`.

| Test | What happens | It fails when |
|---|---|---|
| `stuck-reading` | The scanner starts as if a reset had hit it between two readings of the battery | It hangs |
| `starts` | Resets, restarts, off and on | The scanner module or the PC isn't there within 15 s |
| `wrong-channel` | It remembers a Wi-Fi channel that the router has left | The PC isn't there within 15 s |
| `wifi` | 200 pings after a start | More than 5% get lost |
| `standby` | To standby and back, with a scan after each | It draws or runs at full speed in standby, or the PC comes back late |
| `two-pcs` | Another Inventatory is in the network and answers first | It doesn't find its own |
| `queue` | 128 scans without a PC, then the PC comes back | Sending them takes more than a minute, or the stock is wrong |
| `speed` | Labels, keys and bookings with a stopwatch | A label takes 0.1 s to the screen or gets lost, or a result takes 1 s |
| `quick-taps` | Taps of 80 ms while 60 scans are sent | A digit is missing |
| `reset-while-storing` | A reset in the 60 ms after `A` | A scan is booked twice, or one that was called stored is lost |
| `memory`, only in `full` | 1,000 requests | Less memory is free than at the beginning |
| `stories` | Scans with random amounts, and between them resets, power off, standby, lost Wi-Fi and a PC that is slow, silent or loses answers | A scan isn't booked exactly once |
| `updates`, only in `full` | Two updates over Wi-Fi with resets and lost Wi-Fi on the way | The wrong version starts, or a waiting scan is lost |

When the scanner hangs or starts again and again, the round stops and says so, because the tests after it would only fail
too. `--only starts` runs one test.

### With the real Inventatory

```sh
python3 tools/bench/round.py quick --inventatory ../Inventatory-Software
```

This builds the app from that checkout and runs it out of sight with a test inventory, its own settings and its own
keyring. `stories` also kills the app while scans are on the way, and `full` pairs the scanner over Bluetooth 5 times. It
needs `gnome-keyring-daemon`, `secret-tool` and `dbus-run-session`, and what the app needs to build.

It leaves out the tests where the app makes no difference (`stuck-reading`, `wrong-channel`, `wifi`, `standby`, `two-pcs`
and `memory`) and `updates`, because the app only offers firmware that I have signed.

Run it after a change to the scanner part of the app, too.

## One tool at a time

`round.py` only puts these together. Each one explains itself with `--help`.

```sh
pio run -e bench
python3 tools/bench/install.py install --copy flash.bin
python3 tools/bench/install.py pair --copy flash.bin --token-file token
python3 tools/bench/measure.py --token-file token --save before.json
python3 tools/bench/checks.py --token-file token standby --times 20
python3 tools/bench/stories.py --token-file token --scans 500 --only reset --only slow-pc
python3 tools/bench/install.py restore
```

`flash.bin` is the full copy, `esptool.py --chip esp32s3 read_flash 0 0x1000000 flash.bin`. The installer checks that it's
from this scanner. `token` is a file with 64 hex digits that you make up. It pairs the bench build with the test PC, while
the real pairing stays where it is.

Everything the bench build stores is behind the normal firmware in flash (`partitions.csv`). Only the partition table is
replaced, so the pairing, the waiting scans and the normal firmware stay on the scanner.

`updates.py` needs two bench builds with other version numbers that trust the key they are signed with. `update_images()` in
`round.py` shows how to make them.

The scripts need `pyserial`, which PlatformIO brings along, and `avahi-publish-service`.

## What the numbers mean

- **Times** come from the scanner's own clock, in microseconds. A label counts from its last byte, a key from the moment
  its contact closes, and a picture until the display has all of it.
- **Labels** arrive as fast as the GM65 sends them, 9600 baud. How long the module needs to read one is not in the
  numbers.
- **Memory:** the normal firmware has more. Add `bench` of the memory line, and the difference of the static RAM that
  `pio run` prints for both builds.
- **The battery** cannot be measured with USB connected, because USB feeds the board then.

## Add a command

1. Add it to `run()` in `bench/src/bench.cpp`. The answer goes into `gText`.
2. Add a method to `Scanner` in `tools/bench/scanner.py`.

To measure another function, put `--wrap` for it into `platformio.ini` and a `__wrap_` function into `bench.cpp`. The
names are in `nm firmware.elf`. A name with a typo does not link, because `__real_` is missing then.
