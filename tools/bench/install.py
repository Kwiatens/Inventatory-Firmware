#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 Paweł Kwiatkowski
# SPDX-License-Identifier: GPL-3.0-only
"""Puts the bench build on a scanner, next to its normal firmware, and takes it off again.

    install.py --copy flash-16MB.bin install     the bench build starts, not paired
    install.py --copy flash-16MB.bin update      only a newer bench build, its pairing and scans stay
    install.py --copy flash-16MB.bin restore     the normal firmware starts again, as it was

--copy is a full copy of this scanner's flash (esptool.py read_flash 0 0x1000000). Without one there is no way back, so
nothing is written when it does not belong to the scanner.
"""

import argparse
import struct
import subprocess
import sys
import tempfile
from pathlib import Path

from scanner import find_port

ROOT = Path(__file__).resolve().parents[2]
BUILD = ROOT / ".pio/build/bench"
PLATFORMIO = Path.home() / ".platformio"

FLASH_BYTES = 0x1000000
TABLE = 0x8000
TABLE_BYTES = 0x1000
# The normal firmware ends before this.
BENCH_START = 0x700000
BENCH_DATA_BYTES = 0x50000
BENCH_APP = 0x800000

NVS = 0x9000
NVS_BYTES = 0x5000
NVS_PAGE = 4096
NVS_ENTRY = 32


def setup_values(copy, wanted):
    """Reads these texts of the scanner's setup from the copy, and nothing else of it."""
    entries = []
    for page in range(NVS, NVS + NVS_BYTES, NVS_PAGE):
        # Two bits for each entry, 10 means written.
        states = int.from_bytes(copy[page + 32:page + 64], "little")
        index = 0
        while index < 126:
            entry = copy[page + 64 + index * NVS_ENTRY:page + 96 + index * NVS_ENTRY]
            if states >> (2 * index) & 3 != 2:
                index += 1
                continue
            namespace, kind, span = entry[0], entry[1], max(1, entry[2])
            key = entry[8:24].split(b"\0")[0].decode("latin-1")
            text = copy[page + 96 + index * NVS_ENTRY:page + 64 + (index + span) * NVS_ENTRY]
            entries.append((namespace, kind, key, entry[24:32], text))
            index += span
    setup = next((data[0] for namespace, _, key, data, _ in entries if namespace == 0 and key == "inv_setup"), None)
    values = {}
    for namespace, kind, key, data, text in entries:
        if namespace == setup and kind == 0x21 and key in wanted:
            values[key] = text[:struct.unpack("<H", data[:2])[0]].split(b"\0")[0].decode()
    return values


def esptool(port, *arguments):
    subprocess.run([PLATFORMIO / "penv/bin/python", PLATFORMIO / "packages/tool-esptoolpy/esptool.py",
                    "--chip", "esp32s3", "--port", port, "--baud", "921600", *map(str, arguments)],
                   check=True, stdout=subprocess.DEVNULL)


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("action", choices=("install", "update", "restore"))
    parser.add_argument("--copy", required=True, type=Path)
    parser.add_argument("--port")
    options = parser.parse_args()
    port = options.port or find_port()

    copy = options.copy.read_bytes()
    if len(copy) != FLASH_BYTES:
        sys.exit("The copy is not 16 MB, so it is not a full copy.")
    if copy[BENCH_START:].strip(b"\xff"):
        sys.exit("The scanner uses the area of the bench build for something else. Nothing was written.")
    normal_table = copy[TABLE:TABLE + TABLE_BYTES]

    with tempfile.TemporaryDirectory() as folder:
        folder = Path(folder)
        table_now = folder / "table.bin"
        esptool(port, "read_flash", hex(TABLE), hex(TABLE_BYTES), table_now)
        bench_table = (BUILD / "partitions.bin").read_bytes().ljust(TABLE_BYTES, b"\xff")
        if table_now.read_bytes() not in (normal_table, bench_table):
            sys.exit("The copy is from another scanner, or from before its partition table changed. Nothing was written.")

        if options.action == "restore":
            (folder / "normal.bin").write_bytes(normal_table)
            esptool(port, "write_flash", hex(TABLE), folder / "normal.bin")
            print("The normal firmware starts now.")
            return
        writes = [hex(BENCH_APP), BUILD / "firmware.bin"]
        if options.action == "install":
            (folder / "empty.bin").write_bytes(b"\xff" * BENCH_DATA_BYTES)
            writes = [hex(BENCH_START), folder / "empty.bin", *writes]
        esptool(port, "write_flash", *writes)
        # Last, so a copy that was cut short leaves the normal firmware in charge.
        esptool(port, "write_flash", hex(TABLE), BUILD / "partitions.bin")
        print("The bench build starts now.")


if __name__ == "__main__":
    main()
