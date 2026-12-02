// JBD / Xiaoxiang BMS, as in BmsConnector.
// Service FF00: notify FF01, write FF02. Basic info request DD A5 03 00 FF FD 77 every second;
// reply DD <cmd> <status> <len> <payload:len> <checksum:2> 77,
// checksum = 0x10000 - sum(status, len, payload).
// Basic-info payload: 0..1 pack voltage (0.01 V), 2..3 current (0.01 A, signed), 4..5 remaining
// (0.01 Ah), 19 SOC, 22 NTC count, 23..24 first temperature (0.1 K). All big-endian.

#include "Links.hpp"
#include <esp_now.h>
#include <algorithm>

using namespace Contracts;

static NimBLEUUID SVC_FF00("0000ff00-0000-1000-8000-00805f9b34fb");
static NimBLEUUID CH_FF01("0000ff01-0000-1000-8000-00805f9b34fb");
static NimBLEUUID CH_FF02("0000ff02-0000-1000-8000-00805f9b34fb");
static const uint32_t POLL_MS = 1000;
static const size_t FRAME_OVERHEAD = 7;

bool BmsLink::discover(NimBLEClient* c) {
  NimBLERemoteService* svc = c->getService(SVC_FF00);
  notify_ = svc ? svc->getCharacteristic(CH_FF01) : nullptr;
  write_ = svc ? svc->getCharacteristic(CH_FF02) : nullptr;
  return notify_ && write_;
}

bool BmsLink::subscribe() {
  rx_.clear();
  return notify_->canNotify() && notify_->subscribe(true, notifyCallback());
}

void BmsLink::onReady(uint32_t now) {
  lastPollMs_ = 0;
}

void BmsLink::onTick(uint32_t now) {
  if (now - lastPollMs_ < POLL_MS) return;
  lastPollMs_ = now;
  static const uint8_t cmd[] = {0xDD, 0xA5, 0x03, 0x00, 0xFF, 0xFD, 0x77};
  write_->writeValue(cmd, sizeof(cmd), !write_->canWriteNoResponse());
}

static bool jbdChecksumOk(const uint8_t* f, size_t len) {
  uint16_t sum = 0;
  for (size_t i = 2; i < len - 3; i++) sum += f[i];
  return ((uint16_t(f[len - 3]) << 8) | f[len - 2]) == (uint16_t)(0x10000 - sum);
}

void BmsLink::onData(const uint8_t* data, size_t len) {
  rx_.insert(rx_.end(), data, data + len);
  if (rx_.size() > 512) rx_.clear();   // runaway garbage
  while (true) {
    rx_.erase(rx_.begin(), std::find(rx_.begin(), rx_.end(), 0xDD));   // junk before the start
    if (rx_.size() < 4) return;
    size_t frameLen = rx_[3] + FRAME_OVERHEAD;
    if (rx_.size() < frameLen) return;   // wait for more

    const uint8_t* f = rx_.data();
    if (f[frameLen - 1] != 0x77 || !jbdChecksumOk(f, frameLen)) {
      rx_.erase(rx_.begin());   // not a frame after all: look for the next DD
      continue;
    }
    const uint8_t* pl = f + 4;
    if (f[1] == 0x03 && f[2] == 0x00 && f[3] >= 25) {
      BmsPacket p;
      p.type = TYPE_BMS;
      p.volts = (int16_t)((uint16_t(pl[0]) << 8) | pl[1]);
      p.amps = (int16_t)((uint16_t(pl[2]) << 8) | pl[3]);
      p.remaining = (int16_t)((uint16_t(pl[4]) << 8) | pl[5]);
      p.soc_percent = pl[19];
      p.temp = pl[22] > 0 ? (int16_t)(((uint16_t(pl[23]) << 8) | pl[24]) - 2731) : 0;   // 0.1 K -> 0.1 °C
      portENTER_CRITICAL(&mux_);
      latest_ = p;
      portEXIT_CRITICAL(&mux_);
      gotData();
    }
    rx_.erase(rx_.begin(), rx_.begin() + frameLen);
  }
}

void BmsLink::publish() {
  BmsPacket p;
  portENTER_CRITICAL(&mux_);
  p = latest_;
  portEXIT_CRITICAL(&mux_);
  esp_now_send(Vehicle::BMS_DEST_MAC, (uint8_t*)&p, sizeof(p));
  log("%d.%02d V  %s%d.%02d A  SOC %d%%  %d.%02d Ah  %d.%d C", p.volts / 100, abs(p.volts % 100),
      p.amps < 0 ? "-" : "", abs(p.amps) / 100, abs(p.amps) % 100, p.soc_percent,
      p.remaining / 100, abs(p.remaining % 100), p.temp / 10, abs(p.temp % 10));
}
