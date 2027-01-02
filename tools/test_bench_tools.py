#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 Paweł Kwiatkowski
# SPDX-License-Identifier: GPL-3.0-only
"""Tests for tools/bench, without a scanner. Run from the repository root:

    python3 -m unittest discover -s tools -p 'test_*.py'
"""

import contextlib
import hashlib
import io
import json
import re
import socket
import struct
import subprocess
import sys
import tempfile
import threading
import unittest
import unittest.mock
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools/bench"))
sys.path.insert(0, str(ROOT / "tools"))
import install  # noqa: E402
import inventatory  # noqa: E402
import measure  # noqa: E402
import pc  # noqa: E402
import round as cable_round  # noqa: E402
import scanner  # noqa: E402
from ota_serve import request_mac  # noqa: E402

TOKEN = "000102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f"
DEVICE = "Inventatory-SCANNER-R1"


class LinkTest(unittest.TestCase):
    def test_an_answer_inside_a_log_line_leaves_both_whole(self):
        answers, lines = scanner.LineSplitter().feed(b"Battery 32" + scanner.frame("7 ok done") + b"57 mV\r\n")
        self.assertEqual(["7 ok done"], answers)
        self.assertEqual(["Battery 3257 mV"], lines)

    def test_a_damaged_answer_is_dropped(self):
        damaged = scanner.frame("7 ok 1234").replace(b"1234", b"1284")
        self.assertEqual([], scanner.LineSplitter().feed(damaged)[0])

    def test_an_answer_may_arrive_in_pieces(self):
        splitter = scanner.LineSplitter()
        whole = scanner.frame("7 ok 1*2")
        self.assertEqual([], splitter.feed(whole[:6])[0])
        self.assertEqual(["7 ok 1*2"], splitter.feed(whole[6:])[0])

    def test_the_probes_are_in_the_order_of_the_firmware(self):
        header = (ROOT / "bench/src/bench_meter.h").read_text()
        names = re.search(r"enum class Probe : uint8_t \{(.*?)\}", header, re.S).group(1)
        self.assertEqual(len(scanner.PROBES), len(re.findall(r"\w+", names)) - 1)

    def test_time_goes_on_after_the_clock_starts_again(self):
        self.assertEqual(20, scanner.passed(10, 2**32 - 10))


class PcTest(unittest.TestCase):
    def setUp(self):
        self.pc = pc.Pc(TOKEN)
        self.addCleanup(self.pc.close)
        self.counter = 0

    def send(self, events=(), acks=(), counter=None, token=TOKEN):
        self.counter += 1
        counter = counter or self.counter
        body = json.dumps({"requestId": "r", "events": list(events), "resultAcks": list(acks)}).encode()
        headers = {"x-inventatory-device": DEVICE, "x-inventatory-counter": str(counter),
                   "x-inventatory-mac": request_mac(token, "POST", pc.SYNC_PATH, DEVICE, counter, body)}
        return self.pc.answer(pc.SYNC_PATH, headers, body)

    def scan(self, number, value=1):
        return {"eventId": f"e{number}", "type": "add", "code": "1234", "value": value}

    def test_a_scan_that_comes_twice_is_booked_once(self):
        self.send([self.scan(1)])
        self.send([self.scan(1)])
        self.assertEqual({"1234": 1}, self.pc.stock())
        self.assertEqual([], self.pc.problems)

    def test_another_scan_under_a_known_id_is_a_problem(self):
        self.send([self.scan(1)])
        self.send([self.scan(1, 5)])
        self.assertEqual(1, len(self.pc.problems))

    def test_a_request_number_that_comes_back_is_refused(self):
        self.send(counter=5)
        self.assertIn(b" 409 ", self.send([self.scan(1)], counter=5))
        self.assertEqual({}, self.pc.stock())

    def test_a_wrong_signature_is_refused(self):
        self.assertIn(b" 401 ", self.send([self.scan(1)], token=TOKEN[::-1]))
        self.assertEqual({}, self.pc.stock())

    def test_a_result_comes_until_it_is_acknowledged(self):
        self.send([self.scan(1)])
        self.assertIn(b"result-e1", self.send())
        self.assertNotIn(b"result-e1", self.send(acks=["result-e1"]))


