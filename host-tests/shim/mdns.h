// Inventatory Scan R1
// Stands in for the mDNS library of the chip. hostNetwork() says which PCs answer.
//
// SPDX-FileCopyrightText: 2026 Paweł Kwiatkowski
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <cstddef>
#include <cstdint>

using esp_err_t = int;

constexpr uint8_t ESP_IPADDR_TYPE_V4 = 0;
constexpr uint8_t ESP_IPADDR_TYPE_V6 = 6;

struct esp_ip4_addr_t {
  uint32_t addr;
};
struct esp_ip_addr_t {
  union {
    esp_ip4_addr_t ip4;
  } u_addr;
  uint8_t type;
};
struct mdns_ip_addr_t {
  esp_ip_addr_t addr;
  mdns_ip_addr_t* next;
};
struct mdns_result_t {
  mdns_result_t* next;
  char* hostname;
  uint16_t port;
  mdns_ip_addr_t* addr;
};

// Ends early when maxResults have answered, as on the chip. The newest answer comes first.
esp_err_t mdns_query_ptr(const char* service, const char* protocol, uint32_t timeoutMs, std::size_t maxResults,
                         mdns_result_t** results);
void mdns_query_results_free(mdns_result_t* results);
