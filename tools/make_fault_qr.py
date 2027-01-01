#!/usr/bin/env python3
# Inventatory Scan R1
# Writes src/display/fault_qr.h, the QR codes of the help pages that the scanner shows.
#
# SPDX-FileCopyrightText: 2027 Paweł Kwiatkowski
# SPDX-License-Identifier: GPL-3.0-only
#
# Needs the "qrcode" package: pip install qrcode
# The website answers these addresses for good, so they must never change once a scanner has shipped.

from pathlib import Path

import qrcode

# The faults that "# Fault info" explains, and then the failures that "# Help" explains.
CODES = (
    *("SCN-01", "STO-03", "SYN-01", "PWR-01"),
    *("SCN-02", "STO-01", "STO-02", "STO-04", "STO-05", "OTA-01", "OTA-02", "PRT-01", "PRT-02", "PRT-03"),
)
# In capitals the address fits the alphanumeric mode, and the code stays small enough for two pixels per module.
ADDRESS = "HTTPS://INVENTATORY.KWIATENS.COM/"
MODULES = 25
OUTPUT = Path(__file__).resolve().parent.parent / "src" / "display" / "fault_qr.h"

HEADER = """// Inventatory Scan R1
// The QR codes of the help pages for error codes. Written by tools/make_fault_qr.py.
//
// SPDX-FileCopyrightText: 2027 Paweł Kwiatkowski
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <cstdint>
#include <cstring>

namespace inventatory_scan {

constexpr int kFaultQrModules = %d;

// Bit n of a row is the dark module in column n.
struct FaultQr {
  const char* code;
  uint32_t rows[kFaultQrModules];
};

constexpr FaultQr kFaultQrs[] = {
"""

FOOTER = """};

// Null for a code that the scanner shows no QR code for.
inline const FaultQr* findFaultQr(const char* code) {
  for (const auto& qr : kFaultQrs) {
    if (std::strcmp(qr.code, code) == 0) return &qr;
  }
  return nullptr;
}

}  // namespace inventatory_scan
"""


def rows(code):
    qr = qrcode.QRCode(version=2, error_correction=qrcode.constants.ERROR_CORRECT_L, border=0)
    qr.add_data(ADDRESS + code)
    qr.make(fit=False)
    matrix = qr.get_matrix()
    if len(matrix) != MODULES:
        raise SystemExit(f"{code}: {len(matrix)} modules, the screen has room for {MODULES}")
    return [sum(1 << column for column, dark in enumerate(line) if dark) for line in matrix]


def main():
    text = HEADER % MODULES
    for code in CODES:
        values = [f"0x{value:07X}" for value in rows(code)]
        lines = [", ".join(values[start : start + 9]) for start in range(0, len(values), 9)]
        body = ",\n      ".join(lines)
        text += f'    {{"{code}",\n     {{{body}}}}},\n'
    OUTPUT.write_text(text + FOOTER, encoding="utf-8", newline="\n")


if __name__ == "__main__":
    main()
