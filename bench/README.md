# Bench build

The normal firmware with a test link over USB. A script on the PC scans labels, presses keys, reads the screen, pulls
the reset pin and measures how long things take, on a real scanner. A test PC stands in for Inventatory, so no real
stock is touched.

`src/` holds no test code. The linker puts the functions in `bench/src/` in front of a few functions of the firmware and
its libraries, and only in the environment `bench` (`platformio.ini`). A release is built without this folder.

## Before the first time

Everything the bench build stores is behind the normal firmware in flash (`partitions.csv`). Only the partition table is
replaced, so the pairing, the waiting scans and the normal firmware stay on the scanner. Still, make a full copy first,
for the day when more than that goes wrong. The installer wants to see it, and checks that it's from this scanner:

```sh
esptool.py --chip esp32s3 read_flash 0 0x1000000 flash.bin
```

The copy holds your Wi-Fi password and the pairing. Keep it private.

## Use

```sh
pio run -e bench
python3 tools/bench/install.py install --copy flash.bin
python3 tools/bench/install.py pair --copy flash.bin --token-file token
python3 tools/bench/measure.py --token-file token --save before.json
python3 tools/bench/measure_queue.py --token-file token --scans 128
python3 tools/bench/checks.py --token-file token starts --times 50
python3 tools/bench/stories.py --token-file token --scans 500
python3 tools/bench/install.py restore
```

`token` is a file with 64 hex digits that you make up. It pairs the bench build with the test PC, while the real pairing
stays where it is.

`stories.py` scans parts while it resets the scanner, switches it off, cuts the Wi-Fi or makes the PC slow, in random
order. At the end every scan has to be booked once. Run it before a release and after every change to the queue, the
network or the scanner module.

`checks.py` has eight more, and `checks.py --help` lists them: starts, a stuck battery reading, a wrong Wi-Fi channel,
lost packets, standby, two PCs, quick taps and the memory.

`updates.py` updates the scanner over Wi-Fi and disturbs that too. It needs a signing key, so make one only for this, and
give it to the bench builds without putting it into a file of the repository:

```sh
python3 tools/sign_firmware.py keygen --out test.key
export PLATFORMIO_BUILD_FLAGS='-D INVENTATORY_OTA_KEY_0="\"04...\""'
```

Then make two builds with different version numbers, install one, and pass the other one to `updates.py`.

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
