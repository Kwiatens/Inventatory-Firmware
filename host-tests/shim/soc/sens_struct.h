// Inventatory Scan R1
// Stands in for the register that holds the ADC in reset.
//
// SPDX-FileCopyrightText: 2026 Paweł Kwiatkowski
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include "host_board.h"

struct HostSensRegisters {
  struct {
    bool& saradc_reset = hostBoard().adcInReset;
  } sar_peri_reset_conf;
};

inline HostSensRegisters SENS;
