#pragma once
// What the UI modules need from the radio side (VolvoMonitor.ino): link timestamps for the
// status lamps and the self-check, the last light states, and the commands they send.

#include <stdint.h>

// millis() of the last packet or acknowledgement (0 = never). Set from the ESP-NOW callbacks.
extern volatile uint32_t gyro_last_update;
extern volatile uint32_t worklights_last_update;   // WORKLIGHT_STATUS broadcast
extern volatile uint32_t lights_last_update;       // LIGHT_STATUS (only while the Shelly side is awake)
extern const volatile uint32_t *camera_ack_ms;     // camera controller acknowledged a packet
extern const volatile uint32_t *bridge_ack_ms;     // Shelly UART bridge acknowledged a packet

// Last WORKLIGHT_STATUS, relays 1-4 (front, left, right, rear)
extern volatile int16_t worklight_state[4];

// ESP-NOW started without errors
extern bool espnow_ready;

// Commands (through the retry layer). Light indices 0-3; camera 0-3 = rear high, rear low,
// front high, front low.
void send_worklight(uint8_t idx, bool on);
void send_interior_light(uint8_t idx, bool on);
void select_camera(uint8_t idx);
