// SPDX-FileCopyrightText: 2026 Paweł Kwiatkowski
// SPDX-License-Identifier: GPL-3.0-only

// APP_TEST(name) { ... } registers itself, so a test cannot be written and then forgotten.
#pragma once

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

// Fails with both texts when they differ.
void expectText(const std::string& expected, const std::string& actual, int line);
#define EXPECT_TEXT(expected, actual) expectText((expected), (actual), __LINE__)
