#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 Paweł Kwiatkowski
# SPDX-License-Identifier: GPL-3.0-only
"""Measures how fast a scanner with the bench build is, against the test PC. Run it before and after a change:

    measure.py --token-file token --save before.json
    measure.py --token-file token --compare before.json

It fails when something is slower than the targets in LIMITS.
"""

import argparse
import json
import statistics
import subprocess
import sys
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from pc import LABEL_SCAN, add_pc_options, open_pc  # noqa: E402
from scanner import Scanner, ScannerError, passed, use_platformio_python  # noqa: E402

BATTERY_PIN = 1
BATTERY_FULL_MV = 2000  # half of the cell's voltage

# The worst one of all may not be over it.
LIMITS = {"label to screen, ms": 100, "bag to screen, ms": 100, "A to amount on screen, ms": 1000}

# As long as the label on a real DigiKey bag.
BAG = ("[)>\x1e06\x1dP311-10.0KHRCT-ND\x1d1PRC0603FR-0710KL\x1dK\x1d1K76543210\x1d10K87654321\x1d11K1\x1d4LTW\x1dQ100"
       "\x1d11ZPICK\x1d12Z1234567\x1d13Z123456\x1d20Z000000\x1e\x04")


def checksum(text):
    """The firmware marks a frame with this checksum of its text."""
    crc = 0xFFFF
    for byte in text.encode():
        crc ^= byte
        for _ in range(8):
            crc = crc >> 1 ^ 0x8408 if crc & 1 else crc >> 1
    return crc ^ 0xFFFF


class Bench:
    def __init__(self, scanner, pc):
        self.scanner = scanner
        self.pc = pc
        self.presses = 0
        self.lost_presses = 0

    def ready(self):
        self.scanner.wait_for_text("Ready to scan", 30)

    def press(self, key, done):
        """Like a person: presses again when nothing happened. Counts the presses that got lost."""
        for _ in range(8):
            self.presses += 1
            self.scanner.press(key)
            end = time.monotonic() + 0.4
            while time.monotonic() < end:
                if done(self.scanner.text()):
                    return
                time.sleep(0.02)
            self.lost_presses += 1
        raise ScannerError(f"{key} does nothing, the screen says '{self.scanner.text()}'")

    def cancel(self):
        self.press("C", lambda text: "|Cancel" not in text)

    def story(self, start, act, until, limit=10.0):
        """Does something and returns [(ms since the start, text)] for every new text on the screen."""
        texts = {checksum(self.scanner.text()): None}
        first = next(iter(texts))
        self.scanner.clear()
        act()
        events, end = [], time.monotonic() + limit
        while time.monotonic() < end:
            text = self.scanner.text()
            texts[checksum(text)] = text
            if until(text):
                break
            time.sleep(0.005)
        else:
            raise ScannerError(f"it never came, the screen says '{text}'")
        time.sleep(0.05)
        events = self.scanner.events()
        begin = next(event for event in events if event.probe == start)
        zero = begin.started + (begin.took if start == "label" else 0)
        shown, story = first, []
        for event in events:
            if event.probe != "frame" or event.detail == shown:
                continue
            shown = event.detail
            after = passed(event.started + event.took, zero)
            if after < 1 << 31:
                story.append((after / 1000, texts.get(shown) or "?"))
        return story

    def label_to_screen(self, label, times):
        """The times, and how many labels never reached the screen."""
        found, lost = [], 0
        for index in range(times):
            self.ready()
            # Every time at another moment between two redraws.
            time.sleep(0.2 + index * 0.013 % 0.3)
            try:
                story = self.story("label", lambda: self.scanner.label(label), lambda text: "|Cancel" in text, 1.5)
            except ScannerError:
                lost += 1
                continue
            found.append(story[0][0])
            self.cancel()
        return found, lost

    def label_to_name(self, times):
        found = []
        for _ in range(times):
            self.ready()
            time.sleep(0.3)
            name = self.pc.names["1234"]
            story = self.story("label", lambda: self.scanner.label("1234"), lambda text: name in text)
            found.append(next(ms for ms, text in story if name in text))
            self.cancel()
        return found

    def key_to_screen(self, times):
        found = []
        self.ready()
        self.scanner.label("1234")
        self.scanner.wait_for_text(self.pc.names["1234"])
        digits = ""
        for index in range(times):
            # Not 1, that is the amount it starts with.
            digit = str(index % 8 + 2)
            wanted = f"|{digits + digit}|"
            story = self.story("keys", lambda: self.scanner.press(digit), lambda text: wanted in text)
            found.append(story[0][0])
            digits += digit
            if len(digits) == 3:
                while digits:
                    shown = f"|{digits}|"
                    self.press("#", lambda text: shown not in text)
                    digits = digits[:-1]
        self.cancel()
        return found

    def scan_to_result(self, times):
        """From pressing A until the screen shows the amount, and until the PC has booked it."""
        shown, booked = [], []
        for index in range(times):
            self.ready()
            time.sleep(0.5)
            self.scanner.label("1234")
            self.scanner.wait_for_text(self.pc.names["1234"])
            amount = str(index % 9 + 1)
            self.press(amount, lambda text: f"|{amount}|" in text)
            before = len(self.pc.booked)
            wanted = (LABEL_SCAN, "1234", int(amount))
            pressed = time.monotonic()
            story = self.story("keys", lambda: self.scanner.press("A"),
                               lambda text: f"|{amount}|" in text and "|Cancel" not in text)
            shown.append(next(ms for ms, text in story if "|Cancel" not in text and f"|{amount}|" in text))
            while len(self.pc.booked) == before and time.monotonic() - pressed < 10:
                time.sleep(0.002)
            if self.pc.last_booked_at is not None:
                booked.append((self.pc.last_booked_at - pressed) * 1000)
            if len(self.pc.booked) != before + 1 or next(reversed(self.pc.booked.values())) != wanted:
                raise ScannerError(f"{wanted} was not booked once: {list(self.pc.booked.values())[before:]}")
        return shown, booked

    def at_rest(self, seconds):
        self.ready()
        time.sleep(2)
        self.scanner.clear()
        time.sleep(seconds)
        totals = self.scanner.totals()
        events = self.scanner.events()
        requests = [event.took / 1000 for event in events if event.probe == "request"]
        connects = [event.took / 1000 for event in events if event.probe == "connect"]
        return totals, requests, connects


