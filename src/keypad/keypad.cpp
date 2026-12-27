// SPDX-FileCopyrightText: 2026 Paweł Kwiatkowski
// SPDX-License-Identifier: GPL-3.0-only

#include <Arduino.h>
#include <driver/rtc_io.h>
#include <esp_sleep.h>

#include "InventatoryScanUiPolicy.h"
#include "config/config.h"
#include "keypad.h"
#include "log/device_log.h"

namespace {

using inventatory_scan::kPowerOffCommitMs;
using inventatory_scan::kPowerOffWarnMs;

constexpr unsigned int kKeyHoldTimeMs = 1800U;

enum class HoldGesture {
  None,
  Power,
  Ota,
  ProvisioningReset,
};

HoldGesture holdGesture_ = HoldGesture::None;
bool dShortPressPending_ = false;
bool hashShortPressPending_ = false;
// '*' holds power the device off only after it has been seen released since boot.
bool starPowerArmed_ = false;
// Stages of the '*' power-off hold: warned at kPowerOffWarnMs, committed at kPowerOffCommitMs.
enum class PowerHold {
  Idle,
  Warned,
  Committed,
  Blocked,
};
PowerHold powerHold_ = PowerHold::Idle;

enum KeyState { IDLE, PRESSED, HOLD, RELEASED };

constexpr byte kRows = 4;
constexpr byte kColumns = 4;
constexpr byte kKeyCount = kRows * kColumns;
constexpr unsigned long kScanIntervalMs = 20UL;

constexpr char kKeyTable[kRows][kColumns] = {
    {'1', '2', '3', 'A'},
    {'4', '5', '6', 'B'},
    {'7', '8', '9', 'C'},
    {'*', '0', '#', 'D'}};

const byte kRowPins[kRows] = {KEYPAD_ROW_1_PIN, KEYPAD_ROW_2_PIN, KEYPAD_ROW_3_PIN, KEYPAD_ROW_4_PIN};
const byte kColumnPins[kColumns] = {KEYPAD_COLUMN_1_PIN, KEYPAD_COLUMN_2_PIN, KEYPAD_COLUMN_3_PIN,
                                    KEYPAD_COLUMN_4_PIN};

// '*' is row 4, column 1 of kKeyTable, the only key that can wake the chip from deep sleep.
constexpr int kStarRow = 3;
constexpr int kStarColumn = 0;
static_assert(kKeyTable[kStarRow][kStarColumn] == '*', "kStarRow and kStarColumn must address the * key");

// Where a key sits in MatrixKeypad::key.
constexpr byte keyIndex(char keyChar) {
  for (byte r = 0; r < kRows; ++r) {
    for (byte c = 0; c < kColumns; ++c) {
      if (kKeyTable[r][c] == keyChar) return r * kColumns + c;
    }
  }
  return kKeyCount;
}
constexpr byte kStar = keyIndex('*');
constexpr byte kHash = keyIndex('#');
constexpr byte kD = keyIndex('D');
static_assert(kStar < kKeyCount && kHash < kKeyCount && kD < kKeyCount, "*, # and D must be in kKeyTable");

// ESP32-S3 RTC GPIOs are 0-21; only these keep levels in deep sleep and can wake the chip.
constexpr bool isRtcGpio(int pin) {
  return pin >= 0 && pin <= 21;
}
static_assert(isRtcGpio(KEYPAD_ROW_1_PIN) && isRtcGpio(KEYPAD_ROW_2_PIN) && isRtcGpio(KEYPAD_ROW_3_PIN) &&
                  isRtcGpio(KEYPAD_ROW_4_PIN) && isRtcGpio(KEYPAD_COLUMN_1_PIN) &&
                  isRtcGpio(KEYPAD_COLUMN_2_PIN) && isRtcGpio(KEYPAD_COLUMN_3_PIN) &&
                  isRtcGpio(KEYPAD_COLUMN_4_PIN),
              "Every keypad line must be an RTC GPIO (0-21) so the * key can wake the chip from deep sleep");

struct Key {
  char kchar = 0;
  KeyState kstate = IDLE;
  bool stateChanged = false;
  bool lastClosed = false;      // contact state seen in the previous scan
  unsigned long pressedAt = 0;  // when this key entered PRESSED (each key times its own hold)
};

// Scanned 4x4 matrix. A key changes state only after two consecutive scans (20 ms apart) agree,
// which rejects contact bounce. Rows are pulled up; one column at a time is driven low.
class MatrixKeypad {
 public:
  MatrixKeypad() {
    for (byte r = 0; r < kRows; ++r) {
      for (byte c = 0; c < kColumns; ++c) key[r * kColumns + c].kchar = kKeyTable[r][c];
    }
  }

