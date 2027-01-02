#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 Paweł Kwiatkowski
# SPDX-License-Identifier: GPL-3.0-only
"""Scans parts while everything goes wrong around the scanner, then checks that the test PC booked each scan once.

    stories.py --token-file token --scans 500
    stories.py --token-file token --scans 200 --only reset-while-storing
    stories.py --token-file token --scans 350 --only nothing

--seed repeats a story, as far as real hardware does that.
"""

import argparse
import collections
import random
import re
import sys
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from measure import BATTERY_FULL_MV, BATTERY_PIN  # noqa: E402
from pc import LABEL_SCAN, add_pc_options, open_pc  # noqa: E402
from scanner import BAD_RESETS, Scanner, ScannerError, use_platformio_python  # noqa: E402

# In us. A finger can be on a key for only 100 ms, and the scanner has to see it twice, 20 ms apart.
LONGEST_LOOP = 60000


class Story:
    def __init__(self, scanner, pc, seed):
        self.scanner = scanner
        self.pc = pc
        self.random = random.Random(seed)
        self.next_code = 1000
        # Code: amount. Stored for sure, and maybe stored because something hit in between.
        self.stored = {}
        self.maybe = {}
        self.done = collections.Counter()
        self.problems = []
        self.least_memory = {}
        # What an earlier run left in the scanner.
        self.old = set()

    # What a person does.

    def scan(self):
        """Leaves the amount open. It's below zero when B has to take the parts away."""
        code, amount = str(self.next_code), self.random.randint(2, 99)
        self.next_code += 1
        for _ in range(6):
            self.scanner.label(code)
            if self._see(lambda text: f"Code {code}" in text, 1.5):
                break
            # A message or a menu can be in the way.
            self.scanner.press("C")
        else:
            raise ScannerError(f"label {code} never came, the screen says '{self.scanner.text()}'")
        self.scanner.clear()
        for digit in str(amount):
            self.scanner.press(digit)
        loop = self.scanner.totals()["loop"].longest
        if loop > LONGEST_LOOP:
            self.problems.append(f"{code}: nobody looked at the keys for {loop // 1000} ms")
        if not self._see(lambda text: f"|{amount}|" in text, 1.0):
            self.problems.append(f"{code}: typed {amount}, the screen says {self._shown_amount()}")
            amount = self._shown_amount()
        return code, amount if self.random.random() < 0.7 else -amount

    def book(self, code, amount):
        self.maybe[code] = amount
        key = "A" if amount > 0 else "B"
        for _ in range(5):
            self.scanner.press(key)
            if self._see(lambda text: f"Code {code}" not in text or "|Cancel" not in text, 1.0):
                break
        else:
            raise ScannerError(f"{key} does nothing, the screen says '{self.scanner.text()}'")
        self.stored[code] = self.maybe.pop(code)

    # What goes wrong.

    def nothing(self):
        self.book(*self.scan())

    def reset(self):
        self.book(*self.scan())
        time.sleep(self.random.uniform(0, 1.5))
        self._note_memory()
        self.scanner.reset()
        self._started()

    def reset_while_storing(self):
        code, amount = self.scan()
        self.maybe[code] = amount
        self.scanner.ask(f"keys {'A' if amount > 0 else 'B'} 130")
        time.sleep(self.random.uniform(0, 0.06))
        # What the screen has called stored must not get lost.
        if f"Code {code}" not in self.scanner.text():
            self.stored[code] = self.maybe.pop(code)
        self.scanner.reset()
        self._started()

    def restart(self):
        self.book(*self.scan())
        self.scanner.restart()
        self._started()

    def power_off(self):
        self.book(*self.scan())
        self._go_ready()
        self.scanner.power_off(self.random.randint(1000, 4000))
        self._started()

    def standby(self):
        self.book(*self.scan())
        self._go_ready()
        self.scanner.press("D", 2300)
        time.sleep(self.random.uniform(0.5, 4))
        self.scanner.press("D", 2300)

    def lost_wifi(self):
        code, amount = self.scan()
        self.scanner.ask("dropwifi")
        self.book(code, amount)

    def _trouble(self, **behaviour):
        normal = {name: getattr(self.pc, name) for name in behaviour}
        for name, value in behaviour.items():
            setattr(self.pc, name, value)
        for _ in range(self.random.randint(1, 5)):
            self.book(*self.scan())
        time.sleep(self.random.uniform(0, 6))
        for name, value in normal.items():
            setattr(self.pc, name, value)

    def silent_pc(self):
        self._trouble(silent=True)

    def slow_pc(self):
        self._trouble(delay=self.random.uniform(0.3, 6))

    def lost_answers(self):
        self._trouble(lose_answers=True)

    def restart_pc(self):
        """Inventatory crashes while scans are on the way, and somebody starts it again."""
        for _ in range(self.random.randint(1, 4)):
            self.book(*self.scan())
        time.sleep(self.random.uniform(0, 0.3))
        self.pc.restart()

    # Around it.

    def _see(self, done, limit):
        end = time.monotonic() + limit
        while time.monotonic() < end:
            if done(self.scanner.text()):
                return True
            time.sleep(0.01)
        return False

    def _shown_amount(self):
        shown = re.search(r"\|(\d+)\|A\|", self.scanner.text())
        if not shown:
            raise ScannerError(f"no amount on the screen: '{self.scanner.text()}'")
        return int(shown[1])

    def _go_ready(self):
        if not self._see(lambda text: "Ready to scan" in text, 30):
            raise ScannerError(f"it never got ready, the screen says '{self.scanner.text()}'")

    def _started(self):
        self.scanner.wait_until_up()
        reason = int(self.scanner.hello()["reset"])
        if reason in BAD_RESETS:
            self.problems.append(f"start after a {BAD_RESETS[reason]}")
        self.scanner.millivolts(BATTERY_PIN, BATTERY_FULL_MV)
        self._go_ready()

    def _note_memory(self):
        for name, value in self.scanner.memory().items():
            self.least_memory[name] = min(value, self.least_memory.get(name, value))

    def _wait_until_sent(self):
        """Every scan has arrived, and the scanner knows every result."""
        asked, end = len(self.pc.requests), time.monotonic() + 300
        while time.monotonic() < end:
            if len(self.pc.requests) > asked and self.pc.waiting == 0 and not self.pc.results:
                return
            time.sleep(0.2)
        raise ScannerError(f"{self.pc.waiting} scans never arrived, the screen says '{self.scanner.text()}'")

    def play(self, scans, kinds):
        self._started()
        self._wait_until_sent()
        self.old = set(self.pc.booked)
        while self.next_code < 1000 + scans:
            kind = self.random.choice(kinds)
            uptime = int(self.scanner.hello()["uptime"])
            getattr(self, kind.replace("-", "_"))()
            self.done[kind] += 1
            if kind in ("nothing", "standby", "lost-wifi", "silent-pc", "slow-pc", "lost-answers", "restart-pc"):
                if int(self.scanner.hello()["uptime"]) < uptime:
                    self.problems.append(f"it restarted by itself during {kind}")
            if sum(self.done.values()) % 25 == 0:
                print(f"{len(self.stored)} stored, {len(self.maybe)} maybe, {len(self.pc.booked)} booked, "
                      f"{dict(self.done)}", flush=True)
        self._note_memory()

    def scene(self):
        """What there is to see when it can't go on."""
        now = time.monotonic()
        lines = [f"{at - now:7.1f} s  {line}" for at, line in self.scanner.log[-40:]]
        try:
            lines += [f"screen: {self.scanner.text()}", f"{self.scanner.hello()}", f"waiting on the PC: {self.pc.waiting}"]
        except ScannerError as error:
            lines.append(str(error))
        return "\n".join(["", *lines, f"disturbances: {dict(self.done)}", *self.problems])

    def check(self):
        """Everything that was stored is there once, and nothing else."""
        self._wait_until_sent()
        times, stock = collections.Counter(), collections.Counter()
        for event, (kind, code, amount) in self.pc.booked.items():
            if event in self.old:
                continue
            times[code] += 1
            stock[code] += amount
            if kind != LABEL_SCAN:
                self.problems.append(f"{code}: booked as {kind}")
        totals = collections.Counter()
        for _, code, amount in self.pc.booked.values():
            totals[code] += amount
        if {code: amount for code, amount in totals.items() if amount} != {c: a for c, a in self.pc.stock().items() if a}:
            self.problems.append("the counts of the parts don't fit what was booked")
        for code, amount in self.stored.items():
            if times[code] != 1 or stock[code] != amount:
                self.problems.append(f"{code}: booked {times[code]} times, {stock[code]} instead of {amount}")
        for code, amount in self.maybe.items():
            if times[code] > 1 or stock.get(code, amount) != amount:
                self.problems.append(f"{code}: booked {times[code]} times, {stock[code]} instead of {amount}")
        for code in set(stock) - set(self.stored) - set(self.maybe):
            self.problems.append(f"{code} was never scanned")
        return self.problems + self.pc.problems


