// SPDX-FileCopyrightText: 2026 Paweł Kwiatkowski
// SPDX-License-Identifier: GPL-3.0-only

// PcLink without the rest of the firmware: what core 1 may rely on when it sends, pauses and goes on.
#include "app_test.h"
#include "fake_pc.h"

#include "WiFi.h"
#include "config/config.h"
#include "host_freertos.h"
#include "host_tasks.h"
#include "hostnet.h"
#include "net/pc_link.h"
#include "setup/setup_state_store.h"

#include <atomic>
#include <string>

using namespace inventatory_scan;

namespace {

constexpr char kToken[] = "000102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f";
constexpr char kNewToken[] = "ffeeddccbbaa99887766554433221100ffeeddccbbaa99887766554433221100";
constexpr char kName[] = "Inventatory-SCANNER-R1";
constexpr unsigned long kAnswerMs = 100;

// A paired scanner in Wi-Fi range, and the PC.
struct Setting {
  Setting() : pc(kToken) {
    host_nvs::reset();
    resetHostNetwork();
    hostRtosFaults() = {};
    WiFi.disconnect(true);
    hostNetwork().answerAfterMs = kAnswerMs;
    hostNetwork().responder = [this](const std::string& request) { return pc.answer(request); };
    pairing.wifiSsid = hostNetwork().ssid.c_str();
    pairing.wifiPassword = hostNetwork().password.c_str();
    pairing.deviceToken = kToken;
    TEST_ASSERT_TRUE(store.begin() && store.save(pairing) && store.open(pairing));
    link.begin(kName);
    link.setPairing(pairing);
  }
  ~Setting() { host_tasks::reset(); }

  void startAndConnect() {
    TEST_ASSERT_TRUE(link.start());
    // The client does not look for the PC any earlier.
    host_tasks::sleep(ENDPOINT_RESOLVE_RETRY_INTERVAL_MS);
    TEST_ASSERT_TRUE(link.wifiConnected());
  }
  bool send(const std::string& id) {
    const std::string body = "{\"requestId\":\"" + id + "\",\"deviceId\":\"" + link.deviceId().c_str() + "\"}";
    return link.send(id.c_str(), body.c_str());
  }
  // Sends, waits, and says whether the PC answered this request.
  bool exchange(const std::string& id) {
    if (!send(id)) return false;
    host_tasks::sleep(3 * kAnswerMs);
    PcLink::Answer answer;
    return link.takeAnswer(answer) && answer.received && answer.status == 200 && answer.requestId == String(id.c_str());
  }

  FakePc pc;
  SetupStateStore store;
  ProvisionedSettings pairing;
  PcLink link{store};
};

}  // namespace

APP_TEST(test_app_wifi_is_awake_only_while_the_pc_answers) {
  std::atomic<bool> answers{true};
  std::atomic<bool> slept{false};
  Setting setting;
  hostNetwork().responder = [&](const std::string& request) {
    if (WiFi.sleeping()) slept = true;
    return answers ? setting.pc.answer(request) : std::string();
  };
  setting.startAndConnect();
  TEST_ASSERT_TRUE(WiFi.sleeping());
  for (const bool now : {true, false}) {
    answers = now;
    TEST_ASSERT_EQUAL(now, setting.exchange(now ? "one" : "two"));
    TEST_ASSERT_FALSE(slept);
    host_tasks::sleep(5000);
    TEST_ASSERT_TRUE(WiFi.sleeping());
  }
}

APP_TEST(test_link_sends_one_request_at_a_time) {
  Setting it;
  it.startAndConnect();
  PcLink::Answer answer;
  TEST_ASSERT_FALSE(it.link.takeAnswer(answer));
  TEST_ASSERT_TRUE(it.send("one"));
  TEST_ASSERT_TRUE(it.link.requestOpen());
  // Not sent yet, on its way, and answered but not taken.
  for (int step = 0; step < 3; ++step) {
    TEST_ASSERT_FALSE(it.send("two"));
    host_tasks::sleep(kAnswerMs);
  }
  TEST_ASSERT_TRUE(it.link.takeAnswer(answer));
  TEST_ASSERT_EQUAL_STRING("one", answer.requestId.c_str());
  TEST_ASSERT_TRUE(answer.received);
  TEST_ASSERT_FALSE(it.link.takeAnswer(answer));
  TEST_ASSERT_FALSE(it.link.requestOpen());
  TEST_ASSERT_TRUE(it.exchange("two"));
  TEST_ASSERT_EQUAL_INT(2, it.pc.requests());
}

