#include "Links.hpp"
#include <stdarg.h>

void BleLink::log(const char* fmt, ...) {
  char buf[160];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(buf, sizeof(buf), fmt, ap);
  va_end(ap);
  Serial.printf("[%s] %s\n", name_, buf);
}

void BleLink::startConnect(uint32_t now) {
  if (!client_) {
    client_ = NimBLEDevice::createClient();
    client_->setConnectionParams(24, 40, 0, 2000);
    client_->setConnectTimeout(CONNECT_TIMEOUT_MS);
  }
  uint8_t type = tryRandom_ ? BLE_ADDR_RANDOM : BLE_ADDR_PUBLIC;
  if (!optional_ || failures_ == 0) log("connecting to %s (%s)", mac_, tryRandom_ ? "random" : "public");
  NimBLEAddress addr(std::string(mac_), type);
  // Asynchronous, so the other links and ESP-NOW keep going while it connects
  if (client_->connect(addr, true, true, false)) {
    state_ = State::Connecting;
    stateSinceMs_ = now;
  } else {
    fail(now, "connect refused by the BLE stack");
  }
}

// Link is up: encrypt if needed, find the characteristics, subscribe
void BleLink::setUp(uint32_t now) {
  if (needsEncryption() && !client_->secureConnection()) {
    fail(now, "encryption failed (no bond yet? put the device in pairing mode)");
    return;
  }
  if (!discover(client_)) {
    fail(now, "service or characteristics not found");
    return;
  }
  hasData_ = false;
  if (!subscribe()) {
    fail(now, "subscribe failed");
    return;
  }
  typeKnown_ = true;
  failures_ = 0;
  lastDataMs_ = now;   // give the first data staleMs()
  state_ = State::Ready;
  stateSinceMs_ = now;
  log("ready");
  onReady(now);
}

void BleLink::loop(uint32_t now) {
  switch (state_) {
    case State::Idle:
      break;

    case State::Connecting:
      if (client_->isConnected()) {
        setUp(now);
      } else if (now - stateSinceMs_ > CONNECT_TIMEOUT_MS + 2000) {
        if (!typeKnown_) tryRandom_ = !tryRandom_;
        fail(now, "not found (off, out of range, or a phone app is connected)");
      }
      break;

    case State::Ready:
      if (!client_->isConnected()) {
        fail(now, "disconnected");
      } else if (now - lastDataMs_ > staleMs()) {
        fail(now, "no data, reconnecting");
      } else {
        onTick(now);
      }
      break;
  }
}

void BleLink::fail(uint32_t now, const char* why) {
  if (client_ && client_->isConnected()) client_->disconnect();
  failures_++;
  // An absent optional device would fill the log: report the first failure and then every 20th
  if (!optional_ || failures_ == 1 || failures_ % 20 == 0) log("%s (failure %lu)", why, (unsigned long)failures_);
  nextAttemptMs_ = now + (optional_ ? OPTIONAL_RETRY_MS : RETRY_MS);
  state_ = State::Idle;
  stateSinceMs_ = now;
}

void BleLink::publishIfFresh(uint32_t now) {
  if (hasData_ && now - lastDataMs_ <= staleMs()) publish();
}
