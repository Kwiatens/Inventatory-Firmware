// SPDX-FileCopyrightText: 2026 Paweł Kwiatkowski
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <Arduino.h>

#include "InventatoryScanUiPolicy.h"

namespace inventatory_scan {

enum class DisplayUiMode {
  Splash,
  Boot,
  Ready,
  Quantity,
  Success,
  Warning,
  Error,
  Standby,
  Ota,
  Setup,
  Menu,
  FaultDetail,
  QuickLabels,
  QuickSettings,
  Sending,
  Contrast,
  ConfirmReset,
  Printing,
  DisplaySettings,
  Backlight,
  EnergySaving,
  SleepAfter,
  PowerOffAfter,
  BatteryCapacity,
  BatteryCard,
  CountdownWarning,
  PowerWarning,
  PowerOff,
  Blank,
};

enum class DisplayConnectivityState {
  Offline,
  WifiConnecting,
  PcSearching,
  Syncing,
  Online,
};

enum class DisplayBodyKind {
  Task,
  Quantity,
  Result,
  List,
  Fault,
  Contrast,
  Confirm,
  Setup,
  // Setting picker: one segment per option.
  Choice,
  Sync,
  // The amount a scan changed, and the part.
  Amount,
  // Connected: a centred status with the part below it.
  Status,
};

enum class DisplayRailStyle {
  None,
  Static,
  Activity,
};

enum class QuantityLookupState {
  Pending,
  Found,
  NotFound,
  Unavailable,
};

struct RenderActivity {
  bool alternate = false;
  bool quantityCursorVisible = true;
  int railActivityOffset = 0;
  // Top bar page, as a HeaderPage value.
  uint8_t headerPage = 0;
  // Battery card fill, 0 .. kBatteryCardFillSteps.
  uint8_t cardFillStep = 0;
  // Boot mark bloom stage, 0 .. kBootBloomStages (full mark).
  int bloomStage = kBootBloomStages;
  // Rows the mark has dropped behind the glass during the power-off sink.
  int markOffsetY = 0;
  // Filled width of the power-off countdown bar, in pixels.
  int powerBarFillPx = 0;
  // Sync bar: its width while it opens and closes, and inside it the scans the PC has and those in stock.
  int syncBarW = 0;
  int syncSentPx = 0;
  int syncConfirmedPx = 0;
};

struct DisplayModel {
  DisplayUiMode mode = DisplayUiMode::Boot;
  DisplayBodyKind bodyKind = DisplayBodyKind::Task;
  DisplayRailStyle rail = DisplayRailStyle::Activity;
  DisplayConnectivityState connectivity = DisplayConnectivityState::Offline;
  bool showPcStatus = true;
  // The title already names the connection, so the right slot shows only the battery.
  bool titleShowsPc = false;
  bool otaProgress = false;
  bool animateEllipsis = false;
  bool receiveQuantity = false;
  std::size_t queueDepth = 0;
  String header;
  String primary;
  String secondary;
  // The count that belongs to the primary text, such as 3/16.
  String amount;
  String tertiary;
  // Scanner error code, drawn in bold under "Error code".
  String errorCode;
  String actions;
  String pageText;
  String quantityPrompt;
  String quantityText = "1";
  std::size_t quantityCursor = 0;
  int otaPercent = 0;
  uint32_t setupCode = 0;
  String listRows[5];
  std::size_t listRowCount = 0;
  // Scanner not running. Not content, so clearContent() leaves it alone.
  bool scannerFault = false;
  // Any standing problem; draws the top bar warning mark. Not content.
  bool problemMark = false;
  // batteryPercent < 0 means unknown.
  int batteryPercent = -1;
  bool batteryCharging = false;
  // The cell is full with the charger's LED dark; the top bar reads "Charged".
  bool batteryChargeDone = false;
  // Runtime line ("6h 20m left", "Full: 1h 05m"); empty until a rate is known.
  String batteryEstimate;
  // Low-battery countdown in seconds; negative when the screen has none.
  int countdownSeconds = -1;
  int countdownPercent = 0;
  // Setting picker: the chosen option out of choiceCount.
  std::size_t choiceIndex = 0;
  std::size_t choiceCount = 0;
};

}  // namespace inventatory_scan