  // Scans at most every kScanIntervalMs. Returns true when any key changed state.
  bool getKeys() {
    const unsigned long now = millis();
    if (now - lastScanAt_ < kScanIntervalMs) return false;
    lastScanAt_ = now;

    bool closed[kKeyCount];
    scan(closed);

    bool activity = false;
    for (byte i = 0; i < kKeyCount; ++i) {
      Key& k = key[i];
      k.stateChanged = false;
      const bool stable = closed[i] == k.lastClosed;
      k.lastClosed = closed[i];
      switch (k.kstate) {
        case IDLE:
          if (closed[i] && stable) transition(k, PRESSED, now);
          break;
        case PRESSED:
          if (now - k.pressedAt > kKeyHoldTimeMs) {
            transition(k, HOLD, now);
          } else if (!closed[i] && stable) {
            transition(k, RELEASED, now);
          }
          break;
        case HOLD:
          if (!closed[i] && stable) transition(k, RELEASED, now);
          break;
        case RELEASED:
          transition(k, IDLE, now);
          break;
      }
      activity = activity || k.stateChanged;
    }
    return activity;
  }

  Key key[kKeyCount];

 private:
  static void transition(Key& k, KeyState next, unsigned long now) {
    k.kstate = next;
    k.stateChanged = true;
    if (next == PRESSED) k.pressedAt = now;
  }

  static void scan(bool (&closed)[kKeyCount]) {
    // Rows are re-initialised on every scan so the pins can be shared.
    for (byte r = 0; r < kRows; ++r) pinMode(kRowPins[r], INPUT_PULLUP);
    for (byte c = 0; c < kColumns; ++c) {
      pinMode(kColumnPins[c], OUTPUT);
      digitalWrite(kColumnPins[c], LOW);
      delayMicroseconds(5);  // let the row lines settle
      for (byte r = 0; r < kRows; ++r) closed[r * kColumns + c] = digitalRead(kRowPins[r]) == LOW;
      // High impedance ends the column pulse.
      digitalWrite(kColumnPins[c], HIGH);
      pinMode(kColumnPins[c], INPUT);
    }
  }

