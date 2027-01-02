# SPDX-FileCopyrightText: 2026 Paweł Kwiatkowski
# SPDX-License-Identifier: GPL-3.0-only

# Host build of the firmware's tests.
#
#   make -C host-tests test                             build and run
#   make -C host-tests SANITIZE=address,undefined test  same, with sanitizers
#   make -C host-tests app-test                         only the tests of the whole firmware
#   make -C host-tests SANITIZE=thread race-test        the same with both cores running at once
#   make -C host-tests OLD=<checkout> update-test       an update from that version, and back to it
#
# Programs:
#   host_tests    the shared suite the device also runs (../test) and host-only unit tests (tests/).
#   nvs_tests     the queue and the pairing on the real NVS library, on a chip whose flash fails (nvs/).
#   app_tests     the whole firmware, src/main.cpp included, on fake hardware (app/).
#   update_tests  the same bench with two builds of the firmware (update/)
# The Arduino, ESP-IDF and mbedtls APIs come from shim/. The crypto shims need the OpenSSL
# development headers (libssl-dev).

CXX      ?= g++
CC       ?= gcc
SANITIZE ?=
BUILD    := build

WARNINGS := -Wall -Wextra -Wpedantic -Werror
# -MMD -MP writes header dependencies, so editing a header rebuilds its users.
DEPFLAGS := -MMD -MP
# The assertions stop a test that reads behind the end of a vector.
CXXFLAGS := -std=gnu++17 -g -O1 -D_GLIBCXX_ASSERTIONS $(WARNINGS) $(DEPFLAGS) -Ishim -Ivendor/unity -I../include -I../src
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
             ../src/storage/battery_state_store.cpp ../src/storage/device_settings_store.cpp \
             ../src/net/inventatory_client.cpp ../src/net/pc_search.cpp ../src/gm65/gm65_setup.cpp ../src/log/device_log.cpp \
             ../src/display/lcd.cpp
