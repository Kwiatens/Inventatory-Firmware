#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 Paweł Kwiatkowski
# SPDX-License-Identifier: GPL-3.0-only
"""Puts the bench build on a scanner, next to its normal firmware, and takes it off again.

    install.py install --copy flash.bin                  the bench build starts, not paired
    install.py pair --copy flash.bin --token-file token  gives it the scanner's own Wi-Fi, and the test PC's token
    install.py update                                    only a newer bench build, its pairing and scans stay
    install.py restore                                   the normal firmware starts again, as it was

--copy is a full copy of this scanner's flash (esptool.py read_flash 0 0x1000000). The way back doesn't need it, because
the normal partition table is kept in flash too. It's for the day when more than that goes wrong.
"""

import argparse
import contextlib
import hashlib
import struct
import subprocess
import sys
import tempfile
from pathlib import Path

from scanner import Scanner, ScannerError, find_port, use_platformio_python

ROOT = Path(__file__).resolve().parents[2]
BUILD = ROOT / ".pio/build/bench"
PLATFORMIO = Path.home() / ".platformio"

FLASH_BYTES = 0x1000000
TABLE = 0x8000
TABLE_BYTES = 0x1000
# The normal firmware ends before this.
BENCH_START = 0x700000
BENCH_DATA_BYTES = 0x50000
# Where the normal partition table waits for its return.
KEPT_TABLE = 0x760000
BENCH_APP = 0x800000

# SENS_SAR_PERI_RESET_CONF_REG, and the bit in it that holds the voltage meter in reset.
METER_RESET = 0x60008908
METER_RESET_BIT = 0x40000000

NVS = 0x9000
NVS_BYTES = 0x5000
NVS_PAGE = 4096
NVS_ENTRY = 32


def setup_values(flash, wanted):
    """Reads these texts of the scanner's setup from a copy, and nothing else of it."""
    entries = []
    for page in range(NVS, NVS + NVS_BYTES, NVS_PAGE):
        # Two bits for each entry, 10 means written.
        states = int.from_bytes(flash[page + 32:page + 64], "little")
        index = 0
        while index < 126:
            entry = flash[page + 64 + index * NVS_ENTRY:page + 96 + index * NVS_ENTRY]
            if states >> (2 * index) & 3 != 2:
                index += 1
                continue
            namespace, kind, span = entry[0], entry[1], max(1, entry[2])
            key = entry[8:24].split(b"\0")[0].decode("latin-1")
            text = flash[page + 96 + index * NVS_ENTRY:page + 64 + (index + span) * NVS_ENTRY]
            entries.append((namespace, kind, key, entry[24:32], text))
            index += span
    setup = next((data[0] for namespace, _, key, data, _ in entries if namespace == 0 and key == "inv_setup"), None)
    values = {}
    for namespace, kind, key, data, text in entries:
        if namespace == setup and kind == 0x21 and key in wanted:
            values[key] = text[:struct.unpack("<H", data[:2])[0]].split(b"\0")[0].decode()
    return values


def areas(table):
    """(start, end) of every partition, or None when the table is damaged."""
    found = []
    for offset in range(0, len(table), 32):
        entry = table[offset:offset + 32]
        if entry[:2] == b"\xeb\xeb":
            whole = entry[16:] == hashlib.md5(table[:offset]).digest() and not table[offset + 32:].strip(b"\xff")
            return found if whole and found else None
        if entry[:2] != b"\xaa\x50":
            return None
        start, size = struct.unpack("<II", entry[4:12])
        found.append((start, start + size))
    return None


def app_slots(table):
    """Where the firmware slots of a good table start."""
    return [struct.unpack("<I", table[offset + 4:offset + 8])[0] for offset in range(0, len(table), 32)
            if table[offset:offset + 3] == b"\xaa\x50\x00"]


def is_normal(table):
    parts = areas(table)
    return parts is not None and max(end for _, end in parts) <= BENCH_START


def is_bench(table):
    parts = areas(table)
    return parts is not None and min(start for start, _ in parts) >= BENCH_START


class FlashError(Exception):
    pass