APP_TEST(test_link_answers_although_the_pc_is_silent) {
  Setting it;
  it.startAndConnect();
  it.pc.set([](FakePc::Behaviour& pc) { pc.silent = true; });
  TEST_ASSERT_TRUE(it.send("one"));
  host_tasks::sleep(1000);
  PcLink::Answer answer;
  TEST_ASSERT_TRUE(it.link.takeAnswer(answer));
  TEST_ASSERT_FALSE(answer.received);
  TEST_ASSERT_EQUAL_INT(0, answer.status);
  TEST_ASSERT_EQUAL_STRING("", answer.body.c_str());
}

// Core 1 uses the connection as soon as paused() is true. An old "yes" would let both cores use it at once.
APP_TEST(test_link_a_pause_is_not_answered_by_the_one_before) {
  Setting it;
  it.startAndConnect();
  it.link.requestPause(PcLink::WifiInPause::Off);
  TEST_ASSERT_FALSE(it.link.paused());
  host_tasks::sleep(50);
  TEST_ASSERT_TRUE(it.link.paused());
  it.link.resume();
  it.link.requestPause(PcLink::WifiInPause::Keep);
  TEST_ASSERT_FALSE(it.link.paused());
  host_tasks::sleep(50);
  TEST_ASSERT_TRUE(it.link.paused());
}

APP_TEST(test_link_waits_for_a_running_request_before_it_rests) {
  Setting it;
  it.startAndConnect();
  TEST_ASSERT_TRUE(it.send("one"));
  host_tasks::sleep(20);
  TEST_ASSERT_TRUE(it.link.pauseAndWait());
  TEST_ASSERT_TRUE(it.link.paused());
  // Its answer is there, and nothing more happens until resume().
  PcLink::Answer answer;
  TEST_ASSERT_TRUE(it.link.takeAnswer(answer));
  TEST_ASSERT_TRUE(answer.received);
  TEST_ASSERT_TRUE(it.send("two"));
  host_tasks::sleep(60000);
  TEST_ASSERT_FALSE(it.link.takeAnswer(answer));
  TEST_ASSERT_EQUAL_INT(1, it.pc.requests());
  it.link.resume();
  host_tasks::sleep(1000);
  TEST_ASSERT_TRUE(it.link.takeAnswer(answer));
  TEST_ASSERT_EQUAL_STRING("two", answer.requestId.c_str());
}

APP_TEST(test_link_a_pause_that_takes_too_long_is_taken_back) {
  Setting it;
  it.startAndConnect();
  // The search for a PC that is not there.
  hostNetwork().mdnsFindsServer = false;
  hostNetwork().mdnsTakesMs = 3000;
  host_tasks::sleep(ENDPOINT_RESOLVE_RETRY_INTERVAL_MS);
  TEST_ASSERT_TRUE(it.send("one"));
  host_tasks::sleep(20);
  const auto asked = host_tasks::now();
  TEST_ASSERT_FALSE(it.link.pauseAndWait());
  TEST_ASSERT_EQUAL_UINT32(1000, host_tasks::now() - asked);
  host_tasks::sleep(4000);
  TEST_ASSERT_FALSE(it.link.paused());
  TEST_ASSERT_TRUE(it.link.wifiConnected());
  // With more time it works.
  PcLink::Answer answer;
  TEST_ASSERT_TRUE(it.link.takeAnswer(answer));
  TEST_ASSERT_TRUE(it.send("two"));
  host_tasks::sleep(20);
  TEST_ASSERT_TRUE(it.link.pauseAndWait(6000));
  TEST_ASSERT_FALSE(it.link.wifiConnected());
}

// An update has asked for its pause when somebody powers the scanner off, and that gives up.
APP_TEST(test_link_a_pause_taken_back_leaves_the_one_before) {
  Setting it;
  it.startAndConnect();
  hostNetwork().mdnsFindsServer = false;
  hostNetwork().mdnsTakesMs = 3000;
  host_tasks::sleep(ENDPOINT_RESOLVE_RETRY_INTERVAL_MS);
  TEST_ASSERT_TRUE(it.send("one"));
  host_tasks::sleep(20);
  it.link.requestPause(PcLink::WifiInPause::Keep);
  TEST_ASSERT_FALSE(it.link.pauseAndWait());
  host_tasks::sleep(4000);
  TEST_ASSERT_TRUE(it.link.paused());
  TEST_ASSERT_TRUE(it.link.wifiConnected());
}

