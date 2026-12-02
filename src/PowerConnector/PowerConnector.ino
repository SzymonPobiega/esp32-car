// Power connector: one ESP32 for all the power devices of a vehicle. It keeps a BLE link to
// each device in the vehicle profile and sends their readings over ESP-NOW every second:
//
//   BMS            JBD / Xiaoxiang      BmsPacket           (both vehicles)
//   current        "WBMS" hall sensor   CurrentPacket       (Volvo, 24 V side)
//   Redarc         BCDC Alpha 50        RedarcPacket        (Volvo)
//   power station  ALLPOWERS R600       PowerStationPacket  (both, optional: moves between them)
//
// A device with an empty address in the profile is skipped. Packets for a device are only sent
// while it answers, so a dashboard sees its link drop instead of receiving zeros.
//
// One BLE connection attempt runs at a time. The classic ESP32 holds at most 3 links at once
// (radio controller limit of the precompiled core), so links for required devices are
// reserved first; an optional device only connects when a link is left over.
//
// Target board: standard ESP32.

#include <Arduino.h>
#include <NimBLEDevice.h>
#include "esp_system.h"
#include <esp_mac.h>
#include <WiFi.h>
#include <esp_now.h>
#include "Links.hpp"
#include "../Shared/Maintenance.hpp"

using namespace Contracts;

static const uint32_t SEND_MS = 1000;
static const int MAX_LINKS = CONFIG_BT_NIMBLE_MAX_CONNECTIONS;   // 3 on the classic ESP32

static BmsLink bms;
static CurrentLink current;
static RedarcLink redarc;
static PowerStationLink powerStation;
static BleLink* const ALL_LINKS[] = { &bms, &redarc, &current, &powerStation };   // priority order

static std::vector<BleLink*> links;   // configured for this vehicle
static size_t nextCandidate = 0;

void onEspNowSent(const wifi_tx_info_t* tx_info, esp_now_send_status_t status) {
  // Broadcasts (Volvo) are never acknowledged; unicast failures mean the display is off
}

static void addPeer(const uint8_t* mac) {
  if (esp_now_is_peer_exist(mac)) return;
  esp_now_peer_info_t peer = {};
  memcpy(peer.peer_addr, mac, 6);
  peer.channel = 0;   // current Wi-Fi channel
  peer.encrypt = false;
  if (esp_now_add_peer(&peer) != ESP_OK) {
    Serial.println("Failed to add ESP-NOW peer!");
    ESP.restart();
  }
}

void setup() {
  Serial.begin(115200);
  Serial.println();
  Serial.printf("Power gateway (%s)\n", Vehicle::NAME);

  WiFi.mode(WIFI_STA);
  WiFi.disconnect(true, true);
  WiFi.setSleep(false);

  uint8_t staMac[6];
  esp_read_mac(staMac, ESP_MAC_WIFI_STA);
  Serial.printf("ESP-NOW (STA) MAC: %02X:%02X:%02X:%02X:%02X:%02X\n",
                staMac[0], staMac[1], staMac[2], staMac[3], staMac[4], staMac[5]);

  if (esp_now_init() != ESP_OK) {
    Serial.println("ESP-NOW init failed!");
    ESP.restart();
  }
  esp_now_register_send_cb(onEspNowSent);
  esp_now_register_recv_cb(Maintenance::onEspNowRecv);   // OTA maintenance command from the dashboard
  // Answers the BMS bit too, so the dashboard's BMS update button reaches it once this board
  // replaces the BmsConnector (and Vehicle::BMS_CONNECTOR_MAC points at it)
  Maintenance::begin("PowerConnector", MAINT_POWER | MAINT_BMS);
  addPeer(Vehicle::BMS_DEST_MAC);
  addPeer(Vehicle::POWER_DEST_MAC);

  NimBLEDevice::init("ESP32-Power");
  NimBLEDevice::setPower(ESP_PWR_LVL_P9);
  // The Redarc needs a bonded, encrypted link (Just Works); the others never ask for security
  NimBLEDevice::setSecurityAuth(true, false, true);
  NimBLEDevice::setSecurityIOCap(BLE_HS_IO_NO_INPUT_OUTPUT);

  int required = 0;
  for (BleLink* l : ALL_LINKS) {
    if (!l->configured()) continue;
    links.push_back(l);
    if (!l->optional()) required++;
    Serial.printf("Device: %s%s\n", l->name(), l->optional() ? " (optional)" : "");
  }
  if (links.empty()) Serial.printf("No power devices configured for the %s, idle\n", Vehicle::NAME);
  if (required > MAX_LINKS) Serial.printf("WARNING: %d required devices but only %d BLE links\n", required, MAX_LINKS);

  Serial.println("Setup complete.");
}

// Starts at most one connection attempt, round robin over the links that are due
static void schedule(uint32_t now) {
  int held = 0, requiredWaiting = 0;
  for (BleLink* l : links) {
    if (l->connecting()) return;   // one attempt at a time
    if (l->holdsLink()) held++;
    else if (!l->optional()) requiredWaiting++;
  }
  for (size_t i = 0; i < links.size(); i++) {
    BleLink* l = links[(nextCandidate + i) % links.size()];
    if (!l->dueForAttempt(now)) continue;
    // Keep a link free for every required device that isn't connected yet
    int needed = l->optional() ? held + requiredWaiting + 1 : held + 1;
    if (needed > MAX_LINKS) continue;
    nextCandidate = (nextCandidate + i + 1) % links.size();
    l->startConnect(now);
    return;
  }
}

void loop() {
  Maintenance::loop();
  uint32_t now = millis();

  schedule(now);
  for (BleLink* l : links) l->loop(now);

  static uint32_t lastSend = 0;
  if (now - lastSend >= SEND_MS) {
    lastSend = now;
    for (BleLink* l : links) l->publishIfFresh(now);
  }

  delay(10);
}
