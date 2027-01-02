# Inventatory Scan R1
# Lets the cable tests run with the real Inventatory and a test inventory instead of the test PC.
#
# SPDX-FileCopyrightText: 2026 Paweł Kwiatkowski
# SPDX-License-Identifier: GPL-3.0-only
"""The app runs in a terminal that nobody sees, with its own folders and its own keyring, so your inventory, your settings
and your keys are out of reach. The scanner talks to a relay in front of it, which can be slow, silent or lose answers like
the test PC. What was booked is read from the stock movements that the app wrote.

It needs gnome-keyring-daemon, secret-tool and dbus-run-session.
"""

import atexit
import collections
import contextlib
import fcntl
import hashlib
import json
import os
import pty
import shutil
import signal
import socket
import sqlite3
import struct
import subprocess
import tempfile
import termios
import threading
import time
from pathlib import Path

from pc import SYNC_PATH, Announced

DEVICE = "Inventatory-SCANNER-R1"
TOKEN_NAME = "inventatory-scanner-pairing-token"
# Every code that the tests scan is a part with this many pieces, so B can take some away.
CODES = range(1000, 3000)
PIECES = 10000
STARTED_WITHIN = 30.0

# setpriv ends the app together with the test, also when somebody kills the test.
# The keyring has to be open before the app asks for the token.
START = """
printf bench | gnome-keyring-daemon --unlock --components=secrets > /dev/null &&
printf %s "$BENCH_TOKEN" | secret-tool store --label=bench xdg:schema org.kwiatens.Inventatory key "$BENCH_KEY" &&
unset BENCH_TOKEN && exec setpriv --pdeathsig KILL "$BENCH_APP"
"""


def check_programs():
    for program in ("gnome-keyring-daemon", "secret-tool", "dbus-run-session"):
        if shutil.which(program) is None:
            raise SystemExit(f"{program} is missing. Inventatory keeps the scanner's token in a keyring.")


def free_port(address):
    with socket.socket() as probe:
        probe.bind((address, 0))
        return probe.getsockname()[1]


def lan_address():
    """The address that the app listens on, one that other devices in the network can reach."""
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as probe:
        probe.connect(("192.0.2.1", 9))  # sends nothing
        return probe.getsockname()[0]