def summary(values):
    ordered = sorted(values)
    return {"n": len(ordered), "median": round(statistics.median(ordered), 1),
            "worst": round(ordered[-1], 1)} if ordered else {"n": 0}


def measure(bench, times):
    """Yields (name, values) as soon as each is known."""
    for name, label in (("label", "1234"), ("bag", BAG)):
        found, lost = bench.label_to_screen(label, 2 * times)
        yield f"{name} to screen, ms", {**summary(found), "lost": lost}
    yield "label to name, ms", summary(bench.label_to_name(times))
    yield "key to screen, ms", summary(bench.key_to_screen(times))
    shown, booked = bench.scan_to_result(times)
    yield "A to amount on screen, ms", summary(shown)
    if booked:
        yield "A to booked on the PC, ms", summary(booked)
    totals, requests, connects = bench.at_rest(60)
    yield "request at rest, ms", summary(requests)
    yield "connect at rest, ms", summary(connects)
    for probe in ("frame", "loop"):
        total = totals[probe]
        yield f"one {probe}, ms", {"n": total.count, "average": round(total.sum / max(1, total.count) / 1000, 1),
                                   "worst": round(total.longest / 1000, 1)}
    yield "presses of 130 ms", {"n": bench.presses, "lost": bench.lost_presses}
    yield "memory", bench.scanner.memory()


def too_slow(result):
    problems = [f"{name}: {result[name]['worst']}, and {limit} is the limit" for name, limit in LIMITS.items()
                if result[name].get("worst", 0) > limit]
    problems += [f"{name}: {values['lost']} of {values['n'] + values['lost']} got lost" for name, values in result.items()
                 if "to screen" in name and values.get("lost")]
    return problems


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    add_pc_options(parser)
    parser.add_argument("--port")
    parser.add_argument("--times", type=int, default=20)
    parser.add_argument("--save", type=Path)
    parser.add_argument("--compare", type=Path)
    options = parser.parse_args()

    pc = open_pc(options)
    pc.names = {"1234": "Resistor 10k"}
    pc.announce()
    scanner = Scanner(options.port)
    try:
        scanner.wait_until_up()
        scanner.millivolts(BATTERY_PIN, BATTERY_FULL_MV)
        time.sleep(8)
        bench = Bench(scanner, pc)
        if "|Cancel" in scanner.text():
            bench.cancel()
        commit = subprocess.run(["git", "describe", "--always", "--dirty"], capture_output=True, text=True).stdout.strip()
        before = json.loads(options.compare.read_text())["values"] if options.compare else {}
        result = {}
        for name, values in measure(bench, options.times):
            result[name] = values
            print(f"{name:26} {before.get(name, '')}  {values}", flush=True)
        if pc.problems:
            sys.exit(f"The PC had to refuse something: {pc.problems[:5]}")
        booked = len(pc.booked)
        time.sleep(3)
        if len(pc.booked) != booked:
            sys.exit("A scan arrived twice.")
        if options.save:
            options.save.write_text(json.dumps({"commit": commit, "values": result}, indent=1))
        if too_slow(result):
            sys.exit("\n".join(too_slow(result)))
        print(f"label on the screen after {result['label to screen, ms']['median']:.0f} ms, "
              f"the result after {result['A to amount on screen, ms']['median']:.0f} ms, no label lost")
    finally:
        scanner.close()
        pc.close()


if __name__ == "__main__":
    use_platformio_python()
    main()
