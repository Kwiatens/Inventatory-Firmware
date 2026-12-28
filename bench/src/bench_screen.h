// Inventatory Scan R1
// Keeps a copy of what is on the display, as text and as a picture.
//
// SPDX-FileCopyrightText: 2026 Paweł Kwiatkowski
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <cstddef>
#include <cstdint>

namespace bench {

constexpr std::size_t kScreenTextBytes = 400;
constexpr std::size_t kPictureBytes = 1024;

// Every text on the display in the order it was drawn, with '|' between them.
void copyScreenText(char (&text)[kScreenTextBytes]);
// As the display gets it: eight pages of 128 columns, the lowest bit on top.
void copyPicture(uint8_t (&picture)[kPictureBytes]);

}  // namespace bench
