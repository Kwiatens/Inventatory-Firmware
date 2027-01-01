<!-- SPDX-FileCopyrightText: 2026 Paweł Kwiatkowski -->
<!-- SPDX-License-Identifier: GPL-3.0-only -->

# Keys, screens and battery

What the scanner does, as the user sees it.

- **Display**: 128x64 GMG12864-06D SPI LCD driven by U8g2.
- **Noise mitigation**: High-frequency SPI noise can corrupt ST7565 column/page
  pointers. The display controller re-applies top-of-frame recovery commands
  every 250 ms (`kLcdStartLineRecoveryIntervalMs`) without re-transmitting the
  full framebuffer.
- **Text layout**: The screen width is 128 pixels. Text must be clipped or
  truncated using `InventatoryScanUiPolicy.h` helpers (`displayClippedPrefixLength`).
- **Keypad controls**:
  - `A`: Confirm action, Add stock (+qty), or lower display contrast.
  - `B`: Remove stock (-qty), or raise display contrast.
  - `C`: Menu toggle from Ready; Back, Cancel, or Dismiss elsewhere.
  - `D`: Move quantity cursor; advance to next Quick Labels page; on the Ready screen, open the update that the PC offers.
  - `#`: Short press deletes selected quantity digit, and on the main screen or in the menu opens the
    scanner fault screen while the fault mark shows; holding `#` (from the idle screen only) opens the "Pair with new PC?"
    confirmation; `A` confirms the reset.
  - `D` hold (about 1.8 s, `*` not pressed): toggles standby; ignored unless on the idle screen, and does not enter standby while an OTA update is requested.
  - `*` hold (`D` not pressed): after 1 s a warning shows a countdown bar, and releasing `*`
    or pressing `D` or `#` cancels it. Holding to 4 s powers off into deep sleep: the `›i` sinks behind the
    glass, and the chip sleeps once `*` is released. Works on the idle screen and during setup, and is
    ignored during an OTA request. `*` is armed only after it has been seen released since boot. A press of `*`
    wakes the chip, which restarts the firmware and blooms the mark in on the boot splash.
  - `*` + `D` hold (about 1.8 s): requests an OTA update; ignored if setup is incomplete.
  - `0`-`9`: Numeric digit entry or direct menu selection.
- **Scan responsiveness**: The scanner remains active while ordinary menus are open;
  scanning immediately aborts menu navigation and returns to the inventory workflow.
  Scanning is paused only during BLE pairing, standby, destructive confirmation
  dialogs, OTA updates, active label printing, or the low-battery countdown.
  A new label replaces an open amount that was not confirmed. A label that cannot be used is ignored while an
  amount is open.
- **Top bar battery**: The right-hand slot cycles through the status, the battery level and
  the runtime estimate (`headerPageAt`). The time left is the charge over the average awake load, so it means time left
  awake. It counts down with the clock and moves toward a new estimate by at most 3% a minute, so it never jumps. It is
  rounded: minutes under an hour, "2h 15m" under 3 hours, whole hours under a day, then days ("1.8 d left"). A "~"
  marks a charge estimate that is still uncertain (`kBatteryApproximateSigma`), or a charge time from the prior rate.
  While the dock supplies power the status reads "Charging", or "Charged" once the cell is full and the
  charger LED is dark. A bolt sits left of the battery icon while the dock supplies power. The dock connect and
  disconnect show a short full-screen card (`showBatteryCard`); it appears on the Ready screen only.
- **Top bar fault mark**: A two-pixel `!` sits at the right corner of the top bar while the scanner module
  does not answer or refuses a setting that it needs for reading labels (`Gm65Scanner::failing`). Labels that still
  arrive work as usual. The firmware keeps trying a module that is silent, and asks the other one again after a standby.
  While the mark shows, the main screen and the menu offer `# Fault info`, and that screen gives the code
  (`kScannerFaultCode`, `SCN-01`), what to check and a QR code to the help page of that code
  (`src/display/fault_qr.h`).
  The mark is drawn for any standing problem (`problemMark`), not only the scanner.
- **Standing problems**: The scanner, an unreadable queue (`STO-03`), a blocked sync (`SYN-01`) and a
  battery reading that cannot be trusted (`PWR-01`) each have a code. While several stand, the main screen
  shows one code at a time and moves to the next every `kFaultRotateMs` (`faultRotationIndex`). `#` explains
  the code on show, and that screen keeps it until `C`.
- **Help for a failure**: A failed scan, print or update whose code has a QR code offers `# Help`, which opens the
  same screen for that code.
