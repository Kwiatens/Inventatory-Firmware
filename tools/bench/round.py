#!/usr/bin/env python3
# Inventatory Scan R1
# Runs all cable tests on a real scanner with one command and puts its normal firmware back.
#
# SPDX-FileCopyrightText: 2026 Paweł Kwiatkowski
# SPDX-License-Identifier: GPL-3.0-only
"""Connect the scanner by USB, close nothing and press nothing on it until the table is there:

    round.py quick      about 15 minutes, after a bigger change
    round.py full       about 3 hours, before a release
    round.py quick --inventatory ../Inventatory-Software

The last one runs with the real app from that checkout and a test inventory. Your own inventory is never used.

It builds the bench build from this folder, installs it next to the normal firmware, runs the tests against a test PC and
puts the normal firmware back, also after a failure or Ctrl+C. The pairing and the waiting scans stay on the scanner.
What each test printed is in the folder that it names at the end.
"""

import argparse
import contextlib
import ctypes
import datetime
import fcntl
import os
import re
import secrets
import shutil
import signal
import struct
import subprocess
import sys
import time
from collections import namedtuple
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
PLATFORMIO = Path.home() / ".platformio/penv/bin"
# The flash copy has the Wi-Fi password in it, so this folder is only for its owner.
HOME = Path.home() / ".local/share/inventatory-bench"

sys.path.insert(0, str(HERE))
import install  # noqa: E402
from scanner import BAD_RESETS, Scanner, find_port, use_platformio_python  # noqa: E402

# What doesn't depend on the PC, and the updates, which need a package that the app doesn't trust.
NOT_WITH_THE_APP = ("stuck-reading", "wrong-channel", "wifi", "standby", "two-pcs", "memory", "updates")

# name: for the table and the file. minutes: it gets stopped after that.
Step = namedtuple("Step", "name minutes command")
Result = namedtuple("Result", "name outcome seconds text")

OTADATA = 0xE000
STOPS = (signal.SIGINT, signal.SIGTERM, signal.SIGHUP)
LIBC = ctypes.CDLL(None)
# The version stands near the start of an image.
IMAGE_START_BYTES = 0x20000


def steps(length):
    full = length == "full"

    def check(name, times, minutes):
        return Step(name, minutes, ["checks.py", name, "--times", times])

    def stories(name, minutes, scans, *more):
        return Step(name, minutes, ["stories.py", "--scans", scans, *more])

    found = [
        check("stuck-reading", 20 if full else 2, 10),
        check("starts", 50 if full else 5, 40 if full else 8),
        check("wrong-channel", 40 if full else 3, 15),
        check("wifi", 5 if full else 2, 5),
        check("standby", 50 if full else 3, 30 if full else 5),
        check("two-pcs", 8 if full else 2, 5),
        Step("queue", 10, ["measure_queue.py", "--scans", 128]),
        Step("speed", 25 if full else 10, ["measure.py", "--times", 50 if full else 10]),
        check("quick-taps", 5 if full else 1, 15),
        stories("reset-while-storing", 20, 200 if full else 30, "--only", "reset-while-storing"),
    ]
    if full:
        found.append(check("memory", 1000, 30))
    found.append(stories("stories", 120 if full else 15, 1000 if full else 50))
    return found


def say(text):
    """The terminal can be closed in the middle. The round goes on to put the normal firmware back."""
    with contextlib.suppress(OSError):
        print(text, flush=True)


def pairing(checkout):
    return Step("pairing", 15, ["pairing.py", "--copy", HOME / "flash.bin", "--checkout", checkout, "--times", 5])


class Round:
    """Runs the steps one after the other. `healthy` fails when the scanner doesn't get through a start any more."""

    def __init__(self, folder, run, healthy):
        self.folder = folder
        self.run = run
        self.healthy = healthy
        self.results = []

    def play(self, found):
        for index, step in enumerate(found):
            say(f"{step.name} ...")
            began = time.monotonic()
            outcome, text = self.run(step, self.folder / f"{step.name}.txt")
            # Also after a good one. A scanner that restarts all the time can still answer now and then.
            try:
                crash = self.healthy(time.monotonic() - began)
                hangs = False
                if crash and outcome == "ok":
                    outcome, text = "FAILED", f"it says ok, but the scanner's last start came after a {crash}"
            except Exception as error:
                hangs = True
                outcome, text = "FAILED", str(error)
            self.results.append(Result(step.name, outcome, time.monotonic() - began, text))
            say(f"  {outcome}: {text}")
            if hangs:
                self.results += [Result(other.name, "not run", 0, "") for other in found[index + 1:]]
                return


