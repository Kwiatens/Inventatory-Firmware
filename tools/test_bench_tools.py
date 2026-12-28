#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 Paweł Kwiatkowski
# SPDX-License-Identifier: GPL-3.0-only
"""Tests for tools/bench, without a scanner. Run from the repository root:

    python3 -m unittest discover -s tools -p 'test_*.py'
"""

import json
import re
import struct
import sys
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools/bench"))
sys.path.insert(0, str(ROOT / "tools"))
import install  # noqa: E402
import pc  # noqa: E402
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


class CopyTest(unittest.TestCase):
    def entry(self, namespace, kind, key, data, text=b""):
        text = text.ljust(-(-len(text) // 32) * 32, b"\xff")
        head = bytes([namespace, kind, 1 + len(text) // 32, 0xFF]) + b"\0" * 4 + key.encode().ljust(16, b"\0")
        return head + data.ljust(8, b"\xff") + text

    def string(self, namespace, key, text):
        text = text.encode() + b"\0"
        return self.entry(namespace, 0x21, key, struct.pack("<H", len(text)), text)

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
        def areas(path):
            rows = [line.split(",") for line in path.read_text().splitlines() if not line.startswith("#")]
            return {row[0]: (int(row[3], 0), int(row[4], 0)) for row in rows}
        normal, bench = areas(ROOT / "partitions.csv"), areas(ROOT / "bench/partitions.csv")
        self.assertLessEqual(max(start + size for start, size in normal.values()), install.BENCH_START)
        self.assertGreaterEqual(min(start for start, _ in bench.values()), install.BENCH_START)
        self.assertEqual(install.BENCH_APP, bench["app0"][0])
        # The same room for scans and settings, or the times would not compare.
        for name in ("nvs", "outbox"):
            self.assertEqual(normal[name][1], bench[name][1])


if __name__ == "__main__":
    unittest.main()
