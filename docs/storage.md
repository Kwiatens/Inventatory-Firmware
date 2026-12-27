<!-- SPDX-FileCopyrightText: 2026 Paweł Kwiatkowski -->
<!-- SPDX-License-Identifier: GPL-3.0-only -->

# What is stored in flash

How scans, the pairing and the settings are kept, and what flash does when it fails. The rules for changing it are in [AGENTS.md](../AGENTS.md).

Offline durability is managed by `OutboxStore` in its own ESP32 Non-Volatile Storage
(NVS) partition, `outbox` (`0x40000` / 256 KiB). Everything else uses the default
`nvs` partition (`0x5000` / 20 KiB).

## Layout
- **Namespaces**:
  - `inv_outbox`: Offline scan queue, in `outbox`. Older firmware kept it in `nvs`, in 16
    slots: `load()` copies such a queue, and the old one rules until the new header is
    stored. The old copy is erased only when this firmware is confirmed, so a rollback finds
    it. After a takeover the event numbers jump by a million: older firmware that runs again
    counts on from the old end, and two scans must never share an id. Scans it made are
    added behind the others at the next update.
  - `inv_setup`: Provisioned Wi-Fi credentials and 32-byte pairing token.
  - `inv_device`: Persisted display contrast and device preferences.
  - `inv_battery`: The charge and what the battery gauge has learned.
  - `inv_ota`: The minimum security counter for signed updates (`min_counter`).
- **Failed reads**: `Preferences` answers a failed read with the default value, as if the key were missing. Never
  overwrite, erase or ask for something because of one such read: repeat it with `readSucceeds()`
  (`src/storage/nvs_retry.h`), and let a value that must not be lost read as invalid, not as zero.
- **Failed lookups**: after one failed flash access NVS (ESP-IDF 4.4) gives up the page. Its keys look missing, however
  often they are asked for, until the partition is opened again. Before a missing key in `outbox` counts as missing,
  `OutboxStore::lookUp()` asks `nvs_get_stats()`, which fails while a page is given up. `OutboxStore::reload()` opens
  the partition again. `nvs` is shared with the Wi-Fi driver, so only a restart opens that one again. After a failed
  write there, a new pairing shows `SAVE FAILED`, an erased one shows `PAI-04`, and the scanner restarts. Before that
  nothing of ours writes to `nvs`, and opening a new namespace writes too: it could take the last free page, and the
  Arduino core erases a partition without one.
- **Hidden pages**: one failed read while NVS opens a partition can hide its newest page, and `nvs_get_stats()` still
  reports no error. So a queue or a pairing that seems to be missing at the start is looked for again after another
  opening (`OutboxStore::load()`, `SetupStateStore::open()`).
- **Old values that come back**: a value written while a page is given up leaves its old copy on that page, and the
  copy can win at a later restart. So a write counts only when flash still answers after it
  (`OutboxStore::written()`), and after one that does not count, `ready()` opens the partition again before the next
  write. `reload()` gets rid of a copy: it writes the header once more and opens the partition again. For the same
  reason the request number in `inv_setup` jumps by about a million at every start, and is written again until the number
  that is found is the saved one (`SetupStateStore::startCounter()`): the PC refuses a number that it has seen. Test
  every change here with `host-tests/nvs/`, which runs the original NVS library.
- **A header that is gone**: one failed write of `hdr` can erase the old value too (`Storage::writeMultiPageBlob`), and
  so can one failed read while the partition opens (`Storage::eraseOrphanDataBlobs`). The scans are still there, so
  `findStoredQueue()` goes on with the last header of this start, or finds the queue by the numbers of its scans.
- **15-character namespace limit**: NVS namespace strings must not exceed 15
  characters plus null terminator. Longer strings fail silently with `KEY_TOO_LONG`.
- **Per-record keys**: Each event is stored under its own key (`e0` through `e127`),
  coordinated by a small header (`hdr`). `peek()` reads it from flash, so a long queue
  takes no RAM. A repair writes into the other set, `f0` through `f127`, and the header version says which set is live (5 for `e`, 6 for `f`).
