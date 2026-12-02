// ALLPOWERS power station (R600). Protocol from github.com/dedalodaelus/esphome-allpowers-ble
// (MIT, docs/protocol.md), based on madninjaskillz/allpowers-ble; checked on the R600 2026-11-29.
// No pairing. Service FFF0: notify FFF1, write FFF2.
//   Request  A5 65 B1 00 01 06 01 00 00 00 00 00   starts/refreshes the status stream
//   Frame    A5 65 .. .. .. LL CC [LL bytes] XX     LL payload length, CC command,
//                                                  XX = XOR of all bytes before it
//   CC 01 status: 7 outputs (bit0 DC, bit1 AC, bit4 light), 8 SOC %, 9..10 input W,
//                 11..12 output W, 13..14 remaining minutes (big-endian)
//   CC 03 settings (ignored)
// The station sends both about once a second and is reported to drop the link after ~10 min.

#include "Links.hpp"
#include <esp_now.h>

using namespace Contracts;

static NimBLEUUID SVC_FFF0("0000fff0-0000-1000-8000-00805f9b34fb");
static NimBLEUUID CH_FFF1("0000fff1-0000-1000-8000-00805f9b34fb");
static NimBLEUUID CH_FFF2("0000fff2-0000-1000-8000-00805f9b34fb");
static const uint32_t REQUEST_MS = 20000;

bool PowerStationLink::discover(NimBLEClient* c) {
  NimBLERemoteService* svc = c->getService(SVC_FFF0);
  notify_ = svc ? svc->getCharacteristic(CH_FFF1) : nullptr;
  write_ = svc ? svc->getCharacteristic(CH_FFF2) : nullptr;
  return notify_ && write_;
}

bool PowerStationLink::subscribe() {
  rx_.clear();
  hasStatus_ = false;
  return notify_->canNotify() && notify_->subscribe(true, notifyCallback());
}

void PowerStationLink::request() {
  static const uint8_t req[] = {0xA5, 0x65, 0xB1, 0x00, 0x01, 0x06, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00};
  write_->writeValue(req, sizeof(req), !write_->canWriteNoResponse());
}

void PowerStationLink::onReady(uint32_t now) {
  request();
  lastRequestMs_ = now;
}

void PowerStationLink::onTick(uint32_t now) {
  if (now - lastRequestMs_ < REQUEST_MS) return;
  lastRequestMs_ = now;
  request();
}

static uint16_t be16(const uint8_t* p) { return (uint16_t(p[0]) << 8) | p[1]; }

void PowerStationLink::onData(const uint8_t* data, size_t len) {
  rx_.insert(rx_.end(), data, data + len);
  if (rx_.size() > 512) rx_.clear();   // runaway garbage
  while (rx_.size() >= 2) {
    if (rx_[0] != 0xA5 || rx_[1] != 0x65) {   // resync to the start bytes
      rx_.erase(rx_.begin());
      continue;
    }
    if (rx_.size() < 8) return;
    size_t frameLen = 8 + rx_[5];
    if (rx_.size() < frameLen) return;
    const uint8_t* f = rx_.data();
    uint8_t x = 0;
    for (size_t i = 0; i < frameLen; i++) x ^= f[i];
    if (x != 0) {
      rx_.erase(rx_.begin());   // not a frame after all
      continue;
    }
    if (f[6] == 0x01 && frameLen >= 16 && f[8] <= 100) {
      PowerStationPacket p;
      p.type = TYPE_POWER_STATION;
      p.outputs = f[7] & (PS_OUT_DC | PS_OUT_AC | PS_OUT_LIGHT);
      p.soc_percent = f[8];
      p.input_w = (int16_t)be16(f + 9);
      p.output_w = (int16_t)be16(f + 11);
      p.remaining_min = (int16_t)be16(f + 13);
      portENTER_CRITICAL(&mux_);
      latest_ = p;
      portEXIT_CRITICAL(&mux_);
      hasStatus_ = true;
    }
    gotData();   // any valid frame proves the link is alive
    rx_.erase(rx_.begin(), rx_.begin() + frameLen);
  }
}

void PowerStationLink::publish() {
  if (!hasStatus_) return;
  PowerStationPacket p;
  portENTER_CRITICAL(&mux_);
  p = latest_;
  portEXIT_CRITICAL(&mux_);
  esp_now_send(Vehicle::POWER_DEST_MAC, (uint8_t*)&p, sizeof(p));
  log("%d%%  in %d W  out %d W  %d min  AC %s DC %s light %s", p.soc_percent, p.input_w, p.output_w,
      p.remaining_min, (p.outputs & PS_OUT_AC) ? "on" : "off", (p.outputs & PS_OUT_DC) ? "on" : "off",
      (p.outputs & PS_OUT_LIGHT) ? "on" : "off");
}
