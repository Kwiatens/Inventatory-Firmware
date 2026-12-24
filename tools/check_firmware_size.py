#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 Paweł Kwiatkowski
# SPDX-License-Identifier: GPL-3.0-only
"""Fail when a firmware image passes its size budget.

A Wi-Fi update cannot enlarge the update slots of a scanner in use (partitions.csv, 3 MiB each), so the
budget keeps a third of a slot free. Raise it on purpose, not to make a build pass.

    python3 tools/check_firmware_size.py .pio/build/waveshare_esp32s3_nano_usb/firmware.bin
"""

import sys
from pathlib import Path

BUDGET_BYTES = 2 * 1024 * 1024


def main():
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    size = Path(sys.argv[1]).stat().st_size
    print(f"Firmware image: {size:,} of {BUDGET_BYTES:,} bytes ({100 * size / BUDGET_BYTES:.1f}%)")
    if size > BUDGET_BYTES:
        sys.exit("The image is over its size budget.")


if __name__ == "__main__":
    main()
