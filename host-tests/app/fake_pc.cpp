// SPDX-FileCopyrightText: 2026 Paweł Kwiatkowski
// SPDX-License-Identifier: GPL-3.0-only

#include "fake_pc.h"

#include "InventatoryScanSecurity.h"

#include <sstream>

using inventatory_scan::deviceRequestMac;
using inventatory_scan::deviceResponseMac;

namespace {

// Keeps NUL bytes, which String(const char*) would cut.
String toString(const std::string& bytes) {
  String text;
  text.reserve(static_cast<unsigned int>(bytes.size()));
  for (const char byte : bytes) text += byte;
  return text;
}

// What stands between two texts, after the first `before`. Empty when either is missing.
std::string between(const std::string& text, const std::string& before, const std::string& after) {
  const auto start = text.find(before);
  if (start == std::string::npos) return {};
  const auto from = start + before.size();
  const auto to = text.find(after, from);
  return to == std::string::npos ? std::string() : text.substr(from, to - from);
}

std::string header(const std::string& request, const std::string& name) {
  return between(request, "\r\n" + name + ": ", "\r\n");
}

std::string member(const std::string& json, const std::string& name) {
  return between(json, "\"" + name + "\":\"", "\"");
}

// A number, up to whatever ends it.
long number(const std::string& json, const std::string& name) {
  const std::string start = "\"" + name + "\":";
  const auto position = json.find(start);
  return position == std::string::npos ? -1 : std::stol(json.substr(position + start.size()));
}

std::string signedNumber(int value) { return (value > 0 ? "+" : "") + std::to_string(value); }

std::vector<FakePc::Booking> eventsOf(const std::string& body) {
  std::vector<FakePc::Booking> events;
  const std::string start = "{\"eventId\":";
  for (auto at = body.find(start); at != std::string::npos; at = body.find(start, at + 1)) {
    const std::string event = body.substr(at);
    events.push_back({member(event, "eventId"), member(event, "type"), member(event, "code"),
                      static_cast<int>(number(event, "value"))});
  }
  return events;
}

}  // namespace

std::FILE* FakePc::requestLog = nullptr;

std::string FakePc::answer(const std::string& request) {
  const std::lock_guard<std::mutex> lock(mutex_);
  if (behaviour_.silent) return {};
  const auto split = request.find("\r\n\r\n");
  if (split == std::string::npos) return {};
  const std::string body = request.substr(split + 4);
  const std::string path = between(request, "POST ", " HTTP/1.1\r\n");
  const std::string counterText = header(request, "X-Inventatory-Counter");
  if (std::stoul(header(request, "Content-Length")) != body.size() || counterText.empty()) return {};
  const std::uint64_t counter = std::stoull(counterText);
  const auto mac = deviceRequestMac(token_.c_str(), "POST", path.c_str(), header(request, "X-Inventatory-Device").c_str(),
                                    counter, toString(body));
  // The real one answers a wrong signature without a signature of its own, which the scanner ignores.
  if (header(request, "X-Inventatory-Mac") != mac.c_str()) return "HTTP/1.1 401 Unauthorized\r\nContent-Length: 0\r\n\r\n";

  if (requestLog != nullptr) std::fprintf(requestLog, "%s %s\n", path.c_str(), body.c_str());
  ++requests_;
  lastBody_ = body;
  int status = behaviour_.refuseWith;
  if (counter <= lastCounter_) status = 409;
  // The name in the header and the one in the body are the same scanner, and it sends four scans at most.
  if (path == "/api/v1/device/sync" &&
      (member(body, "deviceId") != header(request, "X-Inventatory-Device") || eventsOf(body).size() > 4)) {
    status = 400;
  }
  std::string answerBody = "{\"success\":false,\"message\":\"refused\"}";
  if (status == 0) {
    status = 200;
    lastCounter_ = counter;
    answerBody = path == "/api/v1/device/sync" ? answerSync(body, status) : answerFirmware(path, body, status);
  }
  if (status != 200) ++refusals_;
  return behaviour_.loseAnswers ? std::string() : signedAnswer(counter, status, answerBody);
}