@contextlib.contextmanager
def undisturbed():
    """A closed terminal sends its signal more than once, and the second one must not stop the cleaning up."""
    before = {number: signal.signal(number, signal.SIG_IGN) for number in STOPS}
    try:
        yield
    finally:
        for number, handler in before.items():
            signal.signal(number, handler)


def end(script):
    """Like Ctrl+C, so it can close the test PC and the real app. Only what doesn't listen gets killed."""
    # A script can need half a minute to close the port of a scanner that hangs.
    for number, seconds in ((signal.SIGINT, 45), (signal.SIGKILL, 5)):
        if script.poll() is not None:
            break
        os.killpg(script.pid, number)
        with contextlib.suppress(subprocess.TimeoutExpired):
            script.wait(seconds)
    with contextlib.suppress(ProcessLookupError):
        os.killpg(script.pid, signal.SIGKILL)


def end_with_the_round():
    """Or it would go on and hold the port after somebody has killed the round."""
    PR_SET_PDEATHSIG = 1
    LIBC.prctl(PR_SET_PDEATHSIG, signal.SIGINT)


def run_step(step, path, arguments):
    """What a script prints last says how it went."""
    environment = {**os.environ, "PYTHONUNBUFFERED": "1"}
    script, *more = map(str, step.command)
    with path.open("w") as output:
        # In a group of its own, so Ctrl+C reaches it only from here and everything that it has started ends with it.
        script = subprocess.Popen([sys.executable, HERE / script, *more, *arguments], stdout=output,
                                  stderr=subprocess.STDOUT, env=environment, start_new_session=True,
                                  preexec_fn=end_with_the_round)
        try:
            code = script.wait(step.minutes * 60)
        except subprocess.TimeoutExpired:
            return "FAILED", f"not done after {step.minutes} minutes"
        finally:
            with undisturbed():
                end(script)
    lines = [line for line in path.read_text(errors="replace").splitlines() if line.strip()]
    return ("ok" if code == 0 else "FAILED"), lines[-1] if lines else f"it ended with {code} and said nothing"


def table(results):
    wide = max(len(result.name) for result in results)
    return "\n".join(f"{result.name:{wide}}  {result.outcome:7}  {result.seconds / 60:5.1f} min  {result.text}".rstrip()
                     for result in results)


def normal_version(flash):
    """The version in the slot that the normal firmware starts from."""
    slots = install.app_slots(flash.read(install.TABLE, install.TABLE_BYTES))
    data = flash.read(OTADATA, 0x2000)
    # Each installed update writes the next number. The last one says which slot starts.
    numbers = [struct.unpack("<I", data[offset:offset + 4])[0] for offset in (0, 0x1000)]
    last = max((number for number in numbers if number != 0xFFFFFFFF), default=1)
    found = re.search(rb"IVFWID1;version=([0-9.]+);", flash.read(slots[(last - 1) % len(slots)], IMAGE_START_BYTES))
    return found[1].decode() if found else "an unknown version"


def copy_of(flash):
    """A full copy of the scanner with its present pairing, the one from the last time or a new one."""
    path = HOME / "flash.bin"
    install.pairing_of(flash)
    if path.exists():
        copy = path.read_bytes()
        try:
            install.check_copy(flash, copy)
            return copy
        except SystemExit:
            # Never deleted, because it may be the only copy of another scanner.
            path.rename(path.with_name(f"flash-{datetime.datetime.now():%Y%m%d-%H%M%S}.bin"))
    print("Copying the scanner's whole flash first, about 4 minutes ...", flush=True)
    copy = flash.read(0, install.FLASH_BYTES)
    path.touch(mode=0o600)
    path.write_bytes(copy)
    install.check_copy(flash, copy)
    return copy


