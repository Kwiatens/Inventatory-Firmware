// SPDX-FileCopyrightText: 2026 Paweł Kwiatkowski
// SPDX-License-Identifier: GPL-3.0-only

#include "U8g2lib.h"

#include <algorithm>
#include <cstdarg>
#include <cstring>

#include "host_board.h"
#include "host_tasks.h"

// Each font is told apart by its number, which is also its row in kLetterWidths.
extern const uint8_t u8g2_font_helvR08_tf[1] = {0};
extern const uint8_t u8g2_font_helvB08_tf[1] = {1};
extern const uint8_t u8g2_font_profont15_tf[1] = {2};
extern const uint8_t u8g2_font_helvB10_tr[1] = {3};
extern const uint8_t u8g2_font_helvB14_tn[1] = {4};

namespace {

constexpr int kDisplayWidth = 128;

struct LetterWidth {
  int step;
  int start;
  int columns;
};

#include "letter_widths.inc"

__attribute__((format(printf, 1, 2))) void command(const char* format, ...) {
  if (hostPanel().commands == nullptr) return;
  va_list args;
  va_start(args, format);
  std::vfprintf(hostPanel().commands, format, args);
  va_end(args);
}

std::string joined(std::string lines) {
  for (char& letter : lines) {
    if (letter == '\n') letter = '|';
  }
  return lines;
}

}  // namespace

HostPanel& hostPanel() {
  static HostPanel panel;
  return panel;
}

std::set<std::string>& hostCutTexts() {
  static std::set<std::string> texts;
  return texts;
}

void U8G2::setDrawColor(uint8_t color) { command("color %d\n", color); }
void U8G2::setFont(const uint8_t* font) { font_ = font[0]; }

int U8G2::getAscent() {
  static const int ascents[] = {8, 8, 10, 10, 13};
  return ascents[font_];
}

// The same sum as u8g2_string_width().
int U8G2::getStrWidth(const char* text) {
  const LetterWidth* first = nullptr;
  const LetterWidth* last = nullptr;
  int width = 0;
  int step = 0;
  for (; *text != '\0'; ++text) {
    const LetterWidth& letter = kLetterWidths[font_][static_cast<unsigned char>(*text)];
    step = letter.step;
    if (letter.columns < 0) continue;
    if (first == nullptr) first = &letter;
    last = &letter;
    width += step;
  }
  if (last == nullptr || last->columns == 0) return width;
  return width - step + last->columns + last->start + std::max(0, first->start);
}

int U8G2::drawStr(int x, int y, const char* text) {
  command("str %d %d %d %s\n", x, y, font_, text);
  drawn_.append(text).append("\n");
  const int width = getStrWidth(text);
  const std::size_t length = std::strlen(text);
  const bool endsInDots = length >= 3 && std::strcmp(text + length - 3, "...") == 0;
  if (endsInDots || x < 0 || x + width > kDisplayWidth) hostCutTexts().insert(text);
  return width;
}

void U8G2::drawBox(int x, int y, int width, int height) { command("box %d %d %d %d\n", x, y, width, height); }
void U8G2::drawRBox(int x, int y, int width, int height, int) { command("rbox %d %d %d %d\n", x, y, width, height); }
void U8G2::drawFrame(int x, int y, int width, int height) { command("frame %d %d %d %d\n", x, y, width, height); }

void U8G2::drawTriangle(int x0, int y0, int x1, int y1, int x2, int y2) {
  command("tri %d %d %d %d %d %d\n", x0, y0, x1, y1, x2, y2);
}

void U8G2::drawXBMP(int x, int y, int width, int height, const uint8_t* bits) {
  command("xbm %d %d %d %d", x, y, width, height);
  for (int index = 0; index < height * ((width + 7) / 8); ++index) command(" %d", bits[index]);
  command("\n");
}

void U8G2::clearBuffer() {
  command("clear\n");
  drawn_.clear();
}

void U8G2::sendBuffer() {
  command("send\n");
  auto& panel = hostPanel();
  ++panel.pictures;
  if (panel.text == drawn_ || hostBoard().held[u8g2.u8x8.pins[U8X8_PIN_CS]]) return;
  panel.text = drawn_;
  panel.history.push_back(drawn_);
  if (panel.trace) std::printf("[%lu ms] screen: %s\n", host_tasks::now(), joined(drawn_).c_str());
}
