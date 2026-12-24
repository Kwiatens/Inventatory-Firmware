#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 Paweł Kwiatkowski
# SPDX-License-Identifier: GPL-3.0-only
"""Fail when a firmware image does not fit the update slots of every scanner in use.

    python3 tools/check_firmware_size.py .pio/build/waveshare_esp32s3_nano_usb/firmware.bin
"""

import sys
from pathlib import Path

from sign_firmware import MAX_IMAGE_BYTES


def main():
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    size = Path(sys.argv[1]).stat().st_size
    print(f"Firmware image: {size:,} of {MAX_IMAGE_BYTES:,} bytes ({100 * size / MAX_IMAGE_BYTES:.1f}%)")
    if size > MAX_IMAGE_BYTES:
        sys.exit("Scanners with the first partition table cannot install this image.")


if __name__ == "__main__":
    main()
