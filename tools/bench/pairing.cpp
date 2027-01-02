// Inventatory Scan R1
// Pairs a scanner with the Bluetooth code of Inventatory, for tools/bench/pairing.py.
//
// SPDX-FileCopyrightText: 2026 Paweł Kwiatkowski
// SPDX-License-Identifier: GPL-3.0-only

// Reads the Wi-Fi name, its password, the token and the code on the scanner's screen from stdin, one in each line.
#include "platform/scanner/BleProvisioningService.h"

#include <chrono>
#include <iostream>
#include <string>
#include <thread>

int main() {
  inventatory::BleProvisioningRequest request;
  std::getline(std::cin, request.wifiSsid);
  std::getline(std::cin, request.wifiPassword);
  std::getline(std::cin, request.deviceToken);
  std::getline(std::cin, request.pairingCode);
  inventatory::BleProvisioningService service;
  const auto began = std::chrono::steady_clock::now();
  const auto seconds = [&] { return std::chrono::duration<double>(std::chrono::steady_clock::now() - began).count(); };
  service.startDiscovery();
  while (service.devices().empty()) {
    if (seconds() > 30) {
      std::cout << "no scanner found\n";
      return 2;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
  }
  request.address = service.devices().front().address;
  std::cout << "found after " << seconds() << " s\n" << std::flush;
  service.stopDiscovery();
  std::string error;
  const auto outcome = service.provision(request, error);
  std::cout << (outcome == inventatory::BleProvisioningOutcome::Succeeded ? "paired" : "not paired: " + error) << " after "
            << seconds() << " s\n";
  return outcome == inventatory::BleProvisioningOutcome::Succeeded ? 0 : 1;
}
