# SPDX-FileCopyrightText: 2026 Paweł Kwiatkowski
# SPDX-License-Identifier: GPL-3.0-only

# Host build of the firmware's tests.
#
#   make -C host-tests test                             build and run
#   make -C host-tests SANITIZE=address,undefined test  same, with sanitizers
#
# host_tests runs the shared suite the device also runs (../test) and host-only unit tests (tests/).
# The Arduino, ESP-IDF and mbedtls APIs come from shim/. The crypto shims need the OpenSSL
# development headers (libssl-dev).

CXX      ?= g++
CC       ?= gcc
SANITIZE ?=
BUILD    := build

WARNINGS := -Wall -Wextra -Wpedantic -Werror
# -MMD -MP writes header dependencies, so editing a header rebuilds its users.
DEPFLAGS := -MMD -MP
CXXFLAGS := -std=gnu++17 -g -O1 $(WARNINGS) $(DEPFLAGS) -Ishim -Ivendor/unity -I../include -I../src
CFLAGS   := -std=c99 -g -O1 -Wall -Wextra -Werror $(DEPFLAGS) -Ivendor/unity
LDFLAGS  :=
LDLIBS   := -lcrypto -lpthread -ldl

ifneq ($(SANITIZE),)
  SANFLAGS := -fsanitize=$(SANITIZE) -fno-omit-frame-pointer -fno-sanitize-recover=all
  CXXFLAGS += $(SANFLAGS)
  CFLAGS   += $(SANFLAGS)
  LDFLAGS  += $(SANFLAGS)
endif

SHIM_OBJS := $(patsubst %.cpp,$(BUILD)/host/%.o,$(wildcard shim/*.cpp))

UNIT_SRCS := ../src/storage/outbox_store.cpp ../src/setup/setup_state_store.cpp \
             ../src/storage/battery_state_store.cpp ../src/net/inventatory_client.cpp ../src/log/device_log.cpp
UNIT_OBJS := $(patsubst ../%.cpp,$(BUILD)/%.o,$(wildcard ../test/*.cpp) $(UNIT_SRCS)) \
             $(patsubst %.cpp,$(BUILD)/host/%.o,$(wildcard tests/*.cpp) main.cpp) \
             $(BUILD)/vendor/unity/unity.o $(SHIM_OBJS)

OBJS := $(UNIT_OBJS)

# Objects depend on the compiler and sanitizer setting. Changing either one
# writes a new stamp and removes the others, so every object is rebuilt.
CONFIG_KEY   := $(shell printf '%s|%s' '$(CXX)' '$(SANITIZE)' | tr -c 'A-Za-z0-9' '_')
CONFIG_STAMP := $(BUILD)/config.$(CONFIG_KEY)

.PHONY: test build clean coverage

build: $(BUILD)/host_tests

test: build
	./$(BUILD)/host_tests

$(BUILD)/host_tests: $(UNIT_OBJS)
	$(CXX) $(LDFLAGS) -o $@ $^ $(LDLIBS)

$(OBJS): $(CONFIG_STAMP)

$(CONFIG_STAMP):
	@mkdir -p $(BUILD)
	@rm -f $(BUILD)/config.*
	@touch $@

-include $(OBJS:.o=.d)

$(BUILD)/%.o: ../%.cpp
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) -c $< -o $@

$(BUILD)/host/%.o: %.cpp
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) -c $< -o $@

$(BUILD)/vendor/unity/unity.o: vendor/unity/unity.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c $< -o $@

clean:
	rm -rf $(BUILD)

# Line coverage of the firmware's headers and sources, from gcov. The tests and shims are
# excluded. Prints one line per file with the best coverage seen across translation units.
coverage:
	@$(MAKE) --no-print-directory clean
	@$(MAKE) --no-print-directory CXX="$(CXX) --coverage" CC="$(CC) --coverage" LDFLAGS=--coverage test
	@for obj in $$(find $(BUILD) -name '*.o' ! -path '*/vendor/*'); do \
	  gcov -n -o $$(dirname $$obj) $$obj 2>/dev/null; \
	done | awk -f coverage.awk | sort -k3
