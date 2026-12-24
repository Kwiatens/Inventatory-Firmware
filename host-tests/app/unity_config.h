// SPDX-FileCopyrightText: 2026 Paweł Kwiatkowski
// SPDX-License-Identifier: GPL-3.0-only

// Unity leaves a failed test with longjmp(), which skips destructors and would leave the network core running.
// Here it throws instead. unity.c is C and is built with -fexceptions, so the exception passes through it.
#pragma once

#ifdef __cplusplus
extern "C" {
#endif
__attribute__((noreturn)) void abandonTest(void);
#ifdef __cplusplus
}
#endif

#define UNITY_TEST_PROTECT() 1
#define UNITY_TEST_ABORT() abandonTest()