class Flash:
    def __init__(self, port):
        self.port = port

    def _esptool(self, *arguments):
        command = [PLATFORMIO / "penv/bin/python", PLATFORMIO / "packages/tool-esptoolpy/esptool.py",
                   "--chip", "esp32s3", "--port", self.port, "--baud", "921600", *map(str, arguments)]
        for more_tries in (3, 2, 1, 0):
            done = subprocess.run(command, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, errors="replace")
            if done.returncode == 0:
                return
            if more_tries:
                self._reset_by_debug_port()
        raise FlashError(f"esptool can't reach the scanner: {done.stdout.strip()[-300:]}")

    def _reset_by_debug_port(self):
        """A scanner that hangs at every start sometimes stays in reset when esptool pulls the reset pin. Only the debug
        port gets it out, together with one more pull. PlatformIO downloads OpenOCD if it isn't there."""
        # `timeout` ends OpenOCD itself and not only PlatformIO in front of it. The download may take longer.
        subprocess.run([PLATFORMIO / "penv/bin/pio", "pkg", "exec", "-p", "platformio/tool-openocd-esp32", "--",
                        "timeout", "-k", "5", "30", "openocd", "-f", "board/esp32s3-builtin.cfg",
                        "-c", "init; catch {reset run}; shutdown"], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        import serial
        with contextlib.suppress(OSError):
            port = serial.Serial()
            port.port = self.port
            # To open it like this pulls the reset pin.
            port.dtr = port.rts = False
            port.open()
            port.close()

    def read(self, start, count):
        with tempfile.TemporaryDirectory() as folder:
            self._esptool("read_flash", hex(start), hex(count), Path(folder) / "part.bin")
            return (Path(folder) / "part.bin").read_bytes()

    def write(self, parts):
        """{start: bytes}. esptool checks what it wrote."""
        with tempfile.TemporaryDirectory() as folder:
            arguments = []
            for start, data in parts.items():
                path = Path(folder) / f"{start:x}.bin"
                path.write_bytes(data)
                arguments += [hex(start), path]
            self._esptool("write_flash", *arguments)

    def erase(self, start, count):
        self._esptool("erase_region", hex(start), hex(count))

    def free_battery_reading(self):
        """A reset between two readings can leave it stuck, and then a firmware before 0.2.13 hangs at every start."""
        self._esptool("write_mem", hex(METER_RESET), "0", hex(METER_RESET_BIT))


def pairing_of(flash):
    """Says which scanner it is. It's never shown."""
    pairing = setup_values(b"\xff" * NVS + flash.read(NVS, NVS_BYTES), ("token",))
    if not pairing:
        sys.exit("The scanner isn't paired. Pair it with Inventatory first. Nothing was written.")
    return pairing


def check_copy(flash, copy):
    """Ends the script when it isn't a full copy of this scanner."""
    if len(copy) != FLASH_BYTES or not is_normal(copy[TABLE:TABLE + TABLE_BYTES]):
        sys.exit("This is not a full copy of a scanner with its normal firmware. Nothing was written.")
    if copy[BENCH_START:].strip(b"\xff"):
        sys.exit("The scanner uses the area of the bench build for something else. Nothing was written.")
    # The bench build leaves the pairing where it was, so both have the same one.
    if pairing_of(flash) != setup_values(copy, ("token",)):
        sys.exit("The copy is from another scanner, or from before its last pairing. Nothing was written.")


def normal_table(flash, copy):
    """The table to go back to, from the scanner itself if it's there."""
    kept = flash.read(KEPT_TABLE, TABLE_BYTES)
    if is_normal(kept):
        return kept
    if copy is None:
        sys.exit("The scanner has no copy of its normal partition table. Add --copy. Nothing was written.")
    check_copy(flash, copy)
    return copy[TABLE:TABLE + TABLE_BYTES]


def install(flash, copy, build):
    if copy is None:
        sys.exit("Make a full copy of the scanner's flash first, and add it with --copy. Nothing was written.")
    check_copy(flash, copy)
    now = flash.read(TABLE, TABLE_BYTES)
    normal = now if is_normal(now) else normal_table(flash, copy)
    flash.write({BENCH_START: b"\xff" * BENCH_DATA_BYTES, KEPT_TABLE: normal, BENCH_APP: build["app"]})
    # Last, so an install that was cut short leaves the normal firmware in charge.
    flash.write({TABLE: build["table"]})


def update(flash, copy, build):
    if not is_bench(flash.read(TABLE, TABLE_BYTES)):
        sys.exit("There is no bench build on the scanner. Use install. Nothing was written.")
    normal = normal_table(flash, copy)
    flash.write({KEPT_TABLE: normal, BENCH_APP: build["app"]})
    flash.write({TABLE: build["table"]})


def restore(flash, copy):
    """Also after an install or a restore that was cut short."""
    # First, or the scanner may hang again at each of its starts in here.
    flash.free_battery_reading()
    if not is_normal(flash.read(TABLE, TABLE_BYTES)):
        flash.write({TABLE: normal_table(flash, copy)})
    # The Wi-Fi password was in there too.
    flash.erase(BENCH_START, FLASH_BYTES - BENCH_START)


def bench_build():
    build = {"app": (BUILD / "firmware.bin").read_bytes(),
             "table": (BUILD / "partitions.bin").read_bytes().ljust(TABLE_BYTES, b"\xff")}
    if not is_bench(build["table"]):
        sys.exit("Build it first: pio run -e bench. Nothing was written.")
    return build


def pair_with(copy, token, port=None):
    setup = setup_values(copy, ("ssid", "password"))
    scanner = Scanner(port)
    try:
        scanner.wait_until_up()
        scanner.pair(setup["ssid"], setup["password"], token)
    finally:
        scanner.close()


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("action", choices=("install", "pair", "update", "restore"))
    parser.add_argument("--copy", type=Path)
    parser.add_argument("--token-file", type=Path)
    parser.add_argument("--port")
    options = parser.parse_args()

    copy = options.copy.read_bytes() if options.copy else None
    if options.action == "pair":
        if copy is None or options.token_file is None:
            sys.exit("Pairing needs --copy and --token-file.")
        pair_with(copy, options.token_file.read_text().strip(), options.port)
        print("The bench build is paired with the test PC.")
        return
    flash = Flash(options.port or find_port())
    if options.action == "restore":
        restore(flash, copy)
        print("The normal firmware starts now.")
        return
    build = bench_build()
    (install if options.action == "install" else update)(flash, copy, build)
    print("The bench build starts now.")


if __name__ == "__main__":
    use_platformio_python()
    try:
        main()
    except (FlashError, ScannerError) as error:
        sys.exit(str(error))
