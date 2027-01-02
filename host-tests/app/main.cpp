// SPDX-FileCopyrightText: 2026 Paweł Kwiatkowski
// SPDX-License-Identifier: GPL-3.0-only

// Runs the tests of the whole firmware.
//
//   build/app_tests [part of a name] [--reverse] [--repeat N] [--core0-first] [--parallel] [--list] [--trace]
//                   [--record folder]
//
// --core0-first and --parallel choose how the two cores run, see shim/host_tasks.h. --trace prints every
// screen and every line of the device log. --record writes down what the firmware does, see recorder.h.
#include "app_test.h"

#include "U8g2lib.h"
#include "host_board.h"
#include "host_tasks.h"
#include "recorder.h"

#include <sched.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace {

struct TestAbandoned {};

std::vector<const AppTest*>& allTests() {
  static std::vector<const AppTest*> tests;
  return tests;
}

const AppTest* current = nullptr;

// The cores take turns 200 times in a virtual second. Handing over on one CPU takes half as long as between two.
void stayOnThisCpu() {
  cpu_set_t cpus;
  CPU_ZERO(&cpus);
  CPU_SET(static_cast<std::size_t>(std::max(sched_getcpu(), 0)), &cpus);
  sched_setaffinity(0, sizeof(cpus), &cpus);
}

void runCurrent() {
  try {
    current->body();
  } catch (const TestAbandoned&) {
  }
}

// Texts that end in "..." on the display. The first one is the part number of a test, the others are texts of the
// firmware that are still too long.
const std::set<std::string> kKnownCutTexts = {"Part RC0603FR-0710...", "Settings / Inventatory ...",
                                             "bag. Add the part by ...", "Queued scans cannot...",
                                             "Repair deletes them fo..."};

// Runs after all the other tests, because they bring the screens.
void noOtherTextIsCut() {
  try {
    for (const auto& text : hostCutTexts()) {
      if (kKnownCutTexts.count(text) == 0) TEST_FAIL_MESSAGE(("too long for the display: " + text).c_str());
    }
  } catch (const TestAbandoned&) {
  }
}

}  // namespace

AppTest::AppTest(const char* testName, const char* testFile, int testLine, void (*testBody)())
    : name(testName), file(testFile), line(testLine), body(testBody) {
  allTests().push_back(this);
}

extern "C" void abandonTest(void) { throw TestAbandoned{}; }
extern "C" void setUp(void) {}
extern "C" void tearDown(void) {}

void expectText(const std::string& expected, const std::string& actual, int line) {
  UNITY_TEST_ASSERT_EQUAL_STRING(expected.c_str(), actual.c_str(), line, nullptr);
}

int main(int argc, char** argv) {
  std::string wanted;
  int repeats = 1;
  bool reverse = false;
  bool list = false;
  std::optional<Recorder> recorder;
  for (int index = 1; index < argc; ++index) {
    const std::string argument = argv[index];
    if (argument == "--reverse") {
      reverse = true;
    } else if (argument == "--repeat" && index + 1 < argc) {
      repeats = std::atoi(argv[++index]);
    } else if (argument == "--record" && index + 1 < argc) {
      recorder.emplace(argv[++index]);
    } else if (argument == "--core0-first") {
      host_tasks::runCore0First(true);
    } else if (argument == "--parallel") {
      host_tasks::runInParallel(true);
    } else if (argument == "--trace") {
      hostPanel().trace = true;
      hostBoard().traceLog = true;
    } else if (argument == "--list") {
      list = true;
    } else {
      wanted = argument;
    }
  }

  if (!host_tasks::parallel()) stayOnThisCpu();

  std::vector<const AppTest*> chosen;
  for (const AppTest* test : allTests()) {
    if (std::string(test->name).find(wanted) != std::string::npos) chosen.push_back(test);
  }
  if (reverse) std::reverse(chosen.begin(), chosen.end());
  if (list) {
    for (const AppTest* test : chosen) std::puts(test->name);
    return 0;
  }
  if (chosen.empty() || repeats < 1) {
    std::fprintf(stderr, "no test to run\n");
    return 2;
  }

  UNITY_BEGIN();
  for (int run = 0; run < repeats; ++run) {
    for (const AppTest* test : chosen) {
      current = test;
      Unity.TestFile = test->file;
      if (recorder) recorder->begin(test->name);
      UnityDefaultTestRun(runCurrent, test->name, test->line);
      if (recorder) recorder->end();
    }
  }
  if (wanted.empty()) {
    Unity.TestFile = __FILE__;
    UnityDefaultTestRun(noOtherTextIsCut, "test_app_no_other_text_is_cut", __LINE__);
  }
  return UNITY_END() == 0 ? 0 : 1;
}