class Nvs(unittest.TestCase):
    """Makes the pages that the scanner's setup is stored in."""

    def entry(self, namespace, kind, key, data, text=b""):
        text = text.ljust(-(-len(text) // 32) * 32, b"\xff")
        head = bytes([namespace, kind, 1 + len(text) // 32, 0xFF]) + b"\0" * 4 + key.encode().ljust(16, b"\0")
        return head + data.ljust(8, b"\xff") + text

    def string(self, namespace, key, text):
        text = text.encode() + b"\0"
        return self.entry(namespace, 0x21, key, struct.pack("<H", len(text)), text)


class CopyTest(Nvs):
    def test_only_the_wanted_texts_leave_the_copy(self):
        old = self.string(2, "ssid", "old network")
        entries = (self.entry(0, 1, "other", b"\1") + self.entry(0, 1, "inv_setup", b"\2") + old +
                   self.string(1, "ssid", "somebody else") + self.string(2, "ssid", "a network with a long name, 33+") +
                   self.string(2, "password", "") + self.string(2, "token", "secret"))
        count = len(entries) // 32
        states = (1 << 252) - 1
        for index in range(count):
            erased = 2 <= index < 2 + len(old) // 32
            states &= ~(3 << 2 * index)
            states |= (0 if erased else 2) << 2 * index
        page = b"\0" * 32 + states.to_bytes(32, "little") + entries
        copy = b"\xff" * install.NVS + page.ljust(install.NVS_BYTES, b"\xff")
        self.assertEqual({"ssid": "a network with a long name, 33+", "password": ""},
                         install.setup_values(copy, ("ssid", "password")))

    def test_the_bench_build_stays_behind_the_normal_firmware(self):
        def rows_of(path):
            rows = [line.split(",") for line in path.read_text().splitlines() if not line.startswith("#")]
            return {row[0]: (int(row[3], 0), int(row[4], 0)) for row in rows}
        normal, bench = rows_of(ROOT / "partitions.csv"), rows_of(ROOT / "bench/partitions.csv")
        self.assertLessEqual(max(start + size for start, size in normal.values()), install.BENCH_START)
        self.assertGreaterEqual(min(start for start, _ in bench.values()), install.BENCH_START)
        self.assertEqual(install.BENCH_APP, bench["app0"][0])
        # The same room for scans and settings, or the times would not compare.
        for name in ("nvs", "outbox"):
            self.assertEqual(normal[name][1], bench[name][1])
        for start, size in bench.values():
            self.assertFalse(start < install.KEPT_TABLE + install.TABLE_BYTES and install.KEPT_TABLE < start + size)


def partition_table(*parts):
    entries = b"".join(b"\xaa\x50" + (b"\x00\x10" if name.startswith(b"app") else b"\x01\x02") +
                       struct.pack("<II", start, size) + name.ljust(20, b"\0")
                       for name, start, size in parts)
    return (entries + b"\xeb\xeb" + b"\xff" * 14 + hashlib.md5(entries).digest()).ljust(install.TABLE_BYTES, b"\xff")


class FakeFlash:
    def __init__(self, content):
        self.content = bytearray(content)
        # The connection breaks after this many bytes.
        self.breaks_after = None
        self.freed = False

    def read(self, start, count):
        return bytes(self.content[start:start + count])

    def write(self, parts):
        for start, data in parts.items():
            count = len(data) if self.breaks_after is None else min(len(data), self.breaks_after)
            self.content[start:start + count] = data[:count]
            if self.breaks_after is not None:
                self.breaks_after -= count
                if count < len(data):
                    raise ConnectionError

    def erase(self, start, count):
        self.content[start:start + count] = b"\xff" * count

    def free_battery_reading(self):
        self.freed = True


class InstallTest(Nvs):
    NORMAL = partition_table((b"nvs", 0x9000, 0x5000), (b"app0", 0x10000, 0x300000))
    BUILD = {"app": b"\xe9 the bench build", "table": partition_table((b"nvs", 0x700000, 0x5000),
                                                                      (b"app0", 0x800000, 0x300000))}

    def scanner(self, token="the token of this one", table=NORMAL):
        entries = self.entry(0, 1, "inv_setup", b"\2") + self.string(2, "token", token)
        states = (1 << 252) - 1
        for index in range(len(entries) // 32):
            states &= ~(1 << 2 * index)
        flash = bytearray(b"\xff" * install.FLASH_BYTES)
        flash[install.TABLE:install.TABLE + install.TABLE_BYTES] = table
        page = b"\0" * 32 + states.to_bytes(32, "little") + entries
        flash[install.NVS:install.NVS + len(page)] = page
        return bytes(flash)

    def test_the_scanner_is_as_it_was_after_install_update_and_restore(self):
        copy = self.scanner()
        flash = FakeFlash(copy)
        install.install(flash, copy, self.BUILD)
        self.assertEqual(self.BUILD["table"], flash.read(install.TABLE, install.TABLE_BYTES))
        self.assertEqual(copy[install.TABLE_BYTES + install.TABLE:install.BENCH_START],
                         flash.read(install.TABLE_BYTES + install.TABLE, install.BENCH_START - 0x9000))
        install.update(flash, None, self.BUILD)
        install.restore(flash, None)
        self.assertEqual(copy, bytes(flash.content))
        self.assertTrue(flash.freed)

    def test_a_wrong_copy_writes_nothing(self):
        older = partition_table((b"nvs", 0x9000, 0x5000), (b"app0", 0x10000, 0x190000))
        wrong = {"an empty file": b"\xff" * install.FLASH_BYTES, "a short file": self.scanner()[:-1],
                 "another scanner": self.scanner("the token of another one"),
                 "no table": self.scanner(table=b"\xff" * install.TABLE_BYTES)}
        for name, copy in wrong.items():
            for table in (self.NORMAL, self.BUILD["table"], older, b"\0" * install.TABLE_BYTES):
                for action in (lambda flash: install.install(flash, copy, self.BUILD),
                               lambda flash: install.update(flash, copy, self.BUILD),
                               lambda flash: install.restore(flash, copy)):
                    before = self.scanner(table=table)
                    flash = FakeFlash(before)
                    with self.subTest(name):
                        try:
                            action(flash)
                        except SystemExit:
                            pass
                        self.assertEqual(before[:install.BENCH_START], bytes(flash.content[:install.BENCH_START]))

    def test_a_lost_connection_can_be_repaired(self):
        copy = self.scanner()
        everything = install.BENCH_DATA_BYTES + 2 * install.TABLE_BYTES + len(self.BUILD["app"])
        for broken in (0, 1, install.BENCH_DATA_BYTES + 5, everything - install.TABLE_BYTES + 7, everything - 1):
            flash = FakeFlash(copy)
            flash.breaks_after = broken
            with self.assertRaises(ConnectionError):
                install.install(flash, copy, self.BUILD)
            flash.breaks_after = None
            install.restore(flash, None)
            self.assertEqual(copy, bytes(flash.content))

    def test_the_version_comes_from_the_slot_that_starts(self):
        older = partition_table((b"nvs", 0x9000, 0x5000), (b"app0", 0x10000, 0x190000), (b"app1", 0x1A0000, 0x190000))
        flash = FakeFlash(self.scanner(table=older))
        for start, version in ((0x10000, b"0.2.8"), (0x1A0000, b"0.2.9")):
            text = b"\xe9 code IVFWID1;version=" + version + b";product=x"
            flash.content[start:start + len(text)] = text
        for numbers, wanted in (((0xFFFFFFFF, 0xFFFFFFFF), "0.2.8"), ((1, 2), "0.2.9"), ((3, 2), "0.2.8")):
            for index, number in enumerate(numbers):
                at = cable_round.OTADATA + index * 0x1000
                flash.content[at:at + 4] = struct.pack("<I", number)
            self.assertEqual(wanted, cable_round.normal_version(flash))


class FakeScanner(scanner.Scanner):
    """Answers hello with these uptimes, one after the other. None is silence."""

    def __init__(self, uptimes, starts):
        self.uptimes = list(uptimes)
        self.log = [(0, "Inventatory Scanner R1 booting")] * starts

    def hello(self):
        uptime = self.uptimes.pop(0) if len(self.uptimes) > 1 else self.uptimes[0]
        if uptime is None:
            raise scanner.ScannerError("no answer")
        return {"uptime": str(uptime)}


class HealthTest(unittest.TestCase):
    def test_a_scanner_that_gets_through_its_start_is_healthy(self):
        FakeScanner([None, 300, 900, 8100], 1).check_health(5)

    def test_one_that_answers_in_the_middle_of_every_start_is_not(self):
        with self.assertRaisesRegex(scanner.ScannerError, "again and again, 3 times"):
            FakeScanner([None, 300, None, 200, 400, None], 3).check_health(1.5)

    def test_one_that_never_answers_is_not(self):
        with self.assertRaisesRegex(scanner.ScannerError, "said nothing"):
            FakeScanner([None], 0).check_health(0.5)


class RoundTest(unittest.TestCase):
    STEPS = [cable_round.Step(name, 1, []) for name in ("first", "second", "third")]

    def play(self, outcomes, healths):
        healths = iter(healths)

        def healthy(seconds):
            health = next(healths)
            if isinstance(health, str):
                return health
            if health is not True:
                raise health or scanner.ScannerError("the scanner starts again and again")
        played = cable_round.Round(Path("/nowhere"), lambda step, path: outcomes[step.name], healthy)
        with contextlib.redirect_stdout(io.StringIO()):
            played.play(self.STEPS)
        return [(result.name, result.outcome) for result in played.results]

    def test_it_goes_on_after_a_failed_test(self):
        outcomes = {"first": ("ok", ""), "second": ("FAILED", "a lost scan"), "third": ("ok", "")}
        self.assertEqual([("first", "ok"), ("second", "FAILED"), ("third", "ok")],
                         self.play(outcomes, [True, True, True]))

    def test_it_stops_when_the_scanner_hangs_at_every_start(self):
        outcomes = {name: ("ok", "") for name in ("first", "second", "third")}
        self.assertEqual([("first", "ok"), ("second", "FAILED"), ("third", "not run")],
                         self.play(outcomes, [True, False]))

    def test_a_crash_that_the_test_has_not_seen_fails_it(self):
        outcomes = {"first": ("ok", ""), "second": ("ok", ""), "third": ("ok", "")}
        self.assertEqual([("first", "ok"), ("second", "FAILED"), ("third", "ok")],
                         self.play(outcomes, [True, "crash", True]))

    def test_it_stops_when_the_cable_is_gone(self):
        outcomes = {name: ("ok", "") for name in ("first", "second", "third")}
        self.assertEqual([("first", "FAILED"), ("second", "not run"), ("third", "not run")],
                         self.play(outcomes, [OSError("no such device")]))

    def test_nothing_of_a_test_that_takes_too_long_stays_behind(self):
        with tempfile.TemporaryDirectory() as folder:
            hangs = Path(folder) / "hangs.py"
            hangs.write_text("import atexit, pathlib, subprocess, sys, time\n"
                             "child = subprocess.Popen(['sleep', '60'])\n"
                             "atexit.register(pathlib.Path(sys.argv[1]).write_text, str(child.pid))\n"
                             "time.sleep(60)\n")
            closed = Path(folder) / "closed"
            outcome, text = cable_round.run_step(cable_round.Step("hangs", 0.02, [hangs, closed]),
                                                 Path(folder) / "hangs.txt", [])
            self.assertEqual(("FAILED", "not done after 0.02 minutes"), (outcome, text))
            self.assertFalse(Path(f"/proc/{closed.read_text()}/cmdline").exists()
                             and Path(f"/proc/{closed.read_text()}/cmdline").read_bytes())

    def test_it_tries_twice_to_put_the_normal_firmware_back(self):
        tries = []

        def restore(flash, copy):
            tries.append(copy)
            raise subprocess.TimeoutExpired("openocd", 300) if len(tries) == 1 else SystemExit("no table")
        with unittest.mock.patch.object(cable_round.install, "restore", restore):
            result = cable_round.put_back(None, b"copy")
        self.assertEqual(([b"copy"] * 2, "FAILED"), (tries, result.outcome))
        self.assertIn("install.py restore", result.text)

    def test_the_last_line_of_a_test_is_its_result(self):
        with tempfile.TemporaryDirectory() as folder:
            step = cable_round.Step("help", 1, ["measure.py", "--help"])
            outcome, text = cable_round.run_step(step, Path(folder) / "help.txt", [])
            self.assertEqual("ok", outcome)
            self.assertEqual((Path(folder) / "help.txt").read_text().strip().splitlines()[-1], text)
            step = cable_round.Step("wrong", 1, ["measure.py", "--no-such-option"])
            self.assertEqual("FAILED", cable_round.run_step(step, Path(folder) / "wrong.txt", [])[0])

    def test_every_step_is_a_script_that_knows_its_options(self):
        for length, more in (("quick", []), ("full", [cable_round.pairing(ROOT)])):
            for step in cable_round.steps(length) + more:
                script, *more = map(str, step.command)
                with self.subTest(step.name):
                    # Without a token each script stops at its options, and names nothing else it doesn't know.
                    done = subprocess.run([sys.executable, ROOT / "tools/bench" / script, *more], capture_output=True, text=True)
                    self.assertIn("the following arguments are required: --token-file", done.stderr)


    def test_the_real_app_gets_only_the_tests_that_it_can_take_part_in(self):
        def names(length, only=None, checkout=None):
            return [step.name for step in cable_round.chosen_steps(length, only, checkout)]
        self.assertEqual(names("full")[-1], "updates")
        self.assertNotIn("updates", names("quick"))
        self.assertEqual(["starts", "queue", "speed", "quick-taps", "reset-while-storing", "stories"],
                         names("quick", checkout=ROOT))
        self.assertEqual("pairing", names("full", checkout=ROOT)[-1])
        self.assertEqual(["speed"], names("quick", ["speed"]))
        with self.assertRaises(SystemExit):
            names("quick", ["pairing"])


class RelayTest(unittest.TestCase):
    def test_a_message_that_comes_in_pieces_stays_whole(self):
        head, body = b"POST /x HTTP/1.1\r\nContent-Length: 5\r\n\r\n", b"12345"
        for cut in range(1, len(head + body)):
            sender, receiver = socket.socketpair()
            with sender, receiver:
                sender.sendall((head + body)[:cut])
                threading.Timer(0.001, sender.sendall, [(head + body)[cut:]]).start()
                self.assertEqual((head, body), inventatory.Inventatory._message(receiver))

    def test_a_message_that_breaks_off_is_none(self):
        sender, receiver = socket.socketpair()
        with receiver:
            sender.sendall(b"HTTP/1.1 200 OK\r\nContent-Length: 5\r\n\r\n123")
            sender.close()
            self.assertIsNone(inventatory.Inventatory._message(receiver))


class LimitsTest(unittest.TestCase):
    GOOD = {"label to screen, ms": {"n": 10, "worst": 21, "lost": 0}, "bag to screen, ms": {"n": 10, "worst": 16, "lost": 0},
            "A to amount on screen, ms": {"n": 5, "worst": 195}}

    def test_a_lost_label_and_a_slow_screen_fail(self):
        self.assertEqual([], measure.too_slow(self.GOOD))
        self.assertEqual(1, len(measure.too_slow({**self.GOOD, "bag to screen, ms": {"n": 9, "worst": 16, "lost": 1}})))
        self.assertEqual(1, len(measure.too_slow({**self.GOOD, "label to screen, ms": {"n": 10, "worst": 101, "lost": 0}})))


if __name__ == "__main__":
    unittest.main()
