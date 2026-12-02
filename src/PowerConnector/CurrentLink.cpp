// "WBMS" hall-effect current/voltage sensor: a WCH CH9141 BLE-UART bridge in front of the
// sensor's own MCU. No pairing, no commands: once subscribed to FFE1 it sends a frame every
// ~2.7 s. Frame, 21 bytes (decoded on the bench 2026-11-29, see README):
//   0..1   B5 5B        start
//   2..3   01 01        frame type / address?
//   8..9   voltage      0.1 V, little-endian (8A 00 = 13.8 V)
//   10..11 |current|    0.1 A, little-endian
//   19     direction    0 = forward, non-zero (A8 seen) = reverse, shown as negative
//   20     checksum     0xFF - (sum of bytes 0..19)
// Little-endian is inferred (2-byte fields from byte 4 put both low bytes where they were
// seen); nothing above 25.5 V or 25.5 A has been seen to confirm the high bytes.

#include "Links.hpp"
#include <esp_now.h>

using namespace Contracts;

static NimBLEUUID SVC_FFE0("0000ffe0-0000-1000-8000-00805f9b34fb");
static NimBLEUUID CH_FFE1("0000ffe1-0000-1000-8000-00805f9b34fb");
static constexpr size_t FRAME_LEN = 21;
static constexpr size_t VOLTAGE_BYTE = 8;
static constexpr size_t CURRENT_BYTE = 10;
static constexpr size_t DIRECTION_BYTE = 19;

bool CurrentLink::discover(NimBLEClient* c) {
  NimBLERemoteService* svc = c->getService(SVC_FFE0);
  notify_ = svc ? svc->getCharacteristic(CH_FFE1) : nullptr;
  return notify_ != nullptr;
}

bool CurrentLink::subscribe() {
  rx_.clear();
  return notify_->canNotify() && notify_->subscribe(true, notifyCallback());
}

void CurrentLink::onData(const uint8_t* data, size_t len) {
  rx_.insert(rx_.end(), data, data + len);
  if (rx_.size() > 256) rx_.clear();   // runaway garbage
  while (rx_.size() >= 2) {
    if (rx_[0] != 0xB5 || rx_[1] != 0x5B) {   // resync to the start bytes
      rx_.erase(rx_.begin());
      continue;
    }
    if (rx_.size() < FRAME_LEN) return;   // wait for the rest
    const uint8_t* f = rx_.data();
    uint8_t sum = 0;
    for (size_t i = 0; i < FRAME_LEN - 1; i++) sum += f[i];
    if ((uint8_t)(0xFF - sum) != f[FRAME_LEN - 1]) {
      rx_.erase(rx_.begin());   // not a frame after all
      continue;
    }
    CurrentPacket p;
    p.type = TYPE_CURRENT;
    p.flags = f[DIRECTION_BYTE];
    int16_t magnitude = (int16_t)(f[CURRENT_BYTE] | (f[CURRENT_BYTE + 1] << 8));
    p.deci_amps = p.flags ? -magnitude : magnitude;
    p.deci_volts = (int16_t)(f[VOLTAGE_BYTE] | (f[VOLTAGE_BYTE + 1] << 8));
    portENTER_CRITICAL(&mux_);
    latest_ = p;
    memcpy(frame_, f, FRAME_LEN);
    portEXIT_CRITICAL(&mux_);
    gotData();
    rx_.erase(rx_.begin(), rx_.begin() + FRAME_LEN);
  }
}

void CurrentLink::publish() {
  CurrentPacket p;
  uint8_t f[FRAME_LEN];
  portENTER_CRITICAL(&mux_);
  p = latest_;
  memcpy(f, frame_, FRAME_LEN);
  portEXIT_CRITICAL(&mux_);
  esp_now_send(Vehicle::POWER_DEST_MAC, (uint8_t*)&p, sizeof(p));
  log("%d.%d V  %s%d.%d A (dir 0x%02X)", p.deci_volts / 10, p.deci_volts % 10,
      p.deci_amps < 0 ? "-" : "", abs(p.deci_amps) / 10, abs(p.deci_amps) % 10, (uint8_t)p.flags);

  // Only partly decoded: print the whole frame when it changes, so new fields and the first
  // high bytes (values above 25.5) show up in the log
  if (memcmp(f, lastPrinted_, FRAME_LEN) != 0) {
    memcpy(lastPrinted_, f, FRAME_LEN);
    char hex[FRAME_LEN * 3 + 1];
    for (size_t i = 0; i < FRAME_LEN; i++) snprintf(hex + i * 3, 4, " %02X", f[i]);
    log("frame:%s", hex);
    if (f[VOLTAGE_BYTE + 1] || f[CURRENT_BYTE + 1])
      log("NOTE: high byte seen (byte 9 = %02X, byte 11 = %02X): check against the display",
          f[VOLTAGE_BYTE + 1], f[CURRENT_BYTE + 1]);
  }
}