def token_file():
    path = HOME / "token"
    if not path.exists():
        path.touch(mode=0o600)
        path.write_text(secrets.token_hex(32))
    return path


def build(tree=ROOT, **environment):
    subprocess.run([PLATFORMIO / "pio", "run", "-e", "bench", "-j", "4", "-s"], cwd=tree, check=True,
                   env={**os.environ, **environment})


def update_images(folder):
    """Two newer bench builds and the key they are signed with. Also builds the bench build that trusts the key."""
    key, tree = folder / "update.key", folder / "newer"
    os.environ["UPDATE_KEY_PASSPHRASE"] = secrets.token_hex(16)
    sign = [sys.executable, ROOT / "tools/sign_firmware.py"]
    passphrase = ["--passphrase-env", "UPDATE_KEY_PASSPHRASE"]
    subprocess.run([*sign, "keygen", "--out", key, *passphrase], check=True, stdout=subprocess.DEVNULL)
    shown = subprocess.run([*sign, "pubkey", "--key", key, *passphrase], check=True, capture_output=True, text=True).stdout
    public = re.search(r"\b04[0-9a-fA-F]{128}\b", shown)[0]
    trusted = {"PLATFORMIO_BUILD_FLAGS": f'-D INVENTATORY_OTA_KEY_0="\\"{public}\\""'}
    build(**trusted)
    for name in ("src", "include", "bench", "boards"):
        shutil.copytree(ROOT / name, tree / name)
    for name in ("platformio.ini", "partitions.csv"):
        shutil.copy(ROOT / name, tree)
    version = tree / "src/config/version.h"
    text, images = version.read_text(), []
    major, minor, patch = re.search(r'FIRMWARE_VERSION "(\d+)\.(\d+)\.(\d+)"', text).groups()
    for step in (1, 2):
        newer = f"{major}.{minor}.{int(patch) + step}"
        version.write_text(text.replace(f'"{major}.{minor}.{patch}"', f'"{newer}"'))
        build(tree, PLATFORMIO_LIBDEPS_DIR=str(ROOT / ".pio/libdeps"), **trusted)
        images += ["--image", shutil.copy(tree / ".pio/build/bench/firmware.bin", folder / f"{newer}.bin")]
    shutil.rmtree(tree)
    return Step("updates", 40, ["updates.py", "--key", key, *passphrase, *images])


