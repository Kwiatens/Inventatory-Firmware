<!-- SPDX-FileCopyrightText: 2026 Paweł Kwiatkowski -->
<!-- SPDX-License-Identifier: GPL-3.0-only -->

# Development harness

`lcd/build.sh [out.png]` compiles the real `display_controller.cpp` and `display_renderer.cpp` against the
stand-ins of `host-tests/shim`, draws every screen from `lcd/driver.cpp` and writes a PNG contact sheet. The
letters in the picture come from another font, so they can look too wide or too narrow, but every position and every
cut text is as on the display. It needs Pillow.
Running it before and after a refactor and comparing `lcd/ops.txt` shows whether any drawing operation changed.

To compile all of the firmware on a machine without PlatformIO, run `make -C host-tests build`. It is not a
firmware build.
