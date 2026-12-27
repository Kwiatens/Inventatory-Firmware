// SPDX-FileCopyrightText: 2026 Paweł Kwiatkowski
// SPDX-License-Identifier: GPL-3.0-only

// Host stand-in for the LCD library. It records what is drawn: the text of every screen for the tests, and
// every drawing command for tools/dev-harness/lcd. Text widths are approximate (font_metrics.inc).
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

extern const uint8_t u8g2_font_helvR08_tf[];
extern const uint8_t u8g2_font_helvB08_tf[];
extern const uint8_t u8g2_font_profont15_tf[];
extern const uint8_t u8g2_font_helvB10_tr[];
extern const uint8_t u8g2_font_helvB14_tn[];

#define U8G2_R0 nullptr

struct HostPanel {
  // The strings on the screen now, one per line, and each different screen since clearHistory().
  std::string text;
  std::vector<std::string> history;
  bool powerSave = false;
  // How often the display got a picture, also the same one again.
  int pictures = 0;
  // Prints every new screen.
  bool trace = false;
  // Every drawing command goes here when set.
  std::FILE* commands = nullptr;

  void clearHistory() { history.assign(1, text); }
};
HostPanel& hostPanel();

class U8G2_ST7565_ERC12864_ALT_F_4W_SW_SPI {
 public:
  U8G2_ST7565_ERC12864_ALT_F_4W_SW_SPI(const void*, uint8_t, uint8_t, uint8_t csPin, uint8_t, uint8_t)
      : csPin_(csPin) {}
  void begin() { hostPanel().powerSave = false; }
  void setContrast(uint8_t) {}
  void setPowerSave(uint8_t on) { hostPanel().powerSave = on != 0; }
  void sendF(const char*, ...) {}
  void setFontMode(uint8_t) {}
  void setDrawColor(uint8_t color);
  void setFont(const uint8_t* font);
  int getAscent();
  int getStrWidth(const char* text);
  int drawStr(int x, int y, const char* text);
  void drawHLine(int x, int y, int width) { drawBox(x, y, width, 1); }
  void drawBox(int x, int y, int width, int height);
  void drawRBox(int x, int y, int width, int height, int radius);
  void drawFrame(int x, int y, int width, int height);
  void drawPixel(int x, int y) { drawBox(x, y, 1, 1); }
  void drawTriangle(int x0, int y0, int x1, int y1, int x2, int y2);
  void drawXBMP(int x, int y, int width, int height, const uint8_t* bits);
  void clearBuffer();
  void sendBuffer();

 private:
  int font_ = 0;
  std::string drawn_;
  int csPin_;
};
