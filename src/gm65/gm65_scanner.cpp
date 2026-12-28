// Inventatory Scan R1
// The GM65 scanner module: starts it, reads its labels and puts it to sleep.
//
// SPDX-FileCopyrightText: 2026 Paweł Kwiatkowski
// SPDX-License-Identifier: GPL-3.0-only
#include "gm65/gm65_scanner.h"

#include "config/config.h"
#include "log/device_log.h"

#include <cstddef>

namespace inventatory_scan {

namespace {

constexpr unsigned long kBaud = 9600;
constexpr std::size_t kRxBytes = 1024;
// A module that is still starting would miss the command to sleep.
constexpr unsigned long kReadyBeforeSleepMs = 3000;
constexpr unsigned long kSleepAnswerMs = 500;

}  // namespace

void Gm65Scanner::wake() {
  if (open_) return;
  serial_.setRxBufferSize(kRxBytes);
  serial_.begin(kBaud, SERIAL_8N1, GM65_RX_PIN, GM65_TX_PIN);
  open_ = true;
  wokenAt_ = millis();
  setup_.start(wokenAt_);
  frames_.reset();
}

void Gm65Scanner::service() {
  if (!open_ || setup_.done()) return;
  const bool wasFailing = setup_.failing();
  while (!setup_.letsLabelsThrough() && serial_.available() > 0) {
    lastSetupByte_ = static_cast<uint8_t>(serial_.read());
    lastSetupByteAt_ = millis();
    setup_.receive(lastSetupByte_, lastSetupByteAt_);
  }
  const bool answered = setup_.letsLabelsThrough();
  uint8_t command[Gm65Setup::kLongestCommand];
  const std::size_t length = setup_.next(millis(), command);
  if (length > 0) serial_.write(command, length);
  // It gave up waiting, and that can be in the middle of a label.
  const bool gaveUp = !answered && setup_.letsLabelsThrough();
  const bool labelOpen =
      millis() - lastSetupByteAt_ < kGm65FrameIdleTimeoutMs && !gm65IsFrameTerminator(lastSetupByte_);
  if (gaveUp && labelOpen) frames_.skipTail(millis());
  if (setup_.failing() && !wasFailing) deviceLog.println("GM65 does not answer or refuses a setting that it needs");
  if (setup_.done()) {
    deviceLog.printf("GM65 ready after %lu ms, %u settings corrected, %u missing\r\n", millis() - wokenAt_,
                     setup_.corrected(), setup_.missing());
  }
}

bool Gm65Scanner::failing() const {
  return setup_.failing();
}

bool Gm65Scanner::poll(String& code) {
  code.clear();
  if (!open_ || !setup_.letsLabelsThrough()) return false;
  while (serial_.available() > 0) {
    const int raw = serial_.read();
    if (raw < 0) {
      break;
    }
    // With a broken wire the module hears no command, but its labels still arrive.
    if (setup_.silent()) {
      setup_.receive(static_cast<uint8_t>(raw), millis());
      if (!setup_.silent()) {
        frames_.reset();
        return false;
      }
    }
    // A frame is reported only once its CR, LF or end-of-transmission terminator arrives.
    const auto event = frames_.feed(static_cast<uint8_t>(raw), millis());
    if (event == Gm65FrameAssembler::Event::Dropped) {
      // Log only that a frame was discarded; its contents are never logged.
      deviceLog.println("GM65 frame discarded: partial, corrupt or oversized");
    }
    if (event == Gm65FrameAssembler::Event::Frame) {
      // Log only the length and terminator; contents are never logged.
      const char* terminator = raw == '\r' ? "CR" : raw == '\n' ? "LF" : "EOT";
      deviceLog.printf("GM65 frame: %u bytes, ends with %s\r\n", static_cast<unsigned>(frames_.frameLength()), terminator);
      code.reserve(frames_.frameLength());
      for (std::size_t index = 0; index < frames_.frameLength(); ++index) code += frames_.frame()[index];
      return true;
    }
  }
  // A stalled partial frame is dropped even when no further bytes arrive.
  if (frames_.expire(millis()) == Gm65FrameAssembler::Event::Dropped) {
    deviceLog.println("GM65 frame discarded: partial, corrupt or oversized");
  }
  return false;
}

void Gm65Scanner::flushInput() {
  if (!setup_.letsLabelsThrough()) return;
  // The reader has to see these too. Otherwise the end of a label that is still coming could be another part.
  while (serial_.available() > 0) frames_.feed(static_cast<uint8_t>(serial_.read()), millis());
}

void Gm65Scanner::deepSleep() {
  // Closed since the last sleep. Any byte would wake it.
  if (!open_) return;
  const unsigned long askedAt = millis();
  while (!setup_.done() && !setup_.failing() && millis() - askedAt < kReadyBeforeSleepMs) {
    service();
    delay(1);
  }
  // The lamp would stay on during deep sleep. The next wake() turns it on again.
  if (!sendAndConfirm(kGm65LampZone, gm65SleepZoneValue(Gm65Setup::kReadingMode))) {
    deviceLog.println("GM65 lamps off not acknowledged");
  }
  if (!sendAndConfirm(kGm65FunctionZone, kGm65DeepSleep)) deviceLog.println("GM65 deep sleep not acknowledged");
  closePort();
}

bool Gm65Scanner::sendAndConfirm(uint8_t address, uint8_t value) {
  uint8_t command[kGm65ZoneCommandLength];
  gm65ZoneCommand(0x08, address, value, command);
  drainRx();
  serial_.write(command, sizeof(command));
  uint8_t reply[kGm65ZoneReplyLength];
  std::size_t length = 0;
  const unsigned long sentAt = millis();
  while (length < sizeof(reply) && millis() - sentAt < kSleepAnswerMs) {
    if (serial_.available() > 0) {
      reply[length++] = static_cast<uint8_t>(serial_.read());
    } else {
      delay(1);
    }
  }
  uint8_t result = 0xFF;
  return length == sizeof(reply) && gm65ZoneReadValue(reply, result) && result == 0x00;
}

void Gm65Scanner::drainRx() {
  while (serial_.available() > 0) serial_.read();
}

void Gm65Scanner::closePort() {
  // The last command may still be on its way.
  serial_.flush();
  serial_.end();
  // A closed port leaves the TX pin undriven, and a floating or low line wakes a sleeping module.
  // The UART idle level keeps it asleep.
  digitalWrite(GM65_TX_PIN, HIGH);
  pinMode(GM65_TX_PIN, OUTPUT);
  open_ = false;
  setup_ = Gm65Setup();
}

}  // namespace inventatory_scan
