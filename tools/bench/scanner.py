# SPDX-FileCopyrightText: 2026 Paweł Kwiatkowski
# SPDX-License-Identifier: GPL-3.0-only
"""Controls a scanner with the bench build over USB: labels, keys, the screen and the stopwatch."""

import binascii
import collections
import contextlib
import glob
import importlib.util
import os
import sys
import threading
import time
from pathlib import Path

LINE_START = 0x01

# The same order as Probe in bench/src/bench_meter.h.
PROBES = ("label", "keys", "loop", "frame", "request", "connect", "discovery", "counter", "flash")

# esp_reset_reason() of a crash, the watchdogs and a supply that broke down.
BAD_RESETS = {4: "crash", 5: "watchdog", 6: "watchdog", 7: "watchdog", 9: "brownout"}
# A start that has come this far doesn't hang any more.
HEALTHY_UPTIME_MS = 8000

Event = collections.namedtuple("Event", "probe started took detail")
Total = collections.namedtuple("Total", "count sum longest")


class ScannerError(Exception):
    pass


def frame(text):
    data = text.encode()
    return b"\x01" + data + b"*%04X\n" % binascii.crc_hqx(data, 0xFFFF)


class LineSplitter:
    """Takes the scanner's answers out of its log. One can arrive in the middle of a log line."""

    def __init__(self):
        self.answer = None
        self.log = bytearray()

    def feed(self, data):
        answers, lines = [], []
        for byte in data:
            if byte == LINE_START:
                self.answer = bytearray()
            elif self.answer is not None:
                if byte != 0x0A:
                    self.answer.append(byte)
                    continue
                text, star, checksum = bytes(self.answer).rpartition(b"*")
                self.answer = None
                if star and checksum == b"%04X" % binascii.crc_hqx(text, 0xFFFF):
                    answers.append(text.decode("utf-8", "replace"))
            elif byte == 0x0A:
                lines.append(self.log.decode("utf-8", "replace").rstrip("\r"))
                self.log.clear()
            else:
                self.log.append(byte)
        return answers, lines


def use_platformio_python():
    """It brings pyserial along, which Python alone doesn't have."""
    python = Path.home() / ".platformio/penv/bin/python"
    if importlib.util.find_spec("serial") is None and python.exists():
        os.execv(python, [str(python), *sys.argv])


def find_port():
    """Its number changes when the scanner was off. The name under by-id doesn't."""
    ports = glob.glob("/dev/serial/by-id/usb-Espressif_USB_JTAG_serial_debug_unit_*")
    if len(ports) != 1:
        raise ScannerError(f"{len(ports)} scanners on USB, one is needed")
    return ports[0]


