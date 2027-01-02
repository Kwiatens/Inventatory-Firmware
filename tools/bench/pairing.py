#!/usr/bin/env python3
# Inventatory Scan R1
# Pairs a scanner with the bench build over real Bluetooth, with the code that Inventatory uses for it.
#
# SPDX-FileCopyrightText: 2026 Paweł Kwiatkowski
# SPDX-License-Identifier: GPL-3.0-only
"""Three scans wait through every pairing, and a wrong code comes first:

    pairing.py --token-file token --copy flash.bin --checkout ../Inventatory-Software --times 5

--checkout is the repository of Inventatory. The Wi-Fi comes from the scanner's flash copy. It does not run while
Bluetooth headphones are connected to this computer, because the pairing could cut them off.
"""

import argparse
import re
import secrets
import shutil
import subprocess
import sys
import tempfile
import time
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
from install import setup_values  # noqa: E402
from pc import Pc  # noqa: E402
from scanner import Scanner, ScannerError, use_platformio_python  # noqa: E402
from stories import Story  # noqa: E402


def compile_pairing(checkout, folder):
    program, source = folder / "pairing", checkout / "src"
    flags = subprocess.run(["pkg-config", "--cflags", "--libs", "gio-2.0"], check=True, capture_output=True, text=True).stdout
    subprocess.run(["g++", "-std=c++20", "-I", source, "-o", program, HERE / "pairing.cpp",
                    source / "platform/scanner/BleProvisioningServiceLinux.cpp", *flags.split(), "-pthread"], check=True)
    return program


def bluetooth(*command):
    try:
        return subprocess.run(["bluetoothctl", *command], capture_output=True, text=True, timeout=10).stdout
    except subprocess.TimeoutExpired:
        sys.exit("Bluetooth is off on this computer.")


def headphones_connected():
    return any("Icon: audio" in bluetooth("info", device.split()[1])
               for device in bluetooth("devices", "Connected").splitlines())


def check_computer():
    """Ends the script when this computer can't pair now."""
    for program in ("bluetoothctl", "g++", "pkg-config"):
        if shutil.which(program) is None:
            sys.exit(f"{program} is missing. Pairing over Bluetooth needs it.")
    if subprocess.run(["pkg-config", "--exists", "gio-2.0"]).returncode:
        sys.exit("The headers of GLib are missing (glib2-devel or libglib2.0-dev). Pairing over Bluetooth needs them.")
    if headphones_connected():
        sys.exit("Headphones are connected to this computer. Pairing could cut them off, so disconnect them first.")


class Pairing:
    def __init__(self, scanner, pc, program, setup):
        self.scanner = scanner
        self.pc = pc
        self.program = program
        self.setup = setup
        self.story = Story(scanner, pc, 5)

    def code_on_screen(self, limit=40):
        end = time.monotonic() + limit
        while time.monotonic() < end:
            text = self.scanner.text()
            found = re.search(r"(?<!\d)(\d{3}) ?(\d{3})(?!\d)", text)
            if found and "Pair" in text:
                return found[1] + found[2]
            time.sleep(0.2)
        raise ScannerError(f"no code on the screen: '{self.scanner.text()}'")

    def send(self, code, token):
        """Through stdin, so nothing private is in the command line."""
        lines = "\n".join((self.setup["ssid"], self.setup["password"], token, code)) + "\n"
        done = subprocess.run([self.program], input=lines, capture_output=True, text=True, timeout=150)
        if "found after" not in done.stdout:
            raise ScannerError("this computer's Bluetooth didn't find the scanner")
        self.said = done.stdout.splitlines()[-1]
        return done.returncode == 0

    def ask_for_a_code(self):
        self.story._go_ready()
        self.scanner.press("#", 2500)
        self.scanner.wait_for_text("Pair with new PC?", 5)
        self.scanner.press("A")
        time.sleep(3)
        self.scanner.wait_until_up(60)
        return self.code_on_screen()

    def once(self, token, wrong_code_first):
        self.pc.silent = True
        for _ in range(3):
            self.story.nothing()
        code = self.ask_for_a_code()
        if wrong_code_first:
            before = len(self.scanner.log)
            if self.send(f"{(int(code) + 1) % 1000000:06}", token):
                self.story.problems.append("it took a wrong code")
            refusals = [line for _, line in self.scanner.log[before:] if "BLE: pairing failed" in line]
            # The computer also says no when the connection breaks, and that would prove nothing.
            if not refusals:
                raise ScannerError("the scanner never saw the wrong code")
            print(f"wrong code: {refusals[0]}", flush=True)
            time.sleep(3)
            code = self.code_on_screen()
        if not self.send(code, token):
            seen = [line for _, line in self.scanner.log[-25:]]
            print("\n".join(seen), flush=True)
            raise ScannerError(f"the pairing failed. The computer says: {self.said}")
        # Like Inventatory, which makes a new key each time and starts to count the requests again.
        self.pc.token, self.pc.last_counter, self.pc.silent = token, 0, False
        self.scanner.wait_for_text("PC connected", 60)
        self.story._wait_until_sent()


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--token-file", required=True, type=Path)
    parser.add_argument("--copy", required=True, type=Path)
    parser.add_argument("--checkout", required=True, type=Path)
    parser.add_argument("--times", type=int, default=5)
    parser.add_argument("--port")
    options = parser.parse_args()
    check_computer()
    setup = setup_values(options.copy.read_bytes(), ("ssid", "password"))
    usual = options.token_file.read_text().strip()
    with tempfile.TemporaryDirectory() as folder:
        program = compile_pairing(options.checkout, Path(folder))
        pc = Pc(usual)
        pc.announce()
        scanner = Scanner(options.port)
        try:
            scanner.wait_until_up()
            pairing = Pairing(scanner, pc, program, setup)
            pairing.story._started()
            pairing.story._wait_until_sent()
            pairing.story.old = set(pc.booked)
            for turn in range(options.times):
                # The last one is the usual token again, for the tests that follow.
                pairing.once(usual if turn == options.times - 1 else secrets.token_hex(32), turn == 0)
                print(f"paired {turn + 1} times", flush=True)
            problems = pairing.story.check()
        finally:
            scanner.close()
            pc.close()
    if problems:
        sys.exit("\n".join(problems))
    print(f"{options.times} pairings over Bluetooth, {3 * options.times} waiting scans booked, a wrong code refused")


if __name__ == "__main__":
    use_platformio_python()
    main()