std::string FakePc::signedAnswer(std::uint64_t counter, int status, const std::string& body) const {
  const auto mac = deviceResponseMac(token_.c_str(), counter, status, toString(body));
  std::ostringstream out;
  out << "HTTP/1.1 " << status << " X\r\nX-Inventatory-Protocol: 1\r\nX-Inventatory-Counter: " << counter
      << "\r\nX-Inventatory-Mac: " << mac.c_str() << "\r\nContent-Length: " << body.size() << "\r\n\r\n"
      << body;
  return out.str();
}

std::string FakePc::answerSync(const std::string& body, int& status) {
  const std::string acknowledged = between(body, "\"resultAcks\":[\"", "\"]");
  if (!results_.empty() && results_.front().resultId == acknowledged) {
    confirmed_.push_back(acknowledged);
    results_.pop_front();
  }

  std::string acceptedIds;
  std::size_t taken = 0;
  for (const auto& event : eventsOf(body)) {
    if (taken == behaviour_.scansPerRequest || !behaviour_.acceptInstead.empty()) break;
    const auto [known, isNew] = accepted_.emplace(event.eventId, event);
    const Booking& first = known->second;
    if (first.type != event.type || first.code != event.code || first.value != event.value) {
      // Another scan under a known id. Taking it would lose it, so it stops everything behind it.
      if (taken == 0) {
        status = 503;
        return "{\"success\":false,\"message\":\"Device event id is already used by a different scan\"}";
      }
      break;
    }
    ++taken;
    acceptedIds += (acceptedIds.empty() ? "\"" : ",\"") + event.eventId + "\"";
    if (isNew) waiting_.push_back(event);
  }
  if (!behaviour_.acceptInstead.empty()) acceptedIds = "\"" + behaviour_.acceptInstead + "\"";
  if (!behaviour_.delayBooking) bookWaiting();

  const std::string requestId = behaviour_.answerAnotherRequest ? "another-request" : member(body, "requestId");
  std::ostringstream out;
  out << "{\"protocolVersion\":1,\"requestId\":\"" << requestId << "\",\"acceptedEventIds\":[" << acceptedIds
      << "]";
  if (behaviour_.countsResults) out << ",\"pendingCount\":" << waiting_.size() + results_.size();
  out << ",\"pendingSeconds\":0,\"results\":[";
  if (!results_.empty()) {
    const auto& result = results_.front();
    out << "{\"resultId\":\"" << result.resultId << "\",\"eventId\":\"" << result.eventId << "\",\"status\":\""
        << (result.failed ? "failed" : "completed") << "\",\"itemName\":\"" << names_[result.code]
        << "\",\"requestedDelta\":" << result.requested << ",\"appliedDelta\":" << result.applied
        << ",\"quantity\":10,\"message\":\"" << (result.failed ? behaviour_.failMessage : "") << "\"}";
  }
  out << "]";
  const std::string lookupId = member(body, "lookupId");
  if (!lookupId.empty() && behaviour_.knowsLookups) {
    const auto name = names_.find(member(body.substr(body.find("\"lookup\":")), "code"));
    out << ",\"lookupResult\":{\"lookupId\":\"" << lookupId << "\",\"status\":\""
        << (name == names_.end() ? "not_found\"" : "found\",\"itemName\":\"" + name->second + "\"") << "}";
  }
  if (!behaviour_.quickLabels.empty()) {
    out << ",\"quickLabels\":{\"revision\":1,\"presets\":[";
    for (const auto& label : behaviour_.quickLabels) out << (&label == &behaviour_.quickLabels.front() ? "\"" : ",\"") << label << "\"";
    out << "]}";
  }
  const auto print = body.find("\"quickLabelPrint\":");
  if (print != std::string::npos) out << answerPrint(body.substr(print));
  if (behaviour_.offersFirmware) out << ",\"firmwareOffer\":true";
  out << behaviour_.extraJson << "}";
  return out.str();
}

// Prints once per request id. Asking again with the same id only asks how far it is.
std::string FakePc::answerPrint(const std::string& print) {
  const std::string id = member(print, "requestId");
  const int polls = prints_[id]++;
  if (polls == behaviour_.pollsUntilPrinted) {
    const auto& label = behaviour_.quickLabels.at(static_cast<std::size_t>(number(print, "presetIndex")) - 1);
    printed_ += (printed_.empty() ? "" : " ") + label;
  }
  const bool done = polls >= behaviour_.pollsUntilPrinted;
  return ",\"quickLabelPrintResult\":{\"requestId\":\"" + id + "\"," +
         (done ? "\"status\":\"completed\",\"code\":\"\",\"message\":\"Label sent\"}"
               : "\"status\":\"pending\",\"code\":\"queued\",\"message\":\"Label queued; poll with the same requestId\"}");
}

