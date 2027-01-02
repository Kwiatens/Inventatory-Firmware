// SPDX-FileCopyrightText: 2026 Paweł Kwiatkowski
// SPDX-License-Identifier: GPL-3.0-only

// Host stand-in for the LCD library. It records what is drawn: the text of every screen for the tests, and
// every drawing command for tools/dev-harness/lcd. Texts are as wide as on the display (letter_widths.inc).
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <set>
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
// Every text since the program started that was too long: it ends in "..." or runs over the edge.
std::set<std::string>& hostCutTexts();

// The few pieces of the C library that src/display/lcd.cpp uses to set the LCD up.
enum { U8X8_PIN_SPI_CLOCK, U8X8_PIN_SPI_DATA, U8X8_PIN_CS, U8X8_PIN_DC, U8X8_PIN_RESET, U8X8_PIN_CNT };
#define U8X8_MSG_BYTE_SEND 23
struct u8x8_t;
using HostLcdCallback = uint8_t (*)(u8x8_t*, uint8_t, uint8_t, void*);
struct u8x8_t {
  uint8_t pins[U8X8_PIN_CNT] = {};
  // Sends to the LCD: bytes, and what the wires for select and command or data do.
  HostLcdCallback send = nullptr;
};
struct u8g2_t {
  u8x8_t u8x8;
};
// The messages that U8g2 handled itself.
inline std::vector<uint8_t> hostLcdMessages;
inline uint8_t u8x8_byte_arduino_4wire_sw_spi(u8x8_t*, uint8_t message, uint8_t, void*) {
  hostLcdMessages.push_back(message);
  return 1;
}
inline uint8_t u8x8_gpio_and_delay_arduino(u8x8_t*, uint8_t, uint8_t, void*) { return 1; }
inline void u8g2_Setup_st7565_erc12864_alt_f(u8g2_t* lcd, const void*, HostLcdCallback send, HostLcdCallback) {
  lcd->u8x8.send = send;
}
inline void u8x8_SetPin_4Wire_SW_SPI(u8x8_t* lcd, uint8_t clock, uint8_t data, uint8_t cs, uint8_t dc, uint8_t reset) {
  const uint8_t pins[] = {clock, data, cs, dc, reset};
  for (int i = 0; i < U8X8_PIN_CNT; ++i) lcd->pins[i] = pins[i];
}

class U8G2 {
 public:
  u8x8_t* getU8x8() { return &u8g2.u8x8; }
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

 protected:
  u8g2_t u8g2;

 private:
  int font_ = 0;
  std::string drawn_;
};

// Versions up to 0.2.12 use it, and the update tests build those.
class U8G2_ST7565_ERC12864_ALT_F_4W_SW_SPI : public U8G2 {
 public:
  U8G2_ST7565_ERC12864_ALT_F_4W_SW_SPI(const void*, uint8_t clock, uint8_t data, uint8_t cs, uint8_t dc, uint8_t reset) {
    u8x8_SetPin_4Wire_SW_SPI(getU8x8(), clock, data, cs, dc, reset);
  }
};
