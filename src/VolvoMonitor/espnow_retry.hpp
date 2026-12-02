#pragma once
#include <Arduino.h>
#include <esp_now.h>

bool espnow_retry_init();

/// Call instead of esp_now_send.
/// Stores a copy of the packet for that peer and sends it.
esp_err_t espnow_send_cached(const uint8_t *peer_mac, const uint8_t *data, size_t len);

/// Call from loop() frequently (e.g. every iteration).
void espnow_retry_poll();
/// millis() of the peer's last acknowledged packet (0 = never), for link lamps. The pointer
/// stays valid; call after esp_now_init, before the first send to that peer.
const volatile uint32_t *espnow_ack_time(const uint8_t *peer_mac);

/// Sends a keep-alive whose only purpose is the acknowledgement (espnow_ack_time). Unlike
/// espnow_send_cached it isn't cached or retried, and a failure doesn't replay the last command.
esp_err_t espnow_send_probe(const uint8_t *peer_mac, const uint8_t *data, size_t len);