class Scanner:
    def __init__(self, port=None):
        import serial  # only needed with a real scanner

        # A chip that hangs takes nothing, and a write without a limit would wait for it for ever.
        self.port = serial.Serial(port or find_port(), 115200, timeout=0.01, write_timeout=1)
        self.log = []
        self._splitter = LineSplitter()
        self._answers = {}
        self._news = threading.Condition()
        self._next = int(time.time()) % 1000000 * 100
        self._open = True
        self._reader = threading.Thread(target=self._read, daemon=True)
        self._reader.start()

    def close(self):
        self._open = False
        self._reader.join()
        self.port.close()

    def _reopen(self):
        """The USB port is a part of the chip, so it's gone while the scanner is off."""
        self.port.close()
        while self._open and not self.port.is_open:
            with contextlib.suppress(OSError):
                self.port.open()
            time.sleep(0.02)

    def _read(self):
        while self._open:
            try:
                data = self.port.read(4096)
            except OSError:
                self._reopen()
                continue
            answers, lines = self._splitter.feed(data)
            if not answers and not lines:
                continue
            now = time.monotonic()
            with self._news:
                for answer in answers:
                    number, _, rest = answer.partition(" ")
                    self._answers[number] = rest
                self.log += [(now, line) for line in lines]
                self._news.notify_all()

    def ask(self, command, wait=0.5, tries=6):
        self._next += 1
        number = str(self._next)
        for _ in range(tries):
            with contextlib.suppress(OSError):
                self.port.write(frame(f"{number} {command}"))
            with self._news:
                if self._news.wait_for(lambda: number in self._answers, wait):
                    outcome, _, text = self._answers.pop(number).partition(" ")
                    if outcome != "ok":
                        raise ScannerError(f"refused: {command.split()[0]}")
                    return text
        raise ScannerError(f"no answer: {command.split()[0]}")

    def _values(self, command):
        return dict(pair.split("=", 1) for pair in self.ask(command).split())

    def hello(self):
        return self._values("hello")

    def memory(self):
        return {name: int(value) for name, value in self._values("memory").items()}

    def label(self, text):
        """The module ends every label with CR LF."""
        self.ask("label " + (text.encode() + b"\r\n").hex())

    def module(self, data, wait=0.3, baud=9600):
        """Sends raw bytes to the scanner module and returns what it answers. The app must not be scanning."""
        self.ask("frommodule")
        self.ask(f"tomodule {baud} {data.hex()}", wait=3)
        time.sleep(wait)
        return bytes.fromhex(self.ask("frommodule"))

    def module_has_power(self):
        return self.ask("modulepower") == "1"

    def press(self, key, ms=130):
        self.ask(f"keys {key} {ms}")
        time.sleep((ms + 60) / 1000)

    def text(self):
        return bytes.fromhex(self.ask("text")).decode("utf-8", "replace")

    def wait_for_text(self, wanted, limit=10.0):
        end = time.monotonic() + limit
        while time.monotonic() < end:
            shown = self.text()
            if wanted in shown:
                return shown
            time.sleep(0.02)
        raise ScannerError(f"'{wanted}' never came, the screen says '{self.text()}'")

    def picture(self):
        """64 rows of 128 pixels, 1 is dark."""
        data = bytes.fromhex(self.ask("picture"))
        return [[data[y // 8 * 128 + x] >> (y % 8) & 1 for x in range(128)] for y in range(64)]

    def clear(self):
        self.ask("clear")

    def totals(self):
        parts = [Total(*map(int, part.split(","))) for part in self.ask("totals").split()]
        return dict(zip(PROBES, parts))

    def events(self):
        """Everything since the last call, oldest first. Fails when some were lost."""
        events = []
        while True:
            lost, *parts = self.ask("events").split()
            if lost != "0":
                raise ScannerError(f"{lost} events lost, fetch them more often")
            if not parts:
                return events
            for part in parts:
                probe, started, took, detail = map(int, part.split(","))
                events.append(Event(PROBES[probe], started, took, detail))

    def millivolts(self, pin, value):
        self.ask(f"millivolts {pin} {value}")

    def pair(self, ssid, password, token):
        self.ask(f"pair {ssid.encode().hex()} {password.encode().hex()} {token}", wait=3, tries=1)
        self.restart()

    def _ask_for_the_last_time(self, command):
        with contextlib.suppress(ScannerError):
            self.ask(command, tries=1)

    def restart(self):
        self._ask_for_the_last_time("restart")

    def restart_with_stuck_reading(self):
        """Like a reset that hits the chip between two readings of the battery."""
        self._ask_for_the_last_time("stickreading")

    def tell_wrong_channel(self, channel):
        """The next start looks for the Wi-Fi there first, as if the router had moved."""
        self.ask(f"wrongchannel {channel}")

    def power_off(self, off_ms):
        """Holds * until it's off. Nobody is there to press * again, so a timer wakes it."""
        self.ask(f"wakeafter {off_ms}")
        self.press("*", 4500)
        end = time.monotonic() + 5
        while self.port.is_open:
            if time.monotonic() > end:
                raise ScannerError(f"it stays on, the screen says '{self.text()}'")
            time.sleep(0.01)

    def reset(self):
        """Pulls the reset pin, in the middle of whatever the chip is doing."""
        self.port.dtr = False
        self.port.rts = True
        time.sleep(0.05)
        self.port.rts = False

    def wait_until_up(self, limit=20.0):
        end = time.monotonic() + limit
        while time.monotonic() < end:
            try:
                return self.ask("hello", wait=0.1, tries=1)
            except ScannerError:
                continue
        raise ScannerError("the scanner did not start")

    def check_health(self, limit=30.0):
        """Fails when it can't get through a start, or starts again and again."""
        end, answered = time.monotonic() + limit, False
        while time.monotonic() < end:
            with contextlib.suppress(ScannerError):
                if int(self.hello()["uptime"]) >= HEALTHY_UPTIME_MS:
                    return
                answered = True
            time.sleep(0.2)
        starts = sum("R1 booting" in line for _, line in self.log)
        if answered or starts > 1:
            raise ScannerError(f"the scanner starts again and again, {starts} times in {limit:.0f} s")
        raise ScannerError(f"the scanner said nothing for {limit:.0f} s")


def passed(later, earlier):
    """Microseconds between two of the scanner's times. Its clock starts again at 0 after 71 minutes."""
    return (later - earlier) & 0xFFFFFFFF