- **Event ids**: `<device id>-<sequence>`. The desktop deduplicates on this id, so a
  sequence must never restart at a value already used. A new outbox (no `hdr` and no scans) starts
  at `freshOutboxSequenceStart(esp_random())`, which is a random odd value below 2^31.
- **Header validation**: A header is trusted only when its size, magic, version and
  every field are in range (`outboxHeaderFieldsValid`). Out-of-range values are never
  clamped. Versions 5 and 6 are this layout (see "Per-record keys" above). A header of the same size and
  another version is read through its first 16 bytes (magic,
  version, count, head, reserved, event sequence), which every layout keeps at the same
  offsets (`static_assert`s in `outbox_store.h` and `outbox_store.cpp`). If it holds no
  scans, it is replaced by this layout's empty header and keeps its event sequence, so
  an update does not block scanning. If it holds scans, or has no usable sequence, it is
  left untouched, the queue is marked unreadable, and the repair menu is the only way to
  remove it. The same happens to a header of another size, even without scans. A future layout must keep the size
  and the first 16 bytes as they are, or add a migration.

## The scan queue when something fails

1. **Rejecting invalid operations**:
   - An event with an empty code, a code exceeding 64 characters, or a quantity
     delta of `0` is rejected immediately (`EnqueueResult::Rejected`) without
     mutating NVS or in-memory state.
2. **Handling scans that cannot be persisted**:
   - If the queue is at capacity (`kCapacity = 128`), enqueue returns
     `EnqueueResult::QueueFull`.
   - If NVS rejects a write, enqueue returns `EnqueueResult::StorageFailed`.
   - In both failure cases, `queueEvent()` shows an error with its code (`STO-01` or `STO-02`).
   - **Requirement**: A scan that cannot be durably stored must **never** be
     presented to the user as successfully queued.
3. **Retaining previously committed events**:
   - Outbox popping uses a two-phase staged commit:
     1. The server response is validated (correct HMAC, matching request counter,
        valid JSON).
     2. `prepareOutboxPop()` calculates the staged head and count.
     3. `writeHeader()` commits the updated queue header to NVS **before** memory
        state is updated or the slot payload is erased.
     4. If the NVS header write fails, the pop aborts and the event remains queued.
   - **Requirement**: Committed events must survive Wi-Fi drops, server 4xx/5xx
     errors, authentication rejections, malformed server responses, unexpected
     MCU resets, and NVS write errors.
   - **Blocked head**: if the desktop keeps rejecting the oldest event (authenticated
     4xx or 5xx, or the head never appears in `acceptedEventIds`, five times in a row),
     the Ready screen shows "Sync blocked". The rule is `BlockedHeadTracker`. Only an operator-confirmed Menu action
     (`3  Discard stuck scan`, then `A`) removes it, through the same staged `pop()`.
     Events are never dropped automatically.
4. **Power-loss recovery**:
   - Enqueue writes the record slot **first** and the header **second**. A power cut
     leaves an unreferenced slot that is overwritten later; it never produces a
     header pointing to unwritten data.
   - Pop writes the header **first** and erases the slot **second**. A power cut
     leaves an orphaned slot outside the queue range, safely ignored on reboot.
   - Calling `prefs_.clear()` on `inv_outbox` is strictly prohibited. `eraseOldQueue()` may clear
     the old place in `nvs`, only when all of it is in `outbox` and the firmware is confirmed. A discard clears it
     too, when the unreadable queue was the old one.
   - Operator-confirmed repair of a queue that cannot be read writes the salvaged
     events into the other slot set, then commits the header, then erases the old slots.
     The live queue is untouched until the header commit, so a power cut before it leaves
     the queue unreadable and repairable again. A power cut after it leaves the salvaged
     queue, so no event is lost or queued twice. The repair never clears the namespace.
   - Operator-confirmed discard of an unreadable header writes the empty header first and
     erases both slot sets afterwards.