- **Battery safety**: A reading outside `kBatteryMinimumValidMv` to `kBatteryMaximumValidMv` is an
  unreadable divider or a wrong reading and never warns or powers off. After `kBatteryTripSamples`
  such readings in a row it is a standing problem (`PWR-01`). A low or empty battery is a warning with no
  code. Low and critical thresholds need `kBatteryTripSamples`
  consecutive one-second samples. The low warning latches and powers off after 60 s unless the dock connects.
  A low cell that is not docked is refused at boot with a notice, then the chip sleeps again. The
  refusal uses the estimate, and the voltage only at or below `kBatteryFloorMv`: a load sags the reading, so a
  sagged reading at boot does not refuse a cell the gauge holds above the low threshold. The percent comes from `BatteryGauge`, a
  one-state Kalman filter: the load the firmware draws is counted out, and every 10 s the voltage, smoothed and corrected for
  the load's sag (`kBatteryInternalMilliohms`), corrects it by how far each can be trusted. A radio burst barely moves it, and
  the charger's raised voltage is never read. On battery the shown percent falls one point per 30 s at most and rises only
  past a 3-point margin. The gauge learns one scale for the load guesses (`load_ppm`), over spans
  of 10% of the cell; a span in progress is stored (`learn_used`, `learn_corr`) and goes on after less than 30 min off. At boot, the time off (kept in RTC
  memory through deep sleep) decides the weight of the first reading: after 30 min or more off, or an unknown time, it is a
  resting voltage and a stored charge that disagrees is replaced. While charging, a stored charge is only lowered, by more
  than `kBatteryRestoreTolerancePercent`. Undocked, a cell at or below `kBatteryFloorMv` is critical whatever the percent says.
- **Device log over the air**: off in a release (`kLogOverAirEnabled` is false), because any host on the network can
  read it. Set to true for bench work: each line of the serial log is then also broadcast as one UDP datagram on
  `kLogUdpPort` (5140) to the local network, as `<milliseconds> <text>`. `tools/device_log_listener.py` shows it on a
  PC on the same Wi-Fi. While Wi-Fi is down the newest lines are kept (`kLogLineSlots`).
- **Backlight**: `Off`, `On`, or an Auto idle timeout (1, 3, 5, 10 min), set under Device
  settings / Display. The warnings and pairing keep the backlight on whatever the setting says.
- **Energy saving**: a switch under Device settings / Energy, off by default. When on, the device
  sleeps (standby) after 1, 3, 5, 10 or 30 min idle, and turns off (deep sleep) after 1, 5, 10 or
  30 min or 1 hour asleep, or never. The delays are counted from the last key press or scan and
  from the moment it sleeps. Only the Ready screen with nothing in progress starts the sequence, so
  a menu, a quantity being typed, an error, a warning or an update keeps the device awake. Before
  each step a 30 s countdown shows on screen. A key press or a scan cancels it: a key press does
  nothing else, a scan is handled as usual. A device asleep on this timer wakes on a short key press.
  After the automatic power off only `*` wakes it, and it restarts. Holding `D` still toggles
  standby as before. On the charger (charging or charged) the device is never put to sleep by this timer.
- **Battery capacity**: page 2 of the Energy screen (`D` moves between the two pages). Type the capacity in mAh,
  100 to 9999, and `A` saves it; `C` leaves it unchanged. Stored under `batt_mah` in `inv_device`, default 3400. The
  stored charge is a share of the cell (`soc_ppm` in `inv_battery`) and the charge rate is on the 1300 mAh reference scale
  (`kBatteryReferenceCapacityUah`), so a change keeps the
  shown percent.
- **Dock mode**: row 4 of the Energy screen, off by default and independent of the energy saving
  switch. While it is on, the device goes to standby about 5 s after the charger is plugged in
  (`kDockPowerOffDelayMs`), and taking the charger off brings it back at once. Standby keeps the chip awake
  and polls the charger input every `kChargerSampleIntervalMs`, because a deep sleep cannot be woken by the
  charger pins with the current divider. Dock mode is skipped while a menu or a quantity is in progress.
- **Charge state**: the charger LED signal (GPIO 4) says charging; the charger input (GPIO 2) says plugged in.
  Charged is plugged in, the LED dark and the cell at or above `kBatteryChargedMv`. A plugged-in charger that is
  not charging does not protect a low cell: the discharge thresholds still apply. A plug-in does not wake a
  device that is off. Only `*` does.