class Inventatory(Announced):
    def __init__(self, token, programs):
        super().__init__()
        self.token = token
        self.programs = Path(programs)
        for program in ("inventatory", "inventatory_sample"):
            if not (self.programs / program).exists():
                raise SystemExit(f"There is no {program} in {self.programs}. Build both in the repository of the app.")
        check_programs()
        self.names = {}
        self.requests = []
        self.waiting = None
        self.problems = []
        self.delay = 0.0
        self.lose_answers = False
        self.silent = False
        self.scanner_address = None
        # The app writes down only the second.
        self.last_booked_at = None

        self._booked = collections.OrderedDict()
        self._folder = Path(tempfile.mkdtemp(prefix="inventatory-bench-"))
        self._database = self._folder / "data/inventory.db"
        self._app = None
        self._screen = None
        self._listener = socket.create_server(("0.0.0.0", 0))
        self.port = self._listener.getsockname()[1]
        self._open = True
        atexit.register(self.close)

    # The app.

    def announce(self, name="Inventatory bench"):
        if self._app is None:
            self._make_inventory()
            self._start_app()
            threading.Thread(target=self._serve, daemon=True).start()
        super().announce(name)

    def _make_inventory(self):
        # The sample program makes the folders and then starts the app next to it. Here that is a program that ends at once.
        with tempfile.TemporaryDirectory() as folder:
            shutil.copy(self.programs / "inventatory_sample", folder)
            (Path(folder) / "inventatory").symlink_to(shutil.which("true"))
            subprocess.run([Path(folder) / "inventatory_sample", self._folder], check=True)
        with contextlib.closing(sqlite3.connect(self._database)) as database, database:
            columns = [row[1] for row in database.execute("PRAGMA table_info(inventatory_items)")]
            sample = dict(zip(columns, database.execute("SELECT * FROM inventatory_items LIMIT 1").fetchone()))
            # Its codes are random and could be among the ones of the tests.
            database.execute("DELETE FROM inventatory_items")
            for code in map(str, CODES):
                part = {**sample, "id": f"bench-{code}", "machine_code": code, "quantity": PIECES,
                        "part_name": self.names.get(code, f"Code {code}"), "rack_id": "", "rack_slot": "",
                        "rack_assignment": "manual", "location": "Bench", "sku": "", "digikey_part_number": "",
                        "inventatory_id": f"BENCH-{code}", "vendor_manufacturer_part_number": ""}
                database.execute(f"INSERT INTO inventatory_items ({','.join(columns)}) VALUES ({','.join('?' * len(columns))})",
                                 [part[column] for column in columns])
        (self._folder / "data/inventatory_scanner.conf").write_text(
            f"device_id={DEVICE}\nfallback_host=\nfallback_port=0\nsetup_complete=true\n")
        self._address = (lan_address(), free_port(lan_address()))
        settings = self._folder / "config/Inventatory/settings.conf"
        settings.write_text("".join(
            f"device_service_port={self._address[1]}\n" if line.startswith("device_service_port=") else line
            for line in settings.read_text().splitlines(keepends=True)))

    def _start_app(self):
        folder = hashlib.sha256(str((self._folder / "data").resolve()).encode()).hexdigest()
        environment = {
            "PATH": os.environ["PATH"], "LANG": "C.UTF-8", "TERM": "xterm-256color", "COLORTERM": "truecolor",
            "HOME": str(self._folder), "XDG_CONFIG_HOME": str(self._folder / "config"),
            "XDG_DATA_HOME": str(self._folder / "share"), "XDG_CACHE_HOME": str(self._folder / "cache"),
            "XDG_RUNTIME_DIR": str(self._folder / "run"),
            # Without it the app would announce itself to every scanner in the network.
            "DBUS_SYSTEM_BUS_ADDRESS": "unix:path=/dev/null",
            "BENCH_TOKEN": self.token, "BENCH_KEY": f"Inventatory/{TOKEN_NAME}@{folder}",
            "BENCH_APP": str(self.programs / "inventatory")}
        outside, inside = pty.openpty()
        fcntl.ioctl(inside, termios.TIOCSWINSZ, struct.pack("HHHH", 40, 120, 0, 0))
        self._app = subprocess.Popen(["setpriv", "--pdeathsig", "KILL", "dbus-run-session", "--", "sh", "-c", START], stdin=inside, stdout=inside,
                                     stderr=inside, env=environment, start_new_session=True)
        os.close(inside)
        self._screen = bytearray()
        threading.Thread(target=self._read_screen, args=(outside, self._screen), daemon=True).start()
        end = time.monotonic() + STARTED_WITHIN
        while time.monotonic() < end:
            with contextlib.suppress(OSError):
                socket.create_connection(self._address, 1).close()
                return
            if self._app.poll() is not None:
                break
            time.sleep(0.1)
        raise SystemExit(f"Inventatory didn't start: {bytes(self._screen[-400:])!r}")

    @staticmethod
    def _read_screen(terminal, screen):
        """A full terminal would stop the app."""
        with contextlib.suppress(OSError):
            while data := os.read(terminal, 65536):
                screen += data
                del screen[:-4000]
        os.close(terminal)

    def restart(self):
        """The app dies in the middle of whatever it does and starts again."""
        self._stop_app()
        self._start_app()

    def _stop_app(self):
        with contextlib.suppress(ProcessLookupError):
            os.killpg(self._app.pid, signal.SIGKILL)
        self._app.wait()

    def close(self):
        if not self._open:
            return
        self._open = False
        self.hide()
        self._listener.close()
        if self._app is not None:
            self._stop_app()
        shutil.rmtree(self._folder, ignore_errors=True)

    # What it booked.

    def _read(self, query):
        with contextlib.closing(sqlite3.connect(f"file:{self._database}?mode=ro", uri=True, timeout=10)) as database:
            return database.execute(query).fetchall()

    @property
    def booked(self):
        """Movement: (type, code, pieces), in the order they were booked."""
        rows = self._read("SELECT m.movement_id, e.event_type, substr(m.item_id, 7), m.delta FROM inventatory_stock_movements m "
                          "LEFT JOIN inventatory_device_events e ON e.event_id = m.reference "
                          "WHERE m.item_id LIKE 'bench-%' ORDER BY m.rowid")
        self._booked = collections.OrderedDict((movement, (kind, code, pieces)) for movement, kind, code, pieces in rows)
        return self._booked

    @property
    def results(self):
        """Also of scans that it has accepted and not booked yet."""
        return self._read("SELECT event_id FROM inventatory_device_events WHERE state = 'received' OR "
                          "(state = 'completed' AND result_acknowledged = 0 AND result_status <> 'discarded')")

    def stock(self):
        """Changed parts and by how much, from the counts that the user would see."""
        return {code: pieces - PIECES for code, pieces in
                self._read("SELECT machine_code, quantity FROM inventatory_items WHERE id LIKE 'bench-%'") if pieces != PIECES}

    # The relay.

    def _serve(self):
        while self._open:
            try:
                connection, (self.scanner_address, _) = self._listener.accept()
            except OSError:
                return
            threading.Thread(target=self._relay, args=(connection,), daemon=True).start()

    def _relay(self, scanner):
        with scanner, contextlib.suppress(OSError):
            scanner.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
            scanner.settimeout(5)
            while message := self._message(scanner):
                if self.silent:
                    return
                head, body = message
                self._note(head, body)
                with socket.create_connection(self._address, 5) as app:
                    app.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
                    app.sendall(head + body)
                    answer = self._message(app)
                if answer is None or self.lose_answers:
                    return
                if not answer[0].startswith(b"HTTP/1.1 200 "):
                    self.problems.append(f"Inventatory answered {answer[0].splitlines()[0].decode('latin-1')}")
                time.sleep(self.delay)
                scanner.sendall(b"".join(answer))

    def _note(self, head, body):
        with contextlib.suppress(ValueError):
            if SYNC_PATH.encode() in head.split(b"\r\n", 1)[0]:
                request = json.loads(body)
                self.waiting = request.get("queueDepth")
                self.requests.append((time.monotonic(), len(body), len(request.get("events", []))))

    @staticmethod
    def _message(connection):
        """(head, body) of the next request or answer, or None at the end."""
        data = b""
        while b"\r\n\r\n" not in data:
            more = connection.recv(4096)
            if not more:
                return None
            data += more
        head, _, body = data.partition(b"\r\n\r\n")
        lengths = [line.split(b":")[1] for line in head.split(b"\r\n") if line.lower().startswith(b"content-length:")]
        missing = (int(lengths[0]) if lengths else 0) - len(body)
        while missing > 0:
            more = connection.recv(min(missing, 65536))
            if not more:
                return None
            body += more
            missing -= len(more)
        return head + b"\r\n\r\n", body
