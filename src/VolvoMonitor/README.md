# VolvoMonitor

The Volvo dashboard in the cab: a JC8048W550C board (ESP32-S3, 800×480 touchscreen, landscape). It shows tyre pressures, attitude and the house battery, selects the reversing camera, and switches the interior and exterior lights. It has the same Fallout look as [ToyotaMonitor](../ToyotaMonitor/README.md). Volvo only.

- **Board:** ESP32-S3 with 8 MB PSRAM and 4 MB flash; `esp32:esp32:esp32s3:PSRAM=opi,FlashSize=4M,PartitionScheme=huge_app` (in [`boards.json`](../boards.json)). The display goes through the ESP32_Display_Panel library; the panel is mounted upside down, so LVGL rotates by 180°.
- **MAC:** `50:78:7D:13:22:F8` (`Vehicle::DISPLAY_MAC` in the [Volvo profile](../Shared/Vehicles/Volvo.hpp)), where TpmsConnector and GyroConnector send.
- **Speaker:** an NS4168 I2S amp on the speaker connector (P6): data GPIO17, word clock GPIO18, bit clock GPIO0 (from the ESP32-8048S050 schematic). Its enable pin is pulled up, so the amp is always on; the I2S output therefore starts first at boot and sends silence while idle, otherwise the floating pins come out as noise. The voice clips are the Toyota ones (16 kHz mono in `src/sounds`), at half level.
- **Drawing speed:** a page change redraws about 220,000 pixels in 90 to 160 ms. Three things keep it there: the tiled textures are large tiles (LVGL 8 draws a tiled background one tile at a time), the scanlines are baked onto the glass colour so they are copied rather than blended, and the draw buffers are in internal RAM (the LVGL pool is in PSRAM to make room).

## Screen

- **Left: camera bar.** Four large buttons, REAR HIGH, REAR LOW, FRONT HIGH and FRONT LOW (camera controller inputs 1–4); the lamp of the selected one is lit. Rear high is selected at start. Visible on every page.
- **Right: tab bar.** TYRES, GYRO and LIGHTS, then the cog (self-check) and the loop (cycle mode). The active tab's lamp is red, or yellow while cycling. There is room for two more tabs (a tacho page for the 123ignition, heater controls). Swiping left or right also changes tab.
- **Bottom: status bar.** House battery (volts, amps, charge, temperature, dimmed after 10 s without data) and six connector lamps: grey before the first packet, green with a flash on each one, red when they stop.

| Lamp | Alive when | Red after |
| --- | --- | --- |
| TPMS | TPMS packets or pings (every 5 s) | 15 s |
| GYRO | Gyro packets (every 1 s) | 10 s |
| BMS | BMS broadcasts (every 1 s) | 10 s |
| CAM | The camera controller acknowledges the 5 s keep-alive (the current selection, resent) | 15 s |
| LIGHT | The Shelly UART bridge acknowledges its 5 s keep-alive (`TYPE_SHELLY_BRIDGE_KEEPALIVE`, which it ignores). This shows the bridge board, not the Shelly behind it, which sleeps until used. | 15 s |
| WORK | Work lights status broadcasts (every 5 s) | 15 s |

## Pages

| Page | Shows | Sends |
| --- | --- | --- |
| TYRES | 6 dials (1–3 bar, low zone under 1.8 bar) with pressure, temperature and the age of the reading. Columns are axles front to rear, rows left and right, in `Vehicle::TPMS_SENSORS` order. | |
| GYRO | Side (pitch) and front (roll) views of the truck, tilted by the gyro angles | |
| LIGHTS | Interior (cab, front, living, rear: Shelly zones 1–4) and exterior (front, left, right, rear: work light relays 1–4) toggles | `LightsSwitchPacket` to `SHELLY_BRIDGE_MAC`, `WorkLightsSwitchPacket` to `LILYGO_WORKLIGHT_MAC` |
| Self-check (cog) | Console log of the checks below | Work light commands during the light test |

**Self-check.** Runs at start and from the cog. It checks, in order: the ESP-NOW radio, the TPMS, BMS and gyro connectors, the camera controller, the Shelly bridge and the work lights controller. It then blinks the four exterior lights one at a time, and each must be reported on and then off by the work lights controller (a light that was on before the test is switched back on). If everything passes, REACTOR and SENSORS go ONLINE and ALL SYSTEMS NOMINAL appears, each with its voice clip as on the Toyota, and the dashboard switches to cycle mode. Otherwise it stays on the log; tap the cog to run it again.

**Cycle mode.** Shows TYRES and GYRO in turn, 30 s each, until a tab is picked or the loop button is tapped.

## Radio

The ESP-NOW callback dispatches on the packet type and exact size: `TPMS` (kept only if its sequence is newer, which drops the connector's repeats; pings with sensor ID 0 only mark the link), `GYRO_ANGLE`, `BMS`, `WORKLIGHT_STATUS` and `LIGHT_STATUS`. It runs on the Wi-Fi task, so it only buffers; `loop()` applies the values to LVGL.

Commands go through `espnow_retry`: the last packet per peer is kept and, on a failed send, resent with back-off (30 to 480 ms, at most 5 times); a newer command replaces it. Light toggles flip at once and the next status broadcast corrects them. Keep-alives go through `espnow_send_probe`, which records the acknowledgement for the lamps but never retries, so a failed keep-alive can't replay an old light command.

The lights work only with the ignition on: the actuator boards are behind the ignition relay (see [VOLVO.md](../../VOLVO.md#power)).

## Serial tools (115200 baud)

- `S`: screenshot, sent as `SNAPRLE <w> <h> <runs>` and then the run-length encoded RGB565 screen.
- `1`–`4`: show TYRES, GYRO, LIGHTS or the self-check.
- `X`: made-up readings, for checking the layout without the sensors.
- `P`: plays the three voice clips.
- `T`: toggles render timing (each LVGL pass over 20 ms, and how much of it was the copy to the frame buffer).
