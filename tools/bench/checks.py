#!/usr/bin/env python3
# Inventatory Scan R1
# Checks the starts, standby, the Wi-Fi and the keys of a scanner with the bench build.
#
# SPDX-FileCopyrightText: 2026 Paweł Kwiatkowski
# SPDX-License-Identifier: GPL-3.0-only
"""One check at a time, against the test PC:

    checks.py --token-file token starts --times 50

starts         resets, restarts and switches it off. The scanner module and the PC have to be there every time
stuck-reading  starts after a reset that hit the chip between two readings of the battery
wrong-channel  starts while the scanner remembers a Wi-Fi channel that the router has left
wifi           counts the packets that get lost on the way to the scanner and back
standby        goes to standby and back, with a scan after each
two-pcs        starts with another Inventatory in the network, which answers first
quick-taps     types with taps of 80 ms while 60 waiting scans are sent
memory         free memory after 10 requests and after --times
"""

import argparse
import random
import re
import statistics
import subprocess
import sys
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from measure import BATTERY_FULL_MV, BATTERY_PIN  # noqa: E402
from pc import Pc  # noqa: E402
from scanner import BAD_RESETS, Scanner, ScannerError, use_platformio_python  # noqa: E402
from stories import LONGEST_LOOP, Story  # noqa: E402

# A start takes 4 to 7 s with a good Wi-Fi.
SLOWEST_START = 15.0
# The scanner looks for 3 s before it believes that a PC isn't its own.
SLOWEST_START_WITH_TWO_PCS = 20.0
SLOWEST_WAKE = 8.0
# Next to the router none gets lost. With a wide channel it was 3 to 5 of 10.
MOST_LOST_PACKETS = 0.05
PINGS = 200
# Nobody holds a key for less.
QUICK_TAP_MS = 80
# press() leaves 60 ms after a tap. Two taps of the same key with less than 100 ms in between can count as one.
MORE_BETWEEN_TAPS = 0.04
# The app runs in the Arduino loop task, the network in its own one.
STACKS = {"stack.app": 8192, "stack.net": 8192}


def spread(seconds):
    return f"{statistics.median(seconds):.1f} s (worst {max(seconds):.1f})" if seconds else "never"