def build_app(checkout):
    """In a folder of its own, so the checkout stays as it is."""
    from inventatory import check_programs
    check_programs()
    folder = HOME / "inventatory-build"
    # Without --fresh CMake refuses the folder when the last checkout was another one.
    for command in (["cmake", "--fresh", "-S", checkout, "-B", folder, "-DCMAKE_BUILD_TYPE=Release"],
                    ["cmake", "--build", folder, "-j", "4", "--target", "inventatory", "inventatory_sample"]):
        done = subprocess.run(command, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
        if done.returncode:
            sys.exit(f"{done.stdout[-3000:]}\nInventatory can't be built.")
    return folder


def healthy(seconds):
    """What the scanner's last start came after, if that was a crash in these last seconds. Fails when it doesn't get
    through a start."""
    scanner = Scanner()
    try:
        scanner.check_health()
        now = scanner.hello()
        return BAD_RESETS.get(int(now["reset"])) if int(now["uptime"]) < seconds * 1000 else None
    finally:
        scanner.close()


def normal_firmware_starts():
    """It has no test link, so its log has to say it: one start, and then its main loop has read the battery."""
    scanner = Scanner()
    try:
        scanner.reset()
        time.sleep(15)
        text = "\n".join(line for _, line in scanner.log)
    finally:
        scanner.close()
    return text.count("R1 booting") == 1 and "Gauge " in text


def put_back(flash, copy):
    """The normal firmware starts again. Returns what the table says about it."""
    for _ in range(2):
        try:
            install.restore(flash, copy)
            version = normal_version(flash)
            if normal_firmware_starts():
                return Result("normal firmware", "ok", 0, f"{version} is back and starts")
            problem = f"{version} is back, but it doesn't start"
        except (Exception, SystemExit) as error:
            problem = f"it isn't back. Unplug the battery and the cable, and run: python3 tools/bench/install.py restore. {error}"
    return Result("normal firmware", "FAILED", 0, problem)


def stop(*_):
    # From here on everything gets put back, and a second signal must not stop that.
    for number in STOPS:
        signal.signal(number, signal.SIG_IGN)
    raise KeyboardInterrupt


def chosen_steps(length, only, checkout):
    """The updates are only a name here, because their images have to be built first."""
    found = steps(length)
    if length == "full":
        found.append(Step("updates", 0, []))
    if checkout:
        found = [step for step in found if step.name not in NOT_WITH_THE_APP]
        if length == "full":
            found.append(pairing(checkout))
    names = [step.name for step in found]
    unknown = set(only or ()) - set(names)
    if unknown:
        sys.exit(f"There is no test {', '.join(sorted(unknown))}. There are: {', '.join(names)}")
    return [step for step in found if not only or step.name in only]


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("length", choices=("quick", "full"))
    parser.add_argument("--inventatory", type=Path, metavar="CHECKOUT", help="use the real app, built from there")
    parser.add_argument("--only", action="append", help="run only this test, can be repeated")
    options = parser.parse_args()
    chosen = chosen_steps(options.length, options.only, options.inventatory)
    if shutil.which("avahi-publish-service") is None:
        sys.exit("avahi-publish-service is missing. Without it the scanner can't find the PC.")
    if any(step.name == "pairing" for step in chosen):
        from pairing import check_computer
        check_computer()

    # A closed terminal must not leave the bench build on the scanner.
    for number in STOPS:
        signal.signal(number, stop)
    HOME.mkdir(mode=0o700, parents=True, exist_ok=True)
    lock = (HOME / "lock").open("w")
    try:
        fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
    except BlockingIOError:
        sys.exit("Another round is running.")
    flash = install.Flash(find_port())
    commit = subprocess.run(["git", "describe", "--always", "--dirty"], cwd=ROOT, capture_output=True,
                            text=True).stdout.strip()
    folder = HOME / "results" / f"{datetime.datetime.now():%Y-%m-%d-%H%M}-{options.length}-{commit}"
    folder.mkdir(parents=True)
    print(f"Building {commit} ...", flush=True)
    # They stay the last test, because they leave another version on the scanner.
    if chosen[-1].name == "updates":
        chosen[-1] = update_images(folder)
    else:
        build()
    more = ["--token-file", str(token_file())]
    app = build_app(options.inventatory) if options.inventatory else None
    if not install.is_normal(flash.read(install.TABLE, install.TABLE_BYTES)):
        print("A round was cut off, so the normal firmware comes back first ...", flush=True)
        kept = HOME / "flash.bin"
        install.restore(flash, kept.read_bytes() if kept.exists() else None)
    copy = copy_of(flash)

    began = time.monotonic()

    def run(step, path):
        with_app = ["--inventatory", str(app)] if app and step.name != "pairing" else []
        return run_step(step, path, [*more, *with_app])
    plan = Round(folder, run, healthy)
    try:
        install.install(flash, copy, install.bench_build())
        install.pair_with(copy, token_file().read_text().strip())
        plan.play(chosen)
    except (Exception, SystemExit) as error:
        plan.results.append(Result("the round", "FAILED", 0, str(error)))
    except KeyboardInterrupt:
        plan.results.append(Result("stopped", "FAILED", 0, "the rest was not run"))
    finally:
        for number in STOPS:
            signal.signal(number, signal.SIG_IGN)
        say("Putting the normal firmware back ...")
        plan.results.append(put_back(flash, copy))
        kind = options.length + (" with the real Inventatory" if app else "")
        text = f"{commit}, {kind}, {(time.monotonic() - began) / 60:.0f} minutes\n\n{table(plan.results)}\n"
        (folder / "table.txt").write_text(text)
        say(f"\n{text}\n{folder}")
    sys.exit(any(result.outcome != "ok" for result in plan.results))


if __name__ == "__main__":
    use_platformio_python()
    main()
