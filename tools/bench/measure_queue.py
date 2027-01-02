#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 Paweł Kwiatkowski
# SPDX-License-Identifier: GPL-3.0-only
"""Scans labels while the PC is gone, then measures how long the scanner needs to send them all:

    measure_queue.py --token-file token --scans 128
"""

import argparse
import collections
import sys
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from measure import BATTERY_FULL_MV, BATTERY_PIN  # noqa: E402
from pc import LABEL_SCAN, Pc  # noqa: E402
from scanner import Scanner, ScannerError, use_platformio_python  # noqa: E402

# For 128 scans, from the first request on.
MOST_SECONDS = 60.0


def wait(done, limit, what):
    end = time.monotonic() + limit
    while not done():
        if time.monotonic() > end:
            raise ScannerError(what)
        time.sleep(0.01)


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--token-file", required=True, type=Path)
    parser.add_argument("--port")
    parser.add_argument("--scans", type=int, default=128)
    options = parser.parse_args()

    pc = Pc(options.token_file.read_text().strip())
    pc.announce()
    scanner = Scanner(options.port)
    try:
        scanner.wait_until_up()
        scanner.millivolts(BATTERY_PIN, BATTERY_FULL_MV)
        wait(lambda: pc.requests, 30, "the scanner never found the PC")
        pc.silent = True
        wait(lambda: "PC connected" not in scanner.text(), 20, "the scanner still sees the PC")

        wanted = collections.Counter()
        started = time.monotonic()
        for index in range(options.scans):
            code, amount = str(1000 + index), index % 8 + 2
            for _ in range(5):
                scanner.label(code)
                try:
                    scanner.wait_for_text(f"Code {code}", 2)
                    break
                except ScannerError:
                    continue
            wait_for = f"|{amount}|"
            for key, done in ((str(amount), lambda text: wait_for in text), ("A", lambda text: "|Cancel" not in text)):
                while not done(scanner.text()):
                    scanner.press(key)
                    time.sleep(0.1)
            wanted[code] += amount
        print(f"{options.scans} scans stored in {time.monotonic() - started:.0f} s, screen: {scanner.text()}")

        memory = scanner.memory()
        requests_before = len(pc.requests)
        scanner.clear()
        back = time.monotonic()
        pc.silent = False
        wait(lambda: len(pc.booked) >= options.scans, 300, "not every scan arrived")
        booked = time.monotonic()
        wait(lambda: not pc.results, 300, "not every result was acknowledged")
        done = time.monotonic()
        first = pc.requests[requests_before][0]
        print(f"PC back until the first request: {first - back:.1f} s")
        print(f"first request until all are booked: {booked - first:.1f} s")
        print(f"first request until all results are confirmed: {done - first:.1f} s, "
              f"{len(pc.requests) - requests_before} requests")
        print(f"memory before {memory}\nmemory after  {scanner.memory()}")
        print(f"flash writes: {scanner.totals()['flash']}")
        kinds = {kind for kind, _, _ in pc.booked.values()}
        if len(pc.booked) != options.scans or kinds != {LABEL_SCAN} or pc.stock() != dict(wanted) or pc.problems:
            sys.exit(f"Wrong stock or refused requests: {pc.problems[:5]}")
        if booked - first > MOST_SECONDS:
            sys.exit(f"It took {booked - first:.0f} s, and {MOST_SECONDS:.0f} s is the limit.")
        print(f"{options.scans} waiting scans booked in {booked - first:.1f} s, the stock is right")
    finally:
        scanner.close()
        pc.close()


if __name__ == "__main__":
    use_platformio_python()
    main()
