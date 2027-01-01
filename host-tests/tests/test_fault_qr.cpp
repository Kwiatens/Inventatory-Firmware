// Inventatory Scan R1
// Checks that every error code the scanner explains on the screen has a QR code to its help page.
//
// SPDX-FileCopyrightText: 2027 Paweł Kwiatkowski
// SPDX-License-Identifier: GPL-3.0-only
#include "InventatoryScanErrorCodes.h"
#include "display/fault_qr.h"

#include <unity.h>

#include <initializer_list>

void test_host_every_explained_code_has_a_qr_code() {
  using namespace inventatory_scan;
  for (const char* code : {kScannerFaultCode, kQueueUnreadableCode, kSyncBlockedCode, kBatteryUnreadableCode,
                           kScanRejectedCode, kQueueFullCode, kScanNotSavedCode, kRepairFailedCode, kDiscardFailedCode,
                           kUpdateFailedCode, kNoUpdateCode, kPrintNoReplyCode, kPrintPcOfflineCode,
                           kPresetsNotLoadedCode}) {
    TEST_ASSERT_NOT_NULL(findFaultQr(code));
  }
}
