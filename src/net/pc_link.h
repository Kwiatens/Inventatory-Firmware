// SPDX-FileCopyrightText: 2026 Paweł Kwiatkowski
// SPDX-License-Identifier: GPL-3.0-only

// The scanner's connection to the PC: Wi-Fi, the client, and the task on core 0 that uses both, because a request can
// block for seconds. Nothing here knows about screens, keys or the queue. Every public function is for core 1.
#pragma once

#include "net/inventatory_client.h"
#include "setup/setup_state_store.h"

#include <Arduino.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <freertos/task.h>

#include <atomic>

namespace inventatory_scan {

class PcLink {
 public:
  struct Answer {
    String requestId;
    // False when no signed answer came. Then the rest is empty.
    bool received = false;
    int status = 0;
    String body;
  };

  // What Wi-Fi does while the task is paused.
  enum class WifiInPause { Off, Keep };

  // The store hands out the request numbers.
  explicit PcLink(SetupStateStore& requestNumbers) : requestNumbers_(requestNumbers) {}

  // Before anything else that uses Wi-Fi or its settings in flash.
  void begin(const String& deviceId);

  // The task reads the name and the pairing while it runs. Change them only before start() or in a pause.
  void setDeviceId(const String& deviceId) { config_.deviceId = deviceId; }
  const String& deviceId() const { return config_.deviceId; }
  void setPairing(const ProvisionedSettings& pairing) { pairing_ = pairing; }
  const ProvisionedSettings& pairing() const { return pairing_; }

  // Starts the task, or lets it go on with a new pairing. False when it is not ready in time.
  bool start();

  // One request at a time: false while the last one is open. It is open until its answer was taken.
  bool send(const String& requestId, const String& payload);
  bool requestOpen() const { return requestOpen_; }
  bool takeAnswer(Answer& answer);

  // The task ends what it does and rests until resume(). paused() says when. A search for the PC takes 3 s.
  void requestPause(WifiInPause wifi);
  bool paused() const { return paused_; }
  // Waits for it, with Wi-Fi off. False when it took too long, and then the pause is taken back. The usual limit is
  // longer than a request (0.6 s) and too short to make power off feel stuck.
  bool pauseAndWait(unsigned long timeoutMs = 1000UL);
  void resume();

  // A firmware update uses the connection from core 1, and only in a pause.
  bool postFirmware(const char* path, const String& body, int& status, String& response);
  const char* lastFailure() const { return client_.lastFailure(); }
  // Joins again when needed. True when Wi-Fi is there.
  bool keepWifiInPause();
  void setWifiPowerSave(bool on);

  bool wifiConnected() const;
  int wifiSignal() const;
  // The radio draws current, connected or not.
  bool wifiOn() const { return wifiOn_; }
  // True once each time the task has joined Wi-Fi.
  bool takeWifiJoined() { return wifiJoined_.exchange(false); }

  // While pairing, when there is no task or it rests: tries the Wi-Fi of the new pairing.
  void tryPairing(const ProvisionedSettings& pairing);
  void leaveWifi();

 private:
  bool createTask();
  static void taskEntry(void* context);
  void run();
  void rest();
  void goOn();
  void joinWifi();
  void keepWifiJoined();
  void serveRequest();

  SetupStateStore& requestNumbers_;
  InventatoryClientConfig config_;
  ProvisionedSettings pairing_;
  // Belongs to the task, and to core 1 in a pause.
  InventatoryClient client_;

  std::atomic<TaskHandle_t> task_{nullptr};
  std::atomic_bool taskReleased_{false};
  std::atomic_bool clientTried_{false};
  std::atomic_bool clientReady_{false};
  std::atomic_bool running_{false};

  std::atomic_bool pauseRequested_{false};
  std::atomic_bool wifiOffInPause_{false};
  std::atomic_bool paused_{false};

  std::atomic_bool wifiOn_{false};
  std::atomic_bool wifiJoined_{false};
  // When Wi-Fi was last tried. 0 tries at once.
  std::atomic_ulong lastJoinAt_{0};
  // Only the task uses it: what it saw last.
  bool wifiWasConnected_ = false;

  // Only core 1 uses it.
  bool requestOpen_ = false;
  // Read by core 1 at any time, so atomic. Never freed while the app runs.
  std::atomic<SemaphoreHandle_t> mutex_{nullptr};
  // The mutex guards everything below.
  bool requestWaiting_ = false;
  String requestId_;
  String requestPayload_;
  bool answerWaiting_ = false;
  Answer answer_;
};

}  // namespace inventatory_scan
