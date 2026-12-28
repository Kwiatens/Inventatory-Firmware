// Inventatory Scan R1
// Tests which PC the scanner takes when there are several in the network.
//
// SPDX-FileCopyrightText: 2026 Paweł Kwiatkowski
// SPDX-License-Identifier: GPL-3.0-only
#include "hostnet.h"
#include "net/pc_search.h"

#include <unity.h>

#include <set>
#include <string>

using namespace inventatory_scan;

namespace {

std::string nameOf(const PcEndpoint& pc) { return pc.ip.toString().c_str() + (":" + std::to_string(pc.port)); }

}  // namespace

void test_host_the_first_answer_ends_the_search() {
  resetHostNetwork();
  hostNetwork().mdnsTakesMs = 3000;
  PcEndpoint pc;
  const unsigned long before = millis();
  TEST_ASSERT_TRUE(findPc(pc));
  TEST_ASSERT_LESS_THAN(200, millis() - before);
  TEST_ASSERT_EQUAL_STRING("192.168.1.20:8787", nameOf(pc).c_str());
  TEST_ASSERT_EQUAL_STRING("inventatory.local", pc.name.c_str());
  TEST_ASSERT_EQUAL_STRING("_inventatory._tcp", hostNetwork().mdnsService.c_str());

  hostNetwork().mdnsFindsServer = false;
  TEST_ASSERT_FALSE(findPc(pc));
  TEST_ASSERT_FALSE(findNextPc(pc));
  TEST_ASSERT_EQUAL_INT(0, hostNetwork().mdnsResults);
}

void test_host_every_pc_gets_its_turn() {
  resetHostNetwork();
  hostNetwork().otherPcs = {{IPAddress(192, 168, 1, 99), 8787}, {IPAddress(10, 0, 0, 5), 8787},
                            {IPAddress(192, 168, 1, 20), 9000}};
  PcEndpoint pc;
  TEST_ASSERT_TRUE(findPc(pc));
  std::set<std::string> seen;
  for (int search = 0; search < 4; ++search) {
    TEST_ASSERT_TRUE(findNextPc(pc));
    seen.insert(nameOf(pc));
  }
  TEST_ASSERT_EQUAL_UINT32(4, seen.size());
}

// Its answer is always the first one, and there is nothing to connect to.
void test_host_a_pc_without_a_port_does_not_hide_the_others() {
  resetHostNetwork();
  hostNetwork().otherPcs = {{IPAddress(192, 168, 1, 99), 0}};
  PcEndpoint pc;
  TEST_ASSERT_TRUE(findPc(pc));
  TEST_ASSERT_EQUAL_STRING("192.168.1.20:8787", nameOf(pc).c_str());
  for (int search = 0; search < 3; ++search) {
    TEST_ASSERT_TRUE(findNextPc(pc));
    TEST_ASSERT_EQUAL_STRING("192.168.1.20:8787", nameOf(pc).c_str());
  }
}

void test_host_the_only_pc_is_tried_again() {
  resetHostNetwork();
  PcEndpoint pc;
  TEST_ASSERT_TRUE(findPc(pc));
  const std::string only = nameOf(pc);
  TEST_ASSERT_TRUE(findNextPc(pc));
  TEST_ASSERT_EQUAL_STRING(only.c_str(), nameOf(pc).c_str());
}
