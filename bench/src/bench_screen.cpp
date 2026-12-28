// Inventatory Scan R1
// Keeps a copy of what is on the display, as text and as a picture.
//
// SPDX-FileCopyrightText: 2026 Paweł Kwiatkowski
// SPDX-License-Identifier: GPL-3.0-only
#include "bench_screen.h"

#include "bench_meter.h"

#include <U8g2lib.h>
#include <esp_rom_crc.h>
#include <freertos/FreeRTOS.h>

#include <cstring>

namespace bench {

namespace {

portMUX_TYPE gLock = portMUX_INITIALIZER_UNLOCKED;
char gDrawing[kScreenTextBytes];
std::size_t gDrawn = 0;
char gShown[kScreenTextBytes];
uint8_t gPicture[kPictureBytes];

void addText(const char* text) {
  if (gDrawn > 0 && gDrawn + 1 < sizeof(gDrawing)) gDrawing[gDrawn++] = '|';
  while (*text != '\0' && gDrawn + 1 < sizeof(gDrawing)) gDrawing[gDrawn++] = *text++;
  gDrawing[gDrawn] = '\0';
}

}  // namespace

void copyScreenText(char (&text)[kScreenTextBytes]) {
  portENTER_CRITICAL(&gLock);
  std::memcpy(text, gShown, sizeof(gShown));
  portEXIT_CRITICAL(&gLock);
}

void copyPicture(uint8_t (&picture)[kPictureBytes]) {
  portENTER_CRITICAL(&gLock);
  std::memcpy(picture, gPicture, sizeof(gPicture));
  portEXIT_CRITICAL(&gLock);
}

}  // namespace bench

extern "C" {

void __real_u8g2_ClearBuffer(u8g2_t* display);
void __wrap_u8g2_ClearBuffer(u8g2_t* display) {
  bench::gDrawn = 0;
  bench::gDrawing[0] = '\0';
  __real_u8g2_ClearBuffer(display);
}

u8g2_uint_t __real_u8g2_DrawStr(u8g2_t* display, u8g2_uint_t x, u8g2_uint_t y, const char* text);
u8g2_uint_t __wrap_u8g2_DrawStr(u8g2_t* display, u8g2_uint_t x, u8g2_uint_t y, const char* text) {
  bench::addText(text);
  return __real_u8g2_DrawStr(display, x, y, text);
}

void __real_u8g2_SendBuffer(u8g2_t* display);
void __wrap_u8g2_SendBuffer(u8g2_t* display) {
  const uint32_t started = bench::nowUs();
  __real_u8g2_SendBuffer(display);
  const uint32_t took = bench::nowUs() - started;
  portENTER_CRITICAL(&bench::gLock);
  std::memcpy(bench::gShown, bench::gDrawing, sizeof(bench::gShown));
  std::memcpy(bench::gPicture, u8g2_GetBufferPtr(display), sizeof(bench::gPicture));
  portEXIT_CRITICAL(&bench::gLock);
  bench::note(bench::Probe::Frame, started, took,
              esp_rom_crc16_le(0, reinterpret_cast<const uint8_t*>(bench::gDrawing), bench::gDrawn));
}

}  // extern "C"
