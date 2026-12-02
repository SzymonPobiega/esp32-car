#pragma once
// One BLE link per device. BleLink holds what every device shares (connect, discover,
// subscribe, retry, staleness); each device class adds its GATT layout, start-up writes,
// frame parser and ESP-NOW packet.

#include <Arduino.h>
#include <NimBLEDevice.h>
#include <vector>
#include "ContractsInclude.hpp"

static constexpr uint32_t CONNECT_TIMEOUT_MS = 10000;
static constexpr uint32_t RETRY_MS = 5000;             // after a failed or lost link
static constexpr uint32_t OPTIONAL_RETRY_MS = 30000;   // optional devices are often absent

class BleLink {
public:
  BleLink(const char* name, const char* mac, bool optional) : name_(name), mac_(mac), optional_(optional) {}
  virtual ~BleLink() = default;

  const char* name() const { return name_; }
  bool optional() const { return optional_; }
  bool configured() const { return mac_ && mac_[0]; }
  bool connected() const { return state_ == State::Ready; }
  bool connecting() const { return state_ == State::Connecting; }
  bool holdsLink() const { return state_ != State::Idle; }
  bool dueForAttempt(uint32_t now) const { return state_ == State::Idle && (int32_t)(now - nextAttemptMs_) >= 0; }

  // Called by the scheduler when this link may start connecting (one link at a time)
  void startConnect(uint32_t now);
  // Every loop; drives the state machine
  void loop(uint32_t now);
  // Once a second: send the latest packet over ESP-NOW if the data is fresh
  void publishIfFresh(uint32_t now);

protected:
  // ---- per device ----
  // Find the characteristics on the connected client; false = wrong device / layout
  virtual bool discover(NimBLEClient* c) = 0;
  // Subscribe to notifications (use notifyCallback()); false = failed
  virtual bool subscribe() = 0;
  // Link is up: start-up writes (status request, filters, ...)
  virtual void onReady(uint32_t now) {}
  // Every loop while connected: periodic requests, staged writes
  virtual void onTick(uint32_t now) {}
  // Raw notification bytes (BLE host task!)
  virtual void onData(const uint8_t* data, size_t len) = 0;
  // Send the latest packet (loop task)
  virtual void publish() = 0;
  // Needs an encrypted (bonded) link before subscribing
  virtual bool needsEncryption() const { return false; }
  // No valid data for this long while connected: reconnect
  virtual uint32_t staleMs() const { return 8000; }

  // Parsers call this for every valid frame / reading (BLE host task)
  void gotData() { lastDataMs_ = millis(); hasData_ = true; }
  NimBLEClient* client() { return client_; }
  std::function<void(NimBLERemoteCharacteristic*, uint8_t*, size_t, bool)> notifyCallback() {
    return [this](NimBLERemoteCharacteristic*, uint8_t* d, size_t n, bool) { onData(d, n); };
  }
  void log(const char* fmt, ...);

  portMUX_TYPE mux_ = portMUX_INITIALIZER_UNLOCKED;   // guards each device's latest packet

private:
  enum class State { Idle, Connecting, Ready };
  void setUp(uint32_t now);
  void fail(uint32_t now, const char* why);

  const char* name_;
  const char* mac_;
  bool optional_;
  NimBLEClient* client_ = nullptr;
  State state_ = State::Idle;
  uint32_t stateSinceMs_ = 0;
  uint32_t nextAttemptMs_ = 0;
  uint32_t failures_ = 0;
  bool tryRandom_ = false;           // address type not known for every device: alternate on timeouts
  bool typeKnown_ = false;           // connected once: keep that address type
  volatile uint32_t lastDataMs_ = 0;
  volatile bool hasData_ = false;
};

// ---- Devices ----

// JBD / Xiaoxiang BMS: polled with the basic-info command every second
class BmsLink : public BleLink {
public:
  BmsLink() : BleLink("BMS", Vehicle::BMS_BLE_MAC, false) {}
protected:
  bool discover(NimBLEClient* c) override;
  bool subscribe() override;
  void onReady(uint32_t now) override;
  void onTick(uint32_t now) override;
  void onData(const uint8_t* data, size_t len) override;
  void publish() override;
private:
  NimBLERemoteCharacteristic* notify_ = nullptr;
  NimBLERemoteCharacteristic* write_ = nullptr;
  uint32_t lastPollMs_ = 0;
  std::vector<uint8_t> rx_;
  Contracts::BmsPacket latest_{};
};

// "WBMS" hall-effect current/voltage sensor: streams a frame every ~2.7 s
class CurrentLink : public BleLink {
public:
  CurrentLink() : BleLink("current", Vehicle::CURRENT_BLE_MAC, false) {}
protected:
  bool discover(NimBLEClient* c) override;
  bool subscribe() override;
  void onData(const uint8_t* data, size_t len) override;
  void publish() override;
private:
  NimBLERemoteCharacteristic* notify_ = nullptr;
  std::vector<uint8_t> rx_;
  Contracts::CurrentPacket latest_{};
  uint8_t frame_[21] = {};
  uint8_t lastPrinted_[21] = {};
};

// ALLPOWERS power station: streams once a second after a status request
class PowerStationLink : public BleLink {
public:
  PowerStationLink() : BleLink("power station", Vehicle::POWER_STATION_BLE_MAC, true) {}
protected:
  bool discover(NimBLEClient* c) override;
  bool subscribe() override;
  void onReady(uint32_t now) override;
  void onTick(uint32_t now) override;
  void onData(const uint8_t* data, size_t len) override;
  void publish() override;
  uint32_t staleMs() const override { return 15000; }
private:
  void request();
  NimBLERemoteCharacteristic* notify_ = nullptr;
  NimBLERemoteCharacteristic* write_ = nullptr;
  uint32_t lastRequestMs_ = 0;
  std::vector<uint8_t> rx_;
  Contracts::PowerStationPacket latest_{};
  bool hasStatus_ = false;
};

// REDARC BCDC Alpha: RBUS (J1939) frames relayed over BLE, after Keep Awake + 32 filters
class RedarcLink : public BleLink {
public:
  RedarcLink() : BleLink("Redarc", Vehicle::REDARC_BLE_MAC, false) {}
protected:
  bool discover(NimBLEClient* c) override;
  bool subscribe() override;
  void onReady(uint32_t now) override;
  void onTick(uint32_t now) override;
  void onData(const uint8_t* data, size_t len) override;
  void publish() override;
  bool needsEncryption() const override { return true; }
  uint32_t staleMs() const override { return 15000; }
private:
  void frame(const uint8_t* f);
  NimBLERemoteCharacteristic* ch8001_ = nullptr;   // notify + Keep Awake
  NimBLERemoteCharacteristic* ch8002_ = nullptr;   // filters
  size_t nextFilter_ = 0;
  uint32_t lastFilterMs_ = 0;
  uint32_t lastKeepAwakeMs_ = 0;
  Contracts::RedarcPacket latest_{};
  bool hasOutput_ = false;
};
