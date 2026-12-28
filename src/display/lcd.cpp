// Inventatory Scan R1
// The LCD in the U8g2 library, with a faster way to send a picture to it.
//
// SPDX-FileCopyrightText: 2026 Paweł Kwiatkowski
// SPDX-License-Identifier: GPL-3.0-only
#include "display/lcd.h"

#include "config/hardware.h"

#include <Arduino.h>
#include <soc/gpio_struct.h>

namespace inventatory_scan {

namespace {

// 250 ns at 240 MHz, so 2 million bits a second. The ST7565 allows 10 times that, but the LCD hangs on loose wires.
constexpr uint32_t kHalfBitCycles = 60;

static_assert(hardware::kLcdClockPin < 32 && hardware::kLcdDataPin < 32, "pins from 32 on have registers of their own");

inline void waitHalfBit() {
  const uint32_t started = ESP.getCycleCount();
  while (ESP.getCycleCount() - started < kHalfBitCycles) {
  }
}

// U8g2's own function waits 1 us twice for each bit, and one picture then blocks the main loop for 48 ms.
uint8_t sendToLcd(u8x8_t* lcd, uint8_t message, uint8_t count, void* bytes) {
  if (message != U8X8_MSG_BYTE_SEND) return u8x8_byte_arduino_4wire_sw_spi(lcd, message, count, bytes);
  sendLcdBytes(static_cast<const uint8_t*>(bytes), count, lcd->pins[U8X8_PIN_SPI_CLOCK], lcd->pins[U8X8_PIN_SPI_DATA]);
  return 1;
}

}  // namespace

Lcd::Lcd(uint8_t clockPin, uint8_t dataPin, uint8_t csPin, uint8_t dcPin, uint8_t resetPin) {
  u8g2_Setup_st7565_erc12864_alt_f(&u8g2, U8G2_R0, sendToLcd, u8x8_gpio_and_delay_arduino);
  u8x8_SetPin_4Wire_SW_SPI(getU8x8(), clockPin, dataPin, csPin, dcPin, resetPin);
}

void sendLcdBytes(const uint8_t* bytes, std::size_t count, uint8_t clockPin, uint8_t dataPin) {
  const uint32_t clock = 1UL << clockPin;
  const uint32_t data = 1UL << dataPin;
  for (std::size_t i = 0; i < count; ++i) {
    for (uint8_t bit = 0x80; bit != 0; bit >>= 1U) {
      GPIO.out_w1tc = clock;
      if ((bytes[i] & bit) != 0) {
        GPIO.out_w1ts = data;
      } else {
        GPIO.out_w1tc = data;
      }
      waitHalfBit();
      GPIO.out_w1ts = clock;
      waitHalfBit();
    }
  }
}

}  // namespace inventatory_scan