  unsigned long lastScanAt_ = 0;
};

bool isActiveState(KeyState state) {
  return state == PRESSED || state == HOLD;
}

// Deep sleep leaves RTC holds on the matrix pins; release them and return to normal GPIO.
void releaseMatrixRtcPins() {
  for (byte r = 0; r < kRows; ++r) {
    const auto pin = static_cast<gpio_num_t>(kRowPins[r]);
    rtc_gpio_hold_dis(pin);
    rtc_gpio_deinit(pin);
  }
  for (byte c = 0; c < kColumns; ++c) {
    const auto pin = static_cast<gpio_num_t>(kColumnPins[c]);
    rtc_gpio_hold_dis(pin);
    rtc_gpio_deinit(pin);
  }
}

MatrixKeypad keypad;

bool makeEvent(InventatoryKeyEvent& event, InventatoryKeyEventType type, char value) {
  event.type = type;
  event.value = value;
  return true;
}

// The '*' power-off hold, checked on every poll. A warning starts once '*' is held alone for
// kPowerOffWarnMs; the power-off commits at kPowerOffCommitMs. Releasing '*', or pressing D or #,
// cancels. A hold blocked by a combo waits for release. Only a '*' seen released since boot can warn.
bool powerHoldEvent(InventatoryKeyEvent& event) {
  const Key& star = keypad.key[kStar];
  const bool comboActive = isActiveState(keypad.key[kD].kstate) || isActiveState(keypad.key[kHash].kstate);
  const bool warned = powerHold_ == PowerHold::Warned;

  if (!isActiveState(star.kstate)) {
    powerHold_ = PowerHold::Idle;
    if (!warned) return false;
    return makeEvent(event, InventatoryKeyEventType::PowerOffCancel, '*');
  }
  // The commit is already running; the chip sleeps on the release, not here.
  if (powerHold_ == PowerHold::Committed) return false;
  if (comboActive) {
    powerHold_ = PowerHold::Blocked;
    if (!warned) return false;
    return makeEvent(event, InventatoryKeyEventType::PowerOffCancel, '*');
  }
  if (powerHold_ == PowerHold::Blocked) return false;

  const unsigned long heldMs = millis() - star.pressedAt;
  if (powerHold_ == PowerHold::Idle) {
    if (!starPowerArmed_ || heldMs < kPowerOffWarnMs) return false;
    powerHold_ = PowerHold::Warned;
    return makeEvent(event, InventatoryKeyEventType::PowerOffWarning, '*');
  }
  if (heldMs < kPowerOffCommitMs) return false;
  powerHold_ = PowerHold::Committed;
  return makeEvent(event, InventatoryKeyEventType::PowerOff, '*');
}

bool holdGestureReleased() {
  const bool dActive = isActiveState(keypad.key[kD].kstate);
  switch (holdGesture_) {
    case HoldGesture::Ota: return !dActive || !isActiveState(keypad.key[kStar].kstate);
    case HoldGesture::Power: return !dActive;
    case HoldGesture::ProvisioningReset: return !isActiveState(keypad.key[kHash].kstate);
    case HoldGesture::None: break;
  }
  return true;
}

// Digits, A, B and C count as soon as they are pressed. D and # wait, because they can become a hold.
bool pressEvent(InventatoryKeyEvent& event) {
  for (const Key& pressed : keypad.key) {
    if (!pressed.stateChanged || pressed.kstate != PRESSED) continue;
    const char key = pressed.kchar;
    if (key == 'D') dShortPressPending_ = true;
    if (key == '#') hashShortPressPending_ = true;
    if (key >= '0' && key <= '9') return makeEvent(event, InventatoryKeyEventType::Digit, key);
    if (key == 'A') return makeEvent(event, InventatoryKeyEventType::Add, key);
    if (key == 'B') return makeEvent(event, InventatoryKeyEventType::Subtract, key);
    if (key == 'C') return makeEvent(event, InventatoryKeyEventType::Cancel, key);
  }
  return false;
}

bool holdEvent(InventatoryKeyEvent& event) {
  const KeyState star = keypad.key[kStar].kstate;
  const KeyState hash = keypad.key[kHash].kstate;
  const KeyState d = keypad.key[kD].kstate;
  if (isActiveState(star) && isActiveState(d) && (star == HOLD || d == HOLD)) {
    dShortPressPending_ = false;
    holdGesture_ = HoldGesture::Ota;
    return makeEvent(event, InventatoryKeyEventType::OtaUpdate, 'D');
  }
  if (hash == HOLD && !isActiveState(star) && !isActiveState(d)) {
    hashShortPressPending_ = false;
    holdGesture_ = HoldGesture::ProvisioningReset;
    return makeEvent(event, InventatoryKeyEventType::ProvisioningReset, '#');
  }
  if (d == HOLD && !isActiveState(star)) {
    dShortPressPending_ = false;
    holdGesture_ = HoldGesture::Power;
    return makeEvent(event, InventatoryKeyEventType::PowerToggle, 'D');
  }
  return false;
}

// A short press of D or #, known only once the key is let go.
bool releaseEvent(InventatoryKeyEvent& event) {
  const Key& d = keypad.key[kD];
  if (d.stateChanged && d.kstate == RELEASED && dShortPressPending_) {
    dShortPressPending_ = false;
    return makeEvent(event, InventatoryKeyEventType::CycleCursor, 'D');
  }
  const Key& hash = keypad.key[kHash];
  if (hash.stateChanged && hash.kstate == RELEASED && hashShortPressPending_) {
    hashShortPressPending_ = false;
    return makeEvent(event, InventatoryKeyEventType::DeleteDigit, '#');
  }
  return false;
}

}  // namespace