std::string FakePc::answerFirmware(const std::string& path, const std::string& body, int& status) {
  if (path == "/api/v1/device/firmware/offer") {
    if (packagePrefix_.empty()) return "{\"available\":false}";
    std::string hex;
    for (const char byte : packagePrefix_) {
      hex += "0123456789abcdef"[static_cast<unsigned char>(byte) >> 4U];
      hex += "0123456789abcdef"[static_cast<unsigned char>(byte) & 0x0FU];
    }
    return "{\"available\":true,\"package\":\"" + hex + "\"}";
  }
  if (path == "/api/v1/device/firmware/chunk") {
    const auto offset = static_cast<std::size_t>(number(body, "offset"));
    const auto length = static_cast<std::size_t>(number(body, "length"));
    if (offset + length <= image_.size()) return image_.substr(offset, length);
    status = 416;
    return "{\"error\":\"bad_range\"}";
  }
  updateStates_ += (updateStates_.empty() ? "" : " ") + member(body, "state");
  return "{}";
}

void FakePc::book(const Booking& booking) {
  const bool failed = booking.code == behaviour_.failCode;
  auto applied = booking;
  applied.value += booking.value < 0 ? behaviour_.shortBy : -behaviour_.shortBy;
  if (!failed) bookings_.push_back(applied);
  results_.push_back({"result-" + booking.eventId, booking.eventId, booking.code, booking.value,
                      failed ? 0 : applied.value, failed});
}

void FakePc::bookWaiting() {
  for (const auto& booking : waiting_) book(booking);
  waiting_.clear();
}

void FakePc::pairWith(const std::string& token) {
  const std::lock_guard<std::mutex> lock(mutex_);
  token_ = token;
  lastCounter_ = 0;
}

void FakePc::nameItem(const std::string& code, const std::string& name) {
  const std::lock_guard<std::mutex> lock(mutex_);
  names_[code] = name;
}

void FakePc::setLastCounter(std::uint64_t counter) {
  const std::lock_guard<std::mutex> lock(mutex_);
  lastCounter_ = counter;
}

std::vector<FakePc::Booking> FakePc::bookings() const {
  const std::lock_guard<std::mutex> lock(mutex_);
  return bookings_;
}

std::string FakePc::stock() const {
  std::string text;
  for (const auto& booking : bookings()) {
    text += (text.empty() ? "" : " ") + booking.code + ":" + signedNumber(booking.value);
  }
  return text;
}

int FakePc::requests() const {
  const std::lock_guard<std::mutex> lock(mutex_);
  return requests_;
}

int FakePc::refusals() const {
  const std::lock_guard<std::mutex> lock(mutex_);
  return refusals_;
}

std::uint64_t FakePc::lastCounter() const {
  const std::lock_guard<std::mutex> lock(mutex_);
  return lastCounter_;
}

std::string FakePc::lastBody() const {
  const std::lock_guard<std::mutex> lock(mutex_);
  return lastBody_;
}

std::vector<std::string> FakePc::confirmedResults() const {
  const std::lock_guard<std::mutex> lock(mutex_);
  return confirmed_;
}

std::size_t FakePc::unconfirmedResults() const {
  const std::lock_guard<std::mutex> lock(mutex_);
  return results_.size();
}

std::string FakePc::printed() const {
  const std::lock_guard<std::mutex> lock(mutex_);
  return printed_;
}

std::string FakePc::updateStates() const {
  const std::lock_guard<std::mutex> lock(mutex_);
  return updateStates_;
}

void FakePc::serveFirmware(std::string prefix, std::string image) {
  const std::lock_guard<std::mutex> lock(mutex_);
  packagePrefix_ = std::move(prefix);
  image_ = std::move(image);
  behaviour_.offersFirmware = !packagePrefix_.empty();
}

void FakePc::damageHeader(std::size_t position) {
  const std::lock_guard<std::mutex> lock(mutex_);
  packagePrefix_.at(position) ^= 1;
}

void FakePc::damageImage(std::size_t position) {
  const std::lock_guard<std::mutex> lock(mutex_);
  image_.at(position) ^= 1;
}