APP_TEST(test_link_turns_wifi_off_or_keeps_it) {
  Setting it;
  it.startAndConnect();
  TEST_ASSERT_TRUE(it.link.wifiOn());
  it.link.requestPause(PcLink::WifiInPause::Keep);
  host_tasks::sleep(50);
  TEST_ASSERT_TRUE(it.link.wifiConnected() && it.link.wifiOn());
  // Standby right after an update.
  it.link.requestPause(PcLink::WifiInPause::Off);
  host_tasks::sleep(50);
  TEST_ASSERT_EQUAL_INT(WIFI_OFF, WiFi.getMode());
  TEST_ASSERT_FALSE(it.link.wifiOn());
  // An update that was asked for in standby joins by itself.
  it.link.requestPause(PcLink::WifiInPause::Keep);
  host_tasks::sleep(50);
  TEST_ASSERT_TRUE(it.link.paused());
  TEST_ASSERT_FALSE(it.link.keepWifiInPause());
  host_tasks::sleep(3000);
  TEST_ASSERT_TRUE(it.link.keepWifiInPause());
}

APP_TEST(test_link_lets_an_update_use_the_connection_only_in_a_pause) {
  Setting it;
  it.startAndConnect();
  const auto ask = [&] {
    int status = 0;
    String answer;
    return it.link.postFirmware("/api/v1/device/firmware/offer", "{}", status, answer) && status == 200;
  };
  TEST_ASSERT_FALSE(ask());
  it.link.requestPause(PcLink::WifiInPause::Keep);
  TEST_ASSERT_FALSE(ask());
  host_tasks::sleep(50);
  TEST_ASSERT_TRUE(ask());
  // At once, although the task has not looked yet.
  it.link.resume();
  TEST_ASSERT_FALSE(ask());
  TEST_ASSERT_EQUAL_INT(1, it.pc.requests());
}

APP_TEST(test_link_joins_wifi_again_after_every_pause) {
  // How long the scanner is awake in between. The task looks every 10 ms, so it may never see that.
  for (const unsigned long awake : {0UL, 5UL, 10UL, 500UL}) {
    Setting it;
    it.startAndConnect();
    it.link.requestPause(PcLink::WifiInPause::Off);
    host_tasks::sleep(1000);
    it.link.resume();
    host_tasks::sleep(awake);
    it.link.requestPause(PcLink::WifiInPause::Off);
    host_tasks::sleep(awake);
    it.link.resume();
    host_tasks::sleep(1000);
    TEST_ASSERT_TRUE_MESSAGE(it.exchange("one"), std::to_string(awake).c_str());
    TEST_ASSERT_TRUE_MESSAGE(it.link.wifiOn(), std::to_string(awake).c_str());
  }
}

APP_TEST(test_link_uses_the_new_name_and_pairing_after_a_pause) {
  Setting it;
  it.startAndConnect();
  TEST_ASSERT_TRUE(it.link.pauseAndWait());
  it.link.setDeviceId("another-name");
  it.pc.pairWith(kNewToken);
  it.pairing.deviceToken = kNewToken;
  it.link.tryPairing(it.pairing);
  host_tasks::sleep(1000);
  TEST_ASSERT_TRUE(it.link.wifiConnected());
  TEST_ASSERT_TRUE(it.link.start());
  TEST_ASSERT_TRUE(it.exchange("one"));
  TEST_ASSERT_TRUE(it.pc.lastBody().find("another-name") != std::string::npos);
}

// The app syncs at once after it, so it must not repeat.
APP_TEST(test_link_says_once_that_wifi_was_joined) {
  Setting it;
  it.startAndConnect();
  TEST_ASSERT_TRUE(it.link.takeWifiJoined());
  host_tasks::sleep(20000);
  TEST_ASSERT_FALSE(it.link.takeWifiJoined());
  hostNetwork().accessPointUp = false;
  host_tasks::sleep(1000);
  TEST_ASSERT_FALSE(it.link.wifiConnected());
  hostNetwork().accessPointUp = true;
  host_tasks::sleep(WIFI_RECONNECT_INTERVAL_MS + 1000);
  TEST_ASSERT_TRUE(it.link.takeWifiJoined());
  TEST_ASSERT_FALSE(it.link.takeWifiJoined());
  // After an update too, although Wi-Fi stayed on. The next request goes out because of it.
  it.link.requestPause(PcLink::WifiInPause::Keep);
  host_tasks::sleep(50);
  it.link.resume();
  host_tasks::sleep(50);
  TEST_ASSERT_TRUE(it.link.takeWifiJoined());
}

APP_TEST(test_link_can_start_later_when_there_was_no_task) {
  Setting it;
  hostRtosFaults().failNextTask = true;
  TEST_ASSERT_FALSE(it.link.start());
  TEST_ASSERT_FALSE(it.send("one"));
  // Nobody is there to answer, so nobody has to wait.
  TEST_ASSERT_TRUE(it.link.pauseAndWait());
  it.startAndConnect();
  TEST_ASSERT_TRUE(it.exchange("one"));
}
