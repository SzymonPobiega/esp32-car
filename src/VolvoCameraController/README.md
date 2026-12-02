# VolvoCameraController

Selects which reversing camera feeds the display: a LilyGO relay board that energises exactly one of four relays on command. Volvo only.

- **Board:** LilyGO ESP32 relay board, MAC `94:51:DC:47:AE:C4` (`Vehicle::LILYGO_CAMERA_MAC`).
- **Relays:** GPIO 21, 19, 18, 5 (active high, `RELAY_ACTIVE_LOW = false`).
- **Power:** currently powered constantly; it will move to ignition-switched power.
- **LED:** the side LED next to the programming header (GPIO 25, active low). Steady on: running. A short off-flicker: a camera command (the monitor resends the selection every 5 s, so it flickers every 5 s while the monitor runs). Fast blink: ESP-NOW failed to start. Dark: no power.

## Behaviour

- Relay 1 is on at boot.
- On a `CameraSelectPacket` (checked by type and size) it switches relay `input` (1–4) on and the others off; other packets are ignored.

## Input

`CameraSelectPacket` (type `0x06`, 4 bytes): `input` 1–4, sent by [VolvoMonitor](../VolvoMonitor/README.md).