UNIT_OBJS := $(patsubst ../%.cpp,$(BUILD)/%.o,$(wildcard ../test/*.cpp) $(UNIT_SRCS)) \
             $(patsubst %.cpp,$(BUILD)/host/%.o,$(wildcard tests/*.cpp) main.cpp) \
             $(BUILD)/vendor/unity/unity.o $(SHIM_OBJS)

# The firmware is a library that app_tests loads again at every reset. Its own symbols win over the same
# ones in the program (-Bsymbolic), and nothing may keep it loaded, which GCC's unique symbols would do.
FIRMWARE       := $(BUILD)/libfirmware.so
FIRMWARE_OBJS  := $(patsubst ../%.cpp,$(BUILD)/firmware/%.o,$(shell find ../src -name '*.cpp')) \
                  $(BUILD)/firmware/rtc_memory.o
FIRMWARE_FLAGS := -fPIC -DCONFIG_APP_ROLLBACK_ENABLE -DARDUINO_USB_CDC_ON_BOOT=1 \
                  -Dgettimeofday=host_gettimeofday \
                  $(if $(findstring clang,$(CXX)),,-fno-gnu-unique -Wno-format-truncation)

APP_FLAGS := -Iapp -DUNITY_INCLUDE_CONFIG_H
APP_OBJS  := $(patsubst %.cpp,$(BUILD)/app-tests/%.o,$(filter-out app/rtc_memory.cpp,$(wildcard app/*.cpp))) \
             $(BUILD)/src/storage/outbox_store.o $(BUILD)/src/setup/setup_state_store.o \
             $(BUILD)/src/net/pc_link.o $(BUILD)/src/net/inventatory_client.o $(BUILD)/src/net/pc_search.o $(BUILD)/src/log/device_log.o \
             $(BUILD)/app-tests/unity.o $(SHIM_OBJS)

# The queue and the pairing on the NVS library that is in the firmware. The headers of the library win over the
# stand-ins with the same names, and its warnings are not ours.
NVS_FLAGS  = $(subst -Ishim,-Invs/stubs -Invs -isystem vendor/esp-nvs -idirafter shim,$(CXXFLAGS)) \
             -DLINUX_TARGET -DNO_DEBUG_STORAGE
NVS_OBJS  := $(patsubst %.cpp,$(BUILD)/nvs/%.o,$(wildcard nvs/*.cpp) $(wildcard vendor/esp-nvs/*.cpp)) \
             $(BUILD)/nvs/src/storage/outbox_store.o $(BUILD)/nvs/src/setup/setup_state_store.o \
             $(BUILD)/nvs/src/storage/battery_state_store.o $(BUILD)/nvs/src/storage/device_settings_store.o \
             $(BUILD)/vendor/unity/unity.o $(SHIM_OBJS)

OLD          ?=
OLD_FIRMWARE := $(BUILD)/libfirmware-old.so
OLD_OBJS     := $(if $(OLD),$(patsubst $(OLD)/%.cpp,$(BUILD)/old/%.o,$(shell find $(OLD)/src -name '*.cpp')))
UPDATE_OBJS  := $(filter-out $(BUILD)/app-tests/app/test_%,$(APP_OBJS)) \
                $(patsubst %.cpp,$(BUILD)/app-tests/%.o,$(wildcard update/*.cpp))

OBJS := $(sort $(UNIT_OBJS) $(FIRMWARE_OBJS) $(APP_OBJS) $(OLD_OBJS) $(UPDATE_OBJS) $(NVS_OBJS))

# Objects depend on the compiler and sanitizer setting. Changing either one
# writes a new stamp and removes the others, so every object is rebuilt.
CONFIG_KEY   := $(shell printf '%s|%s' '$(CXX)' '$(SANITIZE)' | tr -c 'A-Za-z0-9' '_')
CONFIG_STAMP := $(BUILD)/config.$(CONFIG_KEY)

.PHONY: test app-test race-test update-test build clean coverage

build: $(BUILD)/host_tests $(BUILD)/app_tests $(BUILD)/nvs_tests

test: build
	./$(BUILD)/host_tests
	./$(BUILD)/nvs_tests
	@$(MAKE) --no-print-directory app-test

app-test: $(BUILD)/app_tests
	./$(BUILD)/app_tests
	./$(BUILD)/app_tests --core0-first --reverse

race-test: $(BUILD)/app_tests
	./$(BUILD)/app_tests --parallel

update-test: $(BUILD)/update_tests
	./$(BUILD)/update_tests
	./$(BUILD)/update_tests --core0-first

$(BUILD)/host_tests: $(UNIT_OBJS)
	$(CXX) $(LDFLAGS) -o $@ $^ $(LDLIBS)

$(BUILD)/app_tests: $(APP_OBJS) $(FIRMWARE)
	$(CXX) $(LDFLAGS) -rdynamic -o $@ $(APP_OBJS) $(LDLIBS)

$(BUILD)/update_tests: $(UPDATE_OBJS) $(FIRMWARE) $(OLD_FIRMWARE)
	$(CXX) $(LDFLAGS) -rdynamic -o $@ $(UPDATE_OBJS) $(LDLIBS)

$(OLD_FIRMWARE): $(OLD_OBJS) $(BUILD)/firmware/rtc_memory.o
	@test -n "$(OLD)" || { echo "OLD=<checkout of the older version> is missing"; exit 1; }
	$(CXX) $(LDFLAGS) -shared -Wl,-Bsymbolic -o $@ $^ -lcrypto

$(BUILD)/nvs_tests: $(NVS_OBJS)
	$(CXX) $(LDFLAGS) -o $@ $^ $(LDLIBS)

$(BUILD)/nvs/vendor/%.o: vendor/%.cpp
	@mkdir -p $(dir $@)
	$(CXX) $(NVS_FLAGS) -w -c $< -o $@

$(BUILD)/nvs/src/%.o: ../src/%.cpp
	@mkdir -p $(dir $@)
	$(CXX) $(NVS_FLAGS) -c $< -o $@

$(BUILD)/nvs/%.o: %.cpp
	@mkdir -p $(dir $@)
	$(CXX) $(NVS_FLAGS) -c $< -o $@

$(FIRMWARE): $(FIRMWARE_OBJS)
	$(CXX) $(LDFLAGS) -shared -Wl,-Bsymbolic -o $@ $^ -lcrypto

$(OBJS): $(CONFIG_STAMP)

$(CONFIG_STAMP):
	@mkdir -p $(BUILD)
	@rm -f $(BUILD)/config.*
	@touch $@

-include $(OBJS:.o=.d)

$(BUILD)/firmware/rtc_memory.o: app/rtc_memory.cpp
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) $(FIRMWARE_FLAGS) -c $< -o $@

$(BUILD)/firmware/%.o: ../%.cpp
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) $(FIRMWARE_FLAGS) -c $< -o $@

# The older version with its own headers and today's stand-ins.
$(BUILD)/old/%.o: $(OLD)/%.cpp
	@mkdir -p $(dir $@)
	$(CXX) $(subst -I../,-I$(OLD)/,$(CXXFLAGS)) $(FIRMWARE_FLAGS) -c $< -o $@

$(BUILD)/app-tests/unity.o: vendor/unity/unity.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) $(APP_FLAGS) -fexceptions -c $< -o $@

$(BUILD)/app-tests/%.o: %.cpp
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) $(APP_FLAGS) -c $< -o $@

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
