// SPDX-FileCopyrightText: 2026 Paweł Kwiatkowski
// SPDX-License-Identifier: GPL-3.0-only

// Inventatory on the PC, as strict as the real one: signed answers, no request number twice, every event id
// booked once, and a result repeated until the scanner confirms it. It answers from the network core, so
// everything here is guarded.
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <deque>
#include <map>
#include <mutex>
#include <string>
#include <vector>

class FakePc {
 public:
  // One change of stock.
  struct Booking {
    std::string eventId;
    std::string type;
    std::string code;
    int value = 0;
  };

  // How the PC behaves from now on. Tests change it with set().
  struct Behaviour {
    // 0 answers normally, anything else refuses the whole request with this signed status.
    int refuseWith = 0;
    // The request arrives and counts, but the answer is lost on the way back.
    bool loseAnswers = false;
    // Neither takes the request nor answers.
    bool silent = false;
    // Takes at most this many scans of a request.
    std::size_t scansPerRequest = 4;
    // Says it took this event instead of the ones it was sent.
    std::string acceptInstead;
    // Answers as if to another request.
    bool answerAnotherRequest = false;
    // Takes the scans but does not book them yet, as when Inventatory is busy saving.
    bool delayBooking = false;
    // Books scans of this code as failed, with this message.
    std::string failCode;
    std::string failMessage = "Not enough stock";
    // Takes this many fewer than asked for, as when somebody changed the stock in between.
    int shortBy = 0;
    bool offersFirmware = false;
    // Labels the scanner may print. An older Inventatory has none and leaves them out of its answer.
    std::vector<std::string> quickLabels;
    // The printer needs this many polls before it is done.
    int pollsUntilPrinted = 1;
    // False for an older Inventatory, which does not say how many results it still has.
    bool countsResults = true;
    // False for a PC that says nothing when the scanner asks for the name of a part.
    bool knowsLookups = true;
    // Extra JSON members for the answer, starting with a comma.
    std::string extraJson;
  };

  explicit FakePc(std::string token) : token_(std::move(token)) {}

  // Path and body of every request with a good signature go here when set.
  static std::FILE* requestLog;

  // The raw HTTP answer to a raw HTTP request. Empty: no answer.
  std::string answer(const std::string& request);

  template <typename Change>
  void set(Change change) {
    const std::lock_guard<std::mutex> lock(mutex_);
    change(behaviour_);
  }

  void pairWith(const std::string& token);
  void nameItem(const std::string& code, const std::string& name);
  // The request number below which everything counts as repeated.
  void setLastCounter(std::uint64_t counter);

  // What happened to stock, oldest first.
  std::vector<Booking> bookings() const;
  // "1234:+1 0042:-5", in the order of booking.
  std::string stock() const;
  int requests() const;
  int refusals() const;
  std::uint64_t lastCounter() const;
  std::string lastBody() const;
  std::vector<std::string> confirmedResults() const;
  std::size_t unconfirmedResults() const;
  // Every label that came out of the printer, as "Resistors Capacitors".
  std::string printed() const;
  // The states the scanner reported for an update, in order, as "installing installed".
  std::string updateStates() const;

  // The package it serves: 320 bytes of signed header, and the image.
  void serveFirmware(std::string prefix, std::string image);
  // Changes one byte of it.
  void damageHeader(std::size_t position);
  void damageImage(std::size_t position);

 private:
  struct Result {
    std::string resultId;
    std::string eventId;
    std::string code;
    int requested = 0;
    int applied = 0;
    bool failed = false;
  };

  std::string signedAnswer(std::uint64_t counter, int status, const std::string& body) const;
  std::string answerSync(const std::string& body, int& status);
  std::string answerPrint(const std::string& print);
  std::string answerFirmware(const std::string& path, const std::string& body, int& status);
  void book(const Booking& booking);
  void bookWaiting();

  mutable std::mutex mutex_;
  std::string token_;
  Behaviour behaviour_;
  std::uint64_t lastCounter_ = 0;
  int requests_ = 0;
  int refusals_ = 0;
  std::string lastBody_;
  // Every event it ever accepted. The real PC never deletes these.
  std::map<std::string, Booking> accepted_;
  std::deque<Booking> waiting_;
  std::vector<Booking> bookings_;
  std::deque<Result> results_;
  std::vector<std::string> confirmed_;
  std::map<std::string, std::string> names_;
  // Polls per print request.
  std::map<std::string, int> prints_;
  std::string printed_;
  std::string packagePrefix_;
  std::string image_;
  std::string updateStates_;
};
