// Inventatory Scan R1
// Tests which PC the scanner takes when there are several in the network.
//
// SPDX-FileCopyrightText: 2026 Paweł Kwiatkowski
// SPDX-License-Identifier: GPL-3.0-only
#include "hostnet.h"
#include "net/pc_search.h"

#include <unity.h>

#include <string>

using namespace inventatory_scan;

namespace {

std::string namesOf(const std::vector<PcEndpoint>& pcs) {
  std::string names;
  for (const auto& pc : pcs) {
    names += std::string(names.empty() ? "" : " ") + pc.ip.toString().c_str() + ":" + std::to_string(pc.port);
  }
  return names;
}

}  // namespace

void test_host_the_first_answer_ends_the_search() {
  resetHostNetwork();
  hostNetwork().mdnsTakesMs = 3000;
  const unsigned long before = millis();
  const auto pcs = findFirstPc();
  TEST_ASSERT_LESS_THAN(200, millis() - before);
  TEST_ASSERT_EQUAL_STRING("192.168.1.20:8787", namesOf(pcs).c_str());
  TEST_ASSERT_EQUAL_STRING("inventatory.local", pcs[0].name.c_str());
  TEST_ASSERT_EQUAL_STRING("_inventatory._tcp", hostNetwork().mdnsService.c_str());

  hostNetwork().mdnsFindsServer = false;
  TEST_ASSERT_TRUE(findFirstPc().empty());
  TEST_ASSERT_TRUE(findAllPcs().empty());
  TEST_ASSERT_EQUAL_INT(0, hostNetwork().mdnsResults);
}

void test_host_finds_every_address_of_every_pc() {
  resetHostNetwork();
  hostNetwork().moreAddresses = {IPAddress(172, 17, 0, 1), IPAddress(10, 8, 0, 2)};
  TEST_ASSERT_EQUAL_STRING("172.17.0.1:8787 10.8.0.2:8787 192.168.1.20:8787", namesOf(findFirstPc()).c_str());

  hostNetwork().otherPcs = {{IPAddress(192, 168, 1, 99), 8787}, {IPAddress(192, 168, 1, 20), 9000}};
  TEST_ASSERT_EQUAL_UINT32(1, findFirstPc().size());
  const std::string all = namesOf(findAllPcs());
  for (const char* pc : {"192.168.1.99:8787", "192.168.1.20:9000", "172.17.0.1:8787", "192.168.1.20:8787"}) {
    TEST_ASSERT_TRUE_MESSAGE(all.find(pc) != std::string::npos, pc);
  }
}

void test_host_takes_a_few_addresses_of_each_pc() {
  resetHostNetwork();
  hostNetwork().moreAddresses.assign(200, IPAddress(172, 17, 0, 1));
  hostNetwork().otherPcs = {{IPAddress(192, 168, 1, 99), 8787}};
  TEST_ASSERT_EQUAL_UINT32(9, findAllPcs().size());
}

// Its answer is always the first one, and there is nothing to connect to.
void test_host_a_pc_without_a_port_does_not_hide_the_others() {
  resetHostNetwork();
  hostNetwork().otherPcs = {{IPAddress(192, 168, 1, 99), 0}};
  TEST_ASSERT_EQUAL_STRING("192.168.1.20:8787", namesOf(findFirstPc()).c_str());
  TEST_ASSERT_EQUAL_STRING("192.168.1.20:8787", namesOf(findAllPcs()).c_str());
}
