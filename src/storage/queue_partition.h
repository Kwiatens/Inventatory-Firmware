// SPDX-FileCopyrightText: 2026 Paweł Kwiatkowski
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

namespace inventatory_scan {

// Makes the flash area of the scan queue available. A Wi-Fi update cannot change the partition table, so
// on a board whose table has no "outbox" entry this claims the same area at run time. The later USB upload
// that adds the entry finds the queue in place. Call it before OutboxStore::begin().
bool ensureQueuePartition();

}  // namespace inventatory_scan