KINDS = ("nothing", "reset", "reset-while-storing", "restart", "power-off", "standby", "lost-wifi", "silent-pc",
         "slow-pc", "lost-answers")
# Only with the real app.
APP_KINDS = (*KINDS, "restart-pc")


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    add_pc_options(parser)
    parser.add_argument("--port")
    parser.add_argument("--scans", type=int, default=100)
    parser.add_argument("--only", choices=APP_KINDS, action="append")
    parser.add_argument("--seed", type=int, default=int(time.time()))
    options = parser.parse_args()

    pc = open_pc(options)
    pc.announce()
    scanner = Scanner(options.port)
    story = Story(scanner, pc, options.seed)
    print(f"seed {options.seed}")
    try:
        scanner.wait_until_up()
        memory = scanner.memory()
        try:
            story.play(options.scans, options.only or (APP_KINDS if options.inventatory else KINDS))
        except ScannerError as error:
            print(story.scene(), flush=True)
            sys.exit(str(error))
        problems = story.check()
        print(f"{len(story.stored)} scans stored, {len(story.maybe)} interrupted, {len(pc.booked) - len(story.old)} booked, "
              f"{len(pc.requests)} requests\n{dict(story.done)}")
        print(f"memory at first {memory}\nmemory at last  {scanner.memory()}\nthe least        {story.least_memory}")
        if problems:
            sys.exit("\n".join(problems))
        print(f"{len(story.stored) + len(story.maybe)} scans and {sum(story.done.values()) - story.done['nothing']} disturbances, "
              "none lost or booked twice")
    finally:
        scanner.close()
        pc.close()


if __name__ == "__main__":
    use_platformio_python()
    main()
