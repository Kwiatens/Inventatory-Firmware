#!/usr/bin/env python3
# Inventatory Scan R1
# Writes the letter widths of the display's fonts for the host tests, so they see where a text is cut.
#
# SPDX-FileCopyrightText: 2026 Paweł Kwiatkowski
# SPDX-License-Identifier: GPL-3.0-only
"""The widths come from U8g2 itself, so build the firmware once before:

    make_letter_widths.py            writes host-tests/shim/letter_widths.inc
    make_letter_widths.py --check    fails when a font or the library has changed since
"""

import argparse
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
WIDTHS = ROOT / "host-tests/shim/letter_widths.inc"
# The order of the fonts in host-tests/shim/U8g2lib.cpp.
FONTS = ("u8g2_font_helvR08_tf", "u8g2_font_helvB08_tf", "u8g2_font_profont15_tf", "u8g2_font_helvB10_tr",
         "u8g2_font_helvB14_tn")

PROGRAM = """
#include <stdio.h>
#include "u8g2.h"
static uint8_t nothing(u8x8_t* lcd, uint8_t message, uint8_t argument, void* data) { return 1; }
int main(void) {
  const uint8_t* fonts[] = {%s};
  u8g2_t lcd;
  u8g2_Setup_st7565_erc12864_alt_f(&lcd, U8G2_R0, nothing, nothing);
  for (int font = 0; font < %d; ++font) {
    u8g2_SetFont(&lcd, fonts[font]);
    printf("  {\\n");
    for (int letter = 0; letter < 256; ++letter) {
      if (!u8g2_IsGlyph(&lcd, letter)) {
        printf("    {0, 0, -1},\\n");
        continue;
      }
      const int step = u8g2_GetGlyphWidth(&lcd, letter);
      printf("    {%%d, %%d, %%d},\\n", step, lcd.glyph_x_offset, lcd.font_decode.glyph_width);
    }
    printf("  },\\n");
  }
  return 0;
}
"""


def widths():
    libraries = sorted(ROOT.glob(".pio/libdeps/*/U8g2/src/clib"))
    if not libraries:
        sys.exit("U8g2 isn't here yet. Build the firmware first: pio run")
    library = libraries[0]
    with tempfile.TemporaryDirectory() as folder:
        source, program = Path(folder) / "widths.c", Path(folder) / "widths"
        source.write_text(PROGRAM % (", ".join(FONTS), len(FONTS)))
        subprocess.run(["cc", "-w", "-O0", "-ffunction-sections", "-I", library, "-o", program, source,
                        *sorted(library.glob("*.c")), "-Wl,--gc-sections"], check=True)
        rows = subprocess.run([program], check=True, capture_output=True, text=True).stdout
    return ("// Written by tools/make_letter_widths.py. For each letter: the step to the next one, where its first column\n"
            "// starts, and how many columns it has. -1 columns: the font doesn't have it.\n"
            f"constexpr LetterWidth kLetterWidths[{len(FONTS)}][256] = {{\n{rows}}};\n")


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--check", action="store_true")
    options = parser.parse_args()
    found = widths()
    if not options.check:
        WIDTHS.write_text(found)
    elif WIDTHS.read_text() != found:
        sys.exit(f"{WIDTHS.relative_to(ROOT)} doesn't fit the display's fonts any more. Run tools/make_letter_widths.py.")


if __name__ == "__main__":
    main()
