#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 Paweł Kwiatkowski
# SPDX-License-Identifier: GPL-3.0-only
"""Updates a scanner over Wi-Fi and disturbs it on the way. The scans that wait must survive all of it:

    updates.py --token-file token --key test.key --image newer.bin --image newest.bin --rounds 5

The images are bench builds with other version numbers (firmware.bin). The scanner's own bench build and all of these
have to trust the key, see bench/README.md. The signed packages stay in memory, and sign_firmware.py makes none.
"""

import argparse
import random
import sys
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from pc import Pc  # noqa: E402
import sign_firmware as sf  # noqa: E402  (in tools/, which pc.py adds to the path)
from scanner import Scanner, ScannerError, use_platformio_python  # noqa: E402
from stories import Story  # noqa: E402

# A new version is confirmed after 30 s without a problem. A restart before that brings the old one back.
CONFIRMED_AFTER = 45


class Updates:
    def __init__(self, scanner, pc, seed):
        self.scanner = scanner
        self.pc = pc
        self.story = Story(scanner, pc, seed)
        self.random = random.Random(seed)
        self.problems = []

    def version(self):
        self.scanner.wait_until_up(40)
        return self.scanner.hello()["firmware"]

    def expect_version(self, wanted, when):
        found = self.version()
        print(f"  {when}: {found}", flush=True)
        if found != wanted:
            self.problems.append(f"{when}: version {found} instead of {wanted}")

    def start(self, package):
        """Leaves three scans waiting, then installs."""
        self.pc.package = None
        self.scanner.wait_for_text("PC connected", 60)
        self.pc.silent = True
        for _ in range(3):
            self.story.nothing()
        self.pc.package, self.pc.sent_bytes = package, 0
        self.pc.silent = False
        self.scanner.wait_for_text("PC connected", 60)
        for _ in range(5):
            self.scanner.press("*D", 2000)
            if "Install update?" in self.scanner.text():
                break
            time.sleep(1)
        self.scanner.wait_for_text("Install update?", 5)
        self.scanner.press("A")

    def wait_for_share(self, share):
        end = time.monotonic() + 120
        while self.pc.sent_bytes < share * (len(self.pc.package) - sf.PREFIX_BYTES):
            if time.monotonic() > end:
                raise ScannerError(f"the update stopped at {self.pc.sent_bytes} bytes: '{self.scanner.text()}'")
            time.sleep(0.01)

    def interrupted(self, package, old, how):
        share = self.random.uniform(0.02, 0.98)
        self.start(package)
        self.wait_for_share(share)
        if how == "reset":
            self.scanner.reset()
        else:
            self.scanner.ask("dropwifi")
            time.sleep(3)
        if how == "reset":
            self.expect_version(old, f"{how} at {share:.0%}")
        else:
            self.after_lost_wifi(package, old, share)

    def after_lost_wifi(self, package, old, share):
        """It joins again and goes on, or it stops and stays usable. Both are fine."""
        end = time.monotonic() + 120
        while time.monotonic() < end:
            state = self.pc.update_states[-1][0] if self.pc.update_states else ""
            if state in ("installed", "failed") or "Ready to scan" in self.scanner.text():
                break
            time.sleep(0.2)
        time.sleep(5)
        print(f"  lost Wi-Fi at {share:.0%}: {self.version()}, it said {self.pc.update_states[-1:]}", flush=True)
        self.scanner.press("C")

    def whole(self, package, wanted, old):
        self.start(package)
        begun = time.monotonic()
        self.wait_for_share(1)
        print(f"  downloaded in {time.monotonic() - begun:.0f} s")
        self.pc.package = None
        time.sleep(3)
        self.expect_version(wanted, "after the update")
        self.scanner.reset()
        time.sleep(0.5)
        self.expect_version(old, "after a reset in the first seconds")

    def confirmed(self, package, wanted, old):
        # After lost Wi-Fi it may have gone on by itself and be there already.
        if self.version() == old:
            self.start(package)
            self.wait_for_share(1)
            self.pc.package = None
            time.sleep(3)
        self.expect_version(wanted, "after the update")
        time.sleep(CONFIRMED_AFTER)
        self.scanner.reset()
        time.sleep(0.5)
        self.expect_version(wanted, f"after a reset {CONFIRMED_AFTER} s later")


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--token-file", required=True, type=Path)
    parser.add_argument("--key", required=True, type=Path, help="made with sign_firmware.py keygen, only for this")
    parser.add_argument("--passphrase-env", metavar="VAR", help="read the key's passphrase from this variable")
    parser.add_argument("--image", required=True, type=Path, action="append")
    parser.add_argument("--rounds", type=int, default=3, help="how often each update is interrupted")
    parser.add_argument("--port")
    parser.add_argument("--seed", type=int, default=int(time.time()))
    options = parser.parse_args()

    passin = f"env:{options.passphrase_env}" if options.passphrase_env else None
    pc = Pc(options.token_file.read_text().strip())
    pc.announce()
    scanner = Scanner(options.port)
    print(f"seed {options.seed}")
    updates = Updates(scanner, pc, options.seed)
    try:
        updates.story.play(0, ["nothing"])
        for path in options.image:
            image, old = path.read_bytes(), updates.version()
            new = sf.read_image_identity(image)
            package, _ = sf.build_package(options.key, image, new["product"], new["hardware"], new["version"],
                                          new["counter"], passin, bench=True)
            print(f"{old} to {new['version']}", flush=True)
            for _ in range(options.rounds):
                updates.interrupted(package, old, "reset")
            updates.whole(package, new["version"], old)
            updates.interrupted(package, old, "lost Wi-Fi")
            updates.confirmed(package, new["version"], old)
        pc.package = None
        problems = updates.problems + updates.story.check()
        print(f"{len(updates.story.stored)} scans waited through it, {len(pc.booked)} booked")
        if problems:
            sys.exit("\n".join(problems))
        print(f"{len(options.image)} updates with resets and lost Wi-Fi, {len(updates.story.stored)} waiting scans booked")
    finally:
        scanner.close()
        pc.close()


if __name__ == "__main__":
    use_platformio_python()
    main()