class Checks:
    def __init__(self, scanner, pc, seed):
        self.scanner = scanner
        self.pc = pc
        self.random = random.Random(seed)
        self.story = Story(scanner, pc, seed)
        self.problems = self.story.problems

    def begin(self):
        """Leaves nothing open from an earlier run."""
        self.story._started()
        self.story._wait_until_sent()
        self.story.old = set(self.pc.booked)

    def start(self, how, limit=40.0):
        """Starts it and returns (seconds until the module is ready, until the PC is there). None: never."""
        self.scanner.log.clear()
        how()
        self.scanner.wait_until_up(30)
        hello = self.scanner.hello()
        if int(hello["reset"]) in BAD_RESETS:
            self.problems.append(f"start after a {BAD_RESETS[int(hello['reset'])]}")
        began = time.monotonic() - int(hello["uptime"]) / 1000
        self.scanner.millivolts(BATTERY_PIN, BATTERY_FULL_MV)
        module = pc = None
        while time.monotonic() - began < limit and (module is None or pc is None):
            text = self.scanner.text()
            if "SCN-01" in text:
                self.problems.append("the scanner module did not answer (SCN-01)")
                break
            if pc is None and "PC connected" in text:
                pc = time.monotonic() - began
            ready = next((line for _, line in list(self.scanner.log) if "GM65 ready after" in line), None)
            if ready:
                module = int(re.search(r"after (\d+) ms", ready)[1]) / 1000
            time.sleep(0.02)
        return module, pc

    def _starts(self, how, times, slowest):
        found = []
        for index in range(times):
            module, pc = self.start(how)
            if module is None:
                self.problems.append(f"start {index + 1}: the scanner module never got ready")
            if pc is None or pc > slowest:
                self.problems.append(f"start {index + 1}: " + ("no PC" if pc is None else f"the PC after {pc:.1f} s"))
            found += [pc] if pc else []
        return found

    def starts(self, times):
        numbers = set()
        found = []
        kinds = {"reset": self.scanner.reset, "restart": self.scanner.restart,
                 "off and on": lambda: self.scanner.power_off(1500)}
        for name, how in kinds.items():
            def start_it(how=how):
                # Holding * only switches it off from the Ready screen.
                self.story._go_ready()
                how()
            for _ in range(times):
                found += self._starts(start_it, 1, SLOWEST_START)
                numbers.add(self.scanner.hello()["random"])
            print(f"{name}: {times} times", flush=True)
        if len(numbers) != 3 * times:
            self.problems.append("two starts began with the same random number")
        return f"{3 * times} starts, the PC was there after {spread(found)}"

    def stuck_reading(self, times):
        found = self._starts(self.scanner.restart_with_stuck_reading, times, SLOWEST_START)
        self.scanner.check_health()
        return f"{times} starts after a stuck battery reading, {spread(found)}"

    def wrong_channel(self, times):
        def start_it():
            self.scanner.tell_wrong_channel(self.random.randint(1, 13))
            self.scanner.reset()
        return f"{times} starts with a wrong Wi-Fi channel, {spread(self._starts(start_it, times, SLOWEST_START))}"

    def wifi(self, times):
        lost = []
        for _ in range(times):
            self.start(self.scanner.reset)
            output = subprocess.run(["ping", "-n", "-q", "-i", "0.05", "-W", "1", "-c", str(PINGS), self.pc.scanner_address],
                                    capture_output=True, text=True).stdout
            received = re.search(r"(\d+) received", output)
            lost.append(1 - int(received[1]) / PINGS if received else 1)
        if max(lost) > MOST_LOST_PACKETS:
            self.problems.append("lost packets after each start: " + ", ".join(f"{share:.0%}" for share in lost))
        return f"{sum(lost) / len(lost):.1%} of {times * PINGS} packets lost"

    def standby(self, times):
        self.begin()
        found = []
        for _ in range(times):
            self.story._go_ready()
            self.scanner.press("D", 2300)
            time.sleep(1.5)
            self.scanner.clear()
            time.sleep(3)
            if self.scanner.totals()["frame"].count:
                self.problems.append("it draws in standby")
            if self.scanner.hello()["mhz"] != "80":
                self.problems.append("it runs at full speed in standby")
            self.scanner.press("D", 2300)
            woken = time.monotonic()
            self.scanner.wait_for_text("PC connected", 30)
            found.append(time.monotonic() - woken)
            if self.scanner.hello()["mhz"] != "240":
                self.problems.append("it stays slow after standby")
            self.story.nothing()
        if max(found) > SLOWEST_WAKE:
            self.problems.append(f"the PC came back {max(found):.1f} s after standby")
        self.story.check()
        return f"{times} times to standby and back, the PC was there after {spread(found)}"

    def two_pcs(self, times):
        other = Pc("ff" * 32)
        # The one that is there first answers first.
        self.pc.hide()
        other.announce("Another Inventatory")
        try:
            time.sleep(2)
            self.pc.announce()
            time.sleep(2)
            found = self._starts(self.scanner.restart, times, SLOWEST_START_WITH_TWO_PCS)
            if not other.problems:
                self.problems.append("the other PC was never asked, so this proved nothing")
        finally:
            other.close()
        return f"{times} starts with two PCs, its own one after {spread(found)}"

    def _tap(self, key):
        self.scanner.press(key, QUICK_TAP_MS)
        time.sleep(MORE_BETWEEN_TAPS)

    def quick_taps(self, times):
        self.begin()
        taps = 0
        for _ in range(times):
            self.pc.silent = True
            for _ in range(60):
                self.story.nothing()
            self.pc.waiting, self.pc.silent = None, False
            code = str(self.story.next_code)
            self.story.next_code += 1
            self.scanner.label(code)
            if not self.story._see(lambda text: f"Code {code}" in text, 2):
                raise ScannerError(f"label {code} never came")
            while self.pc.waiting is None:
                time.sleep(0.02)
            end = time.monotonic() + 60
            while time.monotonic() < end and not (self.pc.waiting == 0 and not self.pc.results):
                number = str(self.random.randint(100, 999))
                self.scanner.clear()
                for digit in number:
                    self._tap(digit)
                taps += 3
                shown = self.story._shown_amount()
                if str(shown) != number:
                    self.problems.append(f"tapped {number}, the screen says {shown}")
                longest = self.scanner.totals()["loop"].longest
                if longest > LONGEST_LOOP:
                    self.problems.append(f"nobody looked at the keys for {longest // 1000} ms")
                for _ in range(len(str(shown))):
                    self._tap("#")
            self.scanner.press("C")
        self.story.check()
        return f"{taps} quick taps while {60 * times} scans went to the PC"

    def memory(self, times):
        self.scanner.restart()
        self.begin()
        first, free = len(self.pc.requests), {}
        for mark in (10, times):
            while len(self.pc.requests) - first < mark:
                self.story.nothing()
            # Each result stays on the screen for 3.5 s, and this goes faster than a person scans.
            self._rest()
            free[mark] = self.scanner.memory()
            print(f"after {len(self.pc.requests) - first} requests: {free[mark]}", flush=True)
        # One more or one less small block is no leak.
        if free[10]["free"] - free[times]["free"] > 1024:
            self.problems.append(f"{free[10]['free']} bytes were free, and {free[times]['free']} after {times} requests")
        for name, size in STACKS.items():
            if free[times][name] < size / 4:
                self.problems.append(f"{name}: {free[times][name]} of {size} bytes left")
        self.story.check()
        return f"{free[10]['free']} bytes free, {free[times]['free']} after {times} requests"

    def _rest(self):
        end = time.monotonic() + 1800
        while (self.pc.results or self.pc.waiting) and time.monotonic() < end:
            time.sleep(0.5)
        self.story._go_ready()
        time.sleep(3)


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--token-file", required=True, type=Path)
    parser.add_argument("--port")
    parser.add_argument("check", choices=("starts", "stuck-reading", "wrong-channel", "wifi", "standby", "two-pcs",
                                          "quick-taps", "memory"))
    parser.add_argument("--times", type=int, default=5)
    parser.add_argument("--seed", type=int, default=int(time.time()))
    options = parser.parse_args()

    pc = Pc(options.token_file.read_text().strip())
    pc.announce()
    scanner = Scanner(options.port)
    print(f"seed {options.seed}")
    try:
        scanner.wait_until_up()
        checks = Checks(scanner, pc, options.seed)
        result = getattr(checks, options.check.replace("-", "_"))(options.times)
        problems = checks.problems + [problem for problem in pc.problems if problem not in checks.problems]
    finally:
        scanner.close()
        pc.close()
    if problems:
        sys.exit("\n".join(problems))
    print(result)


if __name__ == "__main__":
    use_platformio_python()
    main()
