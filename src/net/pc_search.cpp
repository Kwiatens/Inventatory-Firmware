// Inventatory Scan R1
// Finds the PCs that run Inventatory in the local network.
//
// SPDX-FileCopyrightText: 2026 Paweł Kwiatkowski
// SPDX-License-Identifier: GPL-3.0-only
#include "net/pc_search.h"

#include "InventatoryScanHttp.h"
#include "config/config.h"

#include <mdns.h>

namespace inventatory_scan {

namespace {

constexpr uint32_t kSearchMs = 3000;
constexpr std::size_t kMostPcs = 20;

// Calls use() for every address of every PC. A PC with a VPN or Docker has several, and not all of them work.
// True when there was any answer.
template <typename Use>
bool search(std::size_t mostPcs, Use use) {
  mdns_result_t* results = nullptr;
  const String service = String("_") + MDNS_SERVICE;
  const String protocol = String("_") + MDNS_PROTOCOL;
  mdns_query_ptr(service.c_str(), protocol.c_str(), kSearchMs, mostPcs, &results);
  for (const mdns_result_t* result = results; result != nullptr; result = result->next) {
    if (result->port == 0) continue;
    for (const mdns_ip_addr_t* address = result->addr; address != nullptr; address = address->next) {
      if (address->addr.type != ESP_IPADDR_TYPE_V4) continue;
      PcEndpoint pc;
      pc.ip = IPAddress(address->addr.u_addr.ip4.addr);
      pc.port = result->port;
      if (result->hostname != nullptr) pc.name = result->hostname;
      if (!isSafeHttpHostName(pc.name.c_str(), pc.name.length())) pc.name = "";
      use(pc);
    }
  }
  const bool answered = results != nullptr;
  mdns_query_results_free(results);
  return answered;
}

// Any order will do, as long as it's always the same.
uint64_t orderOf(const PcEndpoint& pc) { return static_cast<uint64_t>(static_cast<uint32_t>(pc.ip)) << 16U | pc.port; }

}  // namespace

bool findPc(PcEndpoint& pc) {
  bool found = false;
  const bool answered = search(1, [&](const PcEndpoint& answer) {
    if (!found) pc = answer;
    found = true;
  });
  // The first answer had no port or no IPv4 address, and it would be the first one again.
  return found || (answered && findNextPc(pc));
}

bool findNextPc(PcEndpoint& pc) {
  const uint64_t last = orderOf(pc);
  PcEndpoint first;
  PcEndpoint next;
  search(kMostPcs, [&](const PcEndpoint& answer) {
    if (first.port == 0 || orderOf(answer) < orderOf(first)) first = answer;
    if (orderOf(answer) > last && (next.port == 0 || orderOf(answer) < orderOf(next))) next = answer;
  });
  if (first.port == 0) return false;
  pc = next.port != 0 ? next : first;
  return true;
}

}  // namespace inventatory_scan
