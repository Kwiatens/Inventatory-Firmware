// SPDX-FileCopyrightText: 2026 Paweł Kwiatkowski
// SPDX-License-Identifier: GPL-3.0-only

#include "U8g2lib.h"

#include <cstdarg>
#include <cstring>

#include "font_metrics.inc"
#include "host_board.h"
#include "host_tasks.h"

// Each font is told apart by its number, which is also its row in g_char_w.
extern const uint8_t u8g2_font_helvR08_tf[1] = {0};
extern const uint8_t u8g2_font_helvB08_tf[1] = {1};
extern const uint8_t u8g2_font_profont15_tf[1] = {2};
extern const uint8_t u8g2_font_helvB10_tr[1] = {3};
extern const uint8_t u8g2_font_helvB14_tn[1] = {4};

namespace {

constexpr int kDigitFont = 4;
constexpr int kDigitWidth = 10;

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

using Lcd = U8G2_ST7565_ERC12864_ALT_F_4W_SW_SPI;

void Lcd::setDrawColor(uint8_t color) { command("color %d\n", color); }
void Lcd::setFont(const uint8_t* font) { font_ = font[0]; }

int Lcd::getAscent() {
  static const int ascents[] = {8, 8, 10, 10, 13};
  return ascents[font_];
}

int Lcd::getStrWidth(const char* text) {
  if (font_ == kDigitFont) return kDigitWidth * static_cast<int>(std::strlen(text));
  double width = 0;
  for (; *text != '\0'; ++text) width += g_char_w[font_][static_cast<unsigned char>(*text) & 127];
  return static_cast<int>(width + 0.5);
}

int Lcd::drawStr(int x, int y, const char* text) {
  command("str %d %d %d %s\n", x, y, font_, text);
  drawn_.append(text).append("\n");
  return getStrWidth(text);
}

void Lcd::drawBox(int x, int y, int width, int height) { command("box %d %d %d %d\n", x, y, width, height); }
void Lcd::drawRBox(int x, int y, int width, int height, int) { command("rbox %d %d %d %d\n", x, y, width, height); }
void Lcd::drawFrame(int x, int y, int width, int height) { command("frame %d %d %d %d\n", x, y, width, height); }

void Lcd::drawTriangle(int x0, int y0, int x1, int y1, int x2, int y2) {
  command("tri %d %d %d %d %d %d\n", x0, y0, x1, y1, x2, y2);
}

void Lcd::drawXBMP(int x, int y, int width, int height, const uint8_t* bits) {
  command("xbm %d %d %d %d", x, y, width, height);
  for (int index = 0; index < height * ((width + 7) / 8); ++index) command(" %d", bits[index]);
  command("\n");
}

void Lcd::clearBuffer() {
  command("clear\n");
  drawn_.clear();
}

void Lcd::sendBuffer() {
  command("send\n");
  auto& panel = hostPanel();
  ++panel.pictures;
  if (panel.text == drawn_ || hostBoard().held[csPin_]) return;
  panel.text = drawn_;
  panel.history.push_back(drawn_);
  if (panel.trace) std::printf("[%lu ms] screen: %s\n", host_tasks::now(), joined(drawn_).c_str());
}
