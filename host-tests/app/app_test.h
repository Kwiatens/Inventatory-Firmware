// SPDX-FileCopyrightText: 2026 Paweł Kwiatkowski
// SPDX-License-Identifier: GPL-3.0-only

// APP_TEST(name) { ... } registers itself, so a test cannot be written and then forgotten.
#pragma once

#include "host_tasks.h"

#include <unity.h>

#include <string>

struct AppTest {
  AppTest(const char* name, const char* file, int line, void (*body)());

  const char* name;
  const char* file;
  int line;
  void (*body)();
};

#define APP_TEST(name)                                               \
  static void name();                                                \
  static const AppTest name##Entry(#name, __FILE__, __LINE__, name); \
  static void name()

// For a test that reads the log. There is none while both cores run at once, see HostBoard::log().
#define NEEDS_THE_LOG() \
  if (host_tasks::parallel()) TEST_IGNORE_MESSAGE("needs the log")

// Fails with both texts when they differ.
void expectText(const std::string& expected, const std::string& actual, int line);
#define EXPECT_TEXT(expected, actual) expectText((expected), (actual), __LINE__)
