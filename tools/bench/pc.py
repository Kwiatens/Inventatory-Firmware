# SPDX-FileCopyrightText: 2026 Paweł Kwiatkowski
# SPDX-License-Identifier: GPL-3.0-only
"""A test PC for the bench build. It checks signatures and request numbers like Inventatory, books every scan once, and
can be slow, silent or gone. It never touches a real inventory."""

import atexit
import collections
import hmac
import json
import socket
import subprocess
import sys
import threading
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import sign_firmware as sf  # noqa: E402
from ota_serve import request_mac, response_mac  # noqa: E402

SYNC_PATH = "/api/v1/device/sync"
FIRMWARE_PATH = "/api/v1/device/firmware/"
SERVICE = "_inventatory-bench._tcp"
RESULTS_PER_ANSWER = 4
# The type of a scan of an Inventatory label. A supplier's bag has another one.
LABEL_SCAN = "inventory.adjust"


class Announced:
    """Something that the scanner can find in the network."""

    def __init__(self):
        self.port = None
        self._announcement = None

    def announce(self, name="Inventatory bench"):
        """Lets the scanner find it."""
        self._announcement = subprocess.Popen(
            ["avahi-publish-service", name, SERVICE, str(self.port)],
            stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        # Without this it goes on after a script that failed, and the next one sees two PCs.
        atexit.register(self._announcement.terminate)

    def hide(self):
        if self._announcement:
            self._announcement.terminate()
            self._announcement.wait()
            self._announcement = None


class Pc(Announced):
    def __init__(self, token, port=0):
        super().__init__()
        self.token = token
        self.lock = threading.Lock()
        self.names = {}
        # Event id: (type, code, value), in the order they were booked.
        self.booked = collections.OrderedDict()
        self.last_booked_at = 0.0
        self.results = collections.deque()
        self.last_counter = 0
        self.requests = []
        # Where the scanner is in the network.
        self.scanner_address = None
        # How many scans the scanner still had when it sent its last request.
        self.waiting = None
        self.problems = []
        # How it behaves. A test changes these while it runs.
        self.delay = 0.0
        self.lose_answers = False
        self.silent = False
        # A signed update to offer, how much of it the scanner has, and what it said about it.
        self.package = None
        self.sent_bytes = 0
        self.update_states = []

        self._listener = socket.create_server(("0.0.0.0", port))
        self.port = self._listener.getsockname()[1]
        self._open = True
        threading.Thread(target=self._serve, daemon=True).start()

    def close(self):
        self._open = False
        self.hide()
        self._listener.close()

    def stock(self):
        with self.lock:
            totals = collections.Counter()
            for _, code, value in self.booked.values():
                totals[code] += value
            return dict(totals)

    def _serve(self):
        while self._open:
            try:
                connection, (self.scanner_address, _) = self._listener.accept()
            except OSError:
                return
            threading.Thread(target=self._talk, args=(connection,), daemon=True).start()

    def _talk(self, connection):
        with connection:
            connection.settimeout(5)
            connection.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
            waiting = b""
            try:
                while True:
                    while b"\r\n\r\n" not in waiting:
                        data = connection.recv(4096)
                        if not data:
                            return
                        waiting += data
                    head, _, waiting = waiting.partition(b"\r\n\r\n")
                    first, *lines = head.decode("latin-1").split("\r\n")
                    headers = {name.lower(): value.strip() for name, _, value in (line.partition(":") for line in lines)}
                    length = int(headers["content-length"])
                    while len(waiting) < length:
                        data = connection.recv(4096)
                        if not data:
                            return
                        waiting += data
                    body, waiting = waiting[:length], waiting[length:]
                    answer = self.answer(first.split(" ")[1], headers, body)
                    if answer is None:
                        return
                    keep = headers.get("connection", "").lower() == "keep-alive"
                    connection.sendall(answer)
                    if not keep:
                        return
            except (OSError, KeyError, ValueError, IndexError) as error:
                if not isinstance(error, OSError):
                    self.problems.append(f"unreadable request: {error!r}")

    def answer(self, path, headers, body):
        """The raw answer, or None for silence."""
        arrived = time.monotonic()
        if self.silent:
            return None
        device = headers.get("x-inventatory-device", "")
        counter = int(headers.get("x-inventatory-counter", "0"))
        expected = request_mac(self.token, "POST", path, device, counter, body)
        if not hmac.compare_digest(expected, headers.get("x-inventatory-mac", "")):
            self.problems.append("wrong signature")
            return b"HTTP/1.1 401 Unauthorized\r\nContent-Length: 0\r\n\r\n"
        with self.lock:
            if counter <= self.last_counter:
                self.problems.append(f"request number {counter} after {self.last_counter}")
                status, reply = 409, {"success": False, "message": "refused"}
            elif path.startswith(FIRMWARE_PATH) and self.package:
                self.last_counter = counter
                status, reply = 200, self._firmware(path[len(FIRMWARE_PATH):], json.loads(body))
            elif path != SYNC_PATH:
                status, reply = 404, {"success": False, "message": "refused"}
            else:
                self.last_counter = counter
                status, reply = 200, self._sync(json.loads(body))
                self.requests.append((arrived, len(body), len(json.loads(body).get("events", []))))
        text = reply if isinstance(reply, bytes) else json.dumps(reply, separators=(",", ":")).encode()
        if self.delay:
            time.sleep(self.delay)
        if self.lose_answers:
            return None
        return (f"HTTP/1.1 {status} X\r\nX-Inventatory-Protocol: 1\r\nX-Inventatory-Counter: {counter}\r\n"
                f"X-Inventatory-Mac: {response_mac(self.token, counter, status, text)}\r\n"
                f"Content-Type: application/{'octet-stream' if isinstance(reply, bytes) else 'json'}\r\nContent-Length: {len(text)}\r\n\r\n").encode() + text

    def _firmware(self, what, request):
        if what == "offer":
            return {"available": True, "package": self.package[:sf.PREFIX_BYTES].hex()}
        if what == "chunk":
            image = self.package[sf.PREFIX_BYTES:]
            self.sent_bytes = request["offset"] + request["length"]
            return image[request["offset"]:self.sent_bytes]
        self.update_states.append((request["state"], request.get("error", "")))
        return {}

    def _sync(self, request):
        for acknowledged in request.get("resultAcks", []):
            self.results = collections.deque(r for r in self.results if r["resultId"] != acknowledged)
        self.waiting = request.get("queueDepth")
        accepted = []
        for event in request.get("events", []):
            scan = (event["type"], event["code"], event["value"])
            known = self.booked.get(event["eventId"])
            if known is not None and known != scan:
                self.problems.append(f"another scan under the id {event['eventId']}")
                break
            accepted.append(event["eventId"])
            if known is None:
                self.booked[event["eventId"]] = scan
                self.last_booked_at = time.monotonic()
                self.results.append({
                    "resultId": "result-" + event["eventId"], "eventId": event["eventId"], "status": "completed",
                    "itemName": self.names.get(event["code"], event["code"]), "requestedDelta": event["value"],
                    "appliedDelta": event["value"], "quantity": 10, "message": ""})
        reply = {"protocolVersion": 1, "requestId": request["requestId"], "acceptedEventIds": accepted,
                 "pendingCount": len(self.results), "pendingSeconds": 0, "firmwareOffer": self.package is not None,
                 "results": list(self.results)[:RESULTS_PER_ANSWER]}
        lookup = request.get("lookup")
        if lookup:
            name = self.names.get(lookup["code"])
            reply["lookupResult"] = {"lookupId": lookup["lookupId"], "status": "found" if name else "not_found"}
            if name:
                reply["lookupResult"]["itemName"] = name
        return reply


def add_pc_options(parser):
    parser.add_argument("--token-file", required=True, type=Path)
    parser.add_argument("--inventatory", type=Path, metavar="FOLDER",
                        help="use the real app and a test inventory. The folder holds inventatory and inventatory_sample")


def open_pc(options):
    """The test PC, or the real app behind the same controls."""
    token = options.token_file.read_text().strip()
    if options.inventatory is None:
        return Pc(token)
    from inventatory import Inventatory
    return Inventatory(token, options.inventatory)
