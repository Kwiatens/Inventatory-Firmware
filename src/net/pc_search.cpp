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
// Of one PC. The scanner tries them one by one, so a longer list would keep it away from the other PCs.
constexpr std::size_t kMostAddresses = 8;

// Sets `answered` when a PC answered, even if there is no address to connect to.
std::vector<PcEndpoint> search(std::size_t mostPcs, bool& answered) {
  mdns_result_t* results = nullptr;
  const String service = String("_") + MDNS_SERVICE;
  const String protocol = String("_") + MDNS_PROTOCOL;
  mdns_query_ptr(service.c_str(), protocol.c_str(), kSearchMs, mostPcs, &results);
  std::vector<PcEndpoint> pcs;
  for (const mdns_result_t* result = results; result != nullptr; result = result->next) {
    if (result->port == 0) continue;
    std::size_t addresses = 0;
    for (const mdns_ip_addr_t* address = result->addr; address != nullptr; address = address->next) {
      if (address->addr.type != ESP_IPADDR_TYPE_V4) continue;
      if (++addresses > kMostAddresses) break;
      PcEndpoint pc;
      pc.ip = IPAddress(address->addr.u_addr.ip4.addr);
      pc.port = result->port;
      if (result->hostname != nullptr) pc.name = result->hostname;
      if (!isSafeHttpHostName(pc.name.c_str(), pc.name.length())) pc.name = "";
      pcs.push_back(pc);
    }
  }
  answered = results != nullptr;
  mdns_query_results_free(results);
  return pcs;
}

}  // namespace

std::vector<PcEndpoint> findFirstPc() {
  bool answered = false;
  const auto pcs = search(1, answered);
  // The first answer had no port or no IPv4 address, and it would be the first one again.
  return pcs.empty() && answered ? findAllPcs() : pcs;
}

std::vector<PcEndpoint> findAllPcs() {
  bool answered = false;
  return search(kMostPcs, answered);
}

}  // namespace inventatory_scan