void keypadInit() {
  releaseMatrixRtcPins();
  if (esp_sleep_get_wakeup_cause() == ESP_SLEEP_WAKEUP_EXT1) {
    // Diagnostic: '*' column level at wake. Low with '*' released means the line was pulled low.
    pinMode(kColumnPins[kStarColumn], INPUT_PULLUP);
    deviceLog.printf("Woke from deep sleep on the * column; level %d\r\n", digitalRead(kColumnPins[kStarColumn]));
  }
  deviceLog.print("Keypad rows: ");
  for (byte i = 0; i < kRows; i++) {
    if (i > 0) {
      deviceLog.print(", ");
    }
    deviceLog.print(kRowPins[i]);
  }
  deviceLog.print(" | cols: ");
  for (byte i = 0; i < kColumns; i++) {
    if (i > 0) {
      deviceLog.print(", ");
    }
    deviceLog.print(kColumnPins[i]);
  }
  deviceLog.println();
}

bool keypadPoll(InventatoryKeyEvent& event) {
  event = {};
  const bool changed = keypad.getKeys();
  if (!keypad.key[kStar].lastClosed) starPowerArmed_ = true;
  if (powerHoldEvent(event)) return true;
  if (!changed) return false;
  if (holdGesture_ != HoldGesture::None) {
    if (holdGestureReleased()) holdGesture_ = HoldGesture::None;
    return false;
  }
  return pressEvent(event) || holdEvent(event) || releaseEvent(event);
}

bool keypadPowerKeyDown() {
  return keypad.key[kStarRow * kColumns + kStarColumn].lastClosed;
}

bool keypadArmPowerKeyWake() {
  // Rows: the '*' row is held low; the others are held high so no key can pull the wake column down.
  for (byte r = 0; r < kRows; ++r) {
    const auto pin = static_cast<gpio_num_t>(kRowPins[r]);
    rtc_gpio_init(pin);
    rtc_gpio_set_direction(pin, RTC_GPIO_MODE_OUTPUT_ONLY);
    rtc_gpio_set_level(pin, r == kStarRow ? 0U : 1U);
    rtc_gpio_hold_en(pin);
  }
  // Columns: RTC inputs with pull-ups. Only the '*' column is a wake source.
  for (byte c = 0; c < kColumns; ++c) {
    const auto pin = static_cast<gpio_num_t>(kColumnPins[c]);
    rtc_gpio_init(pin);
    rtc_gpio_set_direction(pin, RTC_GPIO_MODE_INPUT_ONLY);
    rtc_gpio_pulldown_dis(pin);
    rtc_gpio_pullup_en(pin);
    // The hold keeps this pad's RTC input setup in deep sleep; else the wake line can float low.
    rtc_gpio_hold_en(pin);
  }

  // A closed '*' would wake the chip at once, so do not sleep.
  if (rtc_gpio_get_level(static_cast<gpio_num_t>(kColumnPins[kStarColumn])) == 0U) {
    releaseMatrixRtcPins();
    return false;
  }
  esp_sleep_enable_ext1_wakeup(1ULL << kColumnPins[kStarColumn], ESP_EXT1_WAKEUP_ANY_LOW);
  return true;
}
