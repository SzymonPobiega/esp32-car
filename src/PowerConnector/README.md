# PowerConnector

One ESP32 for all the power devices of a vehicle. It keeps a BLE link to each device in the vehicle profile and sends their readings over ESP-NOW every second. It replaces one connector board per device.

- **Board:** ESP32 (classic), `esp32:esp32:esp32`.
- **Vehicle:** selected at build time (`-DVEHICLE_TOYOTA` / `-DVEHICLE_VOLVO`, see the [main README](../../README.md#vehicle-profiles)).

## Devices

| Device | Profile setting | Toyota | Volvo | Packet |
| --- | --- | :---: | :---: | --- |
| JBD BMS | `BMS_BLE_MAC` | ✓ | ✓ | `BmsPacket` (`0x05`) to `BMS_DEST_MAC` |
| REDARC BCDC Alpha 50 | `REDARC_BLE_MAC` | | ✓ | `RedarcPacket` (`0x13`) to `POWER_DEST_MAC` |
| "WBMS" hall current/voltage sensor, 24 V side | `CURRENT_BLE_MAC` | | ✓ | `CurrentPacket` (`0x11`) to `POWER_DEST_MAC` |
| ALLPOWERS R600 power station | `POWER_STATION_BLE_MAC` | optional | optional | `PowerStationPacket` (`0x12`) to `POWER_DEST_MAC` |

A device with an empty address is skipped. "Optional" means it is often absent (the power station moves between the vehicles): it is retried every 30 s instead of 5 s, and only its first failure and then every 20th is logged.

`POWER_DEST_MAC` is the modem on the Toyota and broadcast on the Volvo, the same as `BMS_DEST_MAC`. Packets for a device are only sent while it answers, so a dashboard sees its link drop instead of receiving zeros.

## How it works

- **One link per device** (`Links.hpp`, `BleLink.cpp`). Each link runs the same cycle: connect → (encrypt) → find characteristics → subscribe → ready. A failure, a disconnect, or no valid data for the device's stale time (8–15 s) drops the link and retries. The address type is tried public first and alternated with random on timeouts until the device has connected once.
- **One connection attempt at a time.** The BLE stack runs only one connection attempt at once, so the sketch starts the next due link round robin when no other link is connecting. An absent device holds that slot for up to 12 s.
- **Link limit.** The classic ESP32's radio controller (precompiled core) holds at most 3 BLE links at once. Links for required devices are reserved first; an optional device only connects when a link is left over. On the Volvo, with BMS, Redarc and current sensor configured, the power station therefore never connects on a classic ESP32; an ESP32-S3 or C3 allows more links (the NimBLE limit then has to be raised too).
- **ESP-NOW:** every second each link with fresh data sends its latest packet and prints it.
- **Maintenance (OTA):** answers `MAINT_POWER` and `MAINT_BMS`, so the Toyota dashboard's BMS button reaches it once `Vehicle::BMS_CONNECTOR_MAC` points at this board. Host name `<vehicle>-powerconnector-<last 3 MAC bytes>.local`.

## Device protocols

### JBD BMS (`BmsLink.cpp`)

As in [BmsConnector](../BmsConnector/README.md): service `FF00`, notify `FF01`, write `FF02`. Basic-info request `DD A5 03 00 FF FD 77` every second; the `DD … 77` reply carries voltage, current, remaining capacity, state of charge and temperature.

### REDARC BCDC Alpha (`RedarcLink.cpp`)

RBUS (J1939 over CAN) relayed over BLE, from [redarc-rbus-esphome](https://github.com/duarte-hub/redarc-rbus-esphome) (MIT). The start-up was verified on the Volvo's charger from a laptop (2026-11-23, engine off); this sketch has not talked to the charger yet.

- Service `09022015-5160-4000-8000-524544415243` (the tail is ASCII "REDARC"): `8001` notify + write, `8002` write.
- **Bonding:** notifications need an encrypted link. The first time, put the charger in pairing mode (hold its Control Button until the light turns blue) while this board connects; it bonds with Just Works and stores the bond. Without a bond the link fails with `encryption failed` and retries every 5 s.
- Start-up: Keep Awake `2f e6 ff fa 08 ff ff ff ff ff ff ff ff` to `8001`, then 32 filter frames to `8002`, 40 ms apart; Keep Awake again every 50 s.
- Frames, 13 bytes: `[b0 (DP = bit 0), PF, PS, source][DLC = 8][8-byte little-endian payload]`; a notification can carry several. PGN = DP << 16 | PF << 8 | PS.
- Used PGNs: 127488 stage (high nibble of byte 0) and mode (low nibble, non-zero = storage); 127494 DC input, 127496 solar, 127498 output, each with the current as u32 at 0 ((raw − 1000000) mA) and the voltage as u16 at 4 (mV). Raw values in the top J1939 range mean "not available" (`REDARC_NA`).
- Not verified yet: DC input values with the engine running.

### "WBMS" hall-effect sensor (`CurrentLink.cpp`)

The sensor advertises as `WBMS`. Inside is a WCH CH9141 BLE-UART bridge (GAP name `CH9141BLE2U`) in front of the sensor's own microcontroller, rated 50 A. No pairing and no commands: once subscribed to `FFE1` on service `FFE0`, it sends a frame every ~2.7 s.

The format is not published. Decoded on the bench (2026-11-29) with a 12 V charger's ~1.85 A through the loop, one and two turns, both directions, and 13.8 V on the sense wire:

| Byte | Meaning |
| --- | --- |
| 0–1 | `B5 5B`, frame start |
| 2–3 | `01 01`, frame type or address (constant so far) |
| 8–9 | Voltage from the sense wire, 0.1 V, little-endian (`8A 00` = 13.8 V) |
| 10–11 | Size of the current, 0.1 A, little-endian (`14 00` = 2.0 A, `27 00` = 3.9 A) |
| 19 | Direction: `00` forward, non-zero (`A8` seen) reverse, shown as negative |
| 20 | Checksum: `0xFF − (sum of bytes 0–19)` |
| others | Always `00` so far |

Open: little-endian is inferred (bytes 4–19 read as 2-byte fields put both low bytes where they were seen), but nothing above 25.5 V or 25.5 A has been seen. On the 24 V side the voltage passes 25.5 V whenever it charges; when byte 9 or 11 turns non-zero the log shows `NOTE: high byte seen`, to compare with the sensor's display. The whole frame is logged whenever it changes. The meaning of `A8` and the other bytes is unknown; a ~0.15 A zero offset is suspected.

### ALLPOWERS R600 (`PowerStationLink.cpp`)

From [esphome-allpowers-ble](https://github.com/dedalodaelus/esphome-allpowers-ble) (MIT, `docs/protocol.md`), based on [allpowers-ble](https://github.com/madninjaskillz/allpowers-ble); checked on the R600 (2026-11-29). No pairing.

- Service `FFF0`: notify `FFF1`, write `FFF2`. Write `A5 65 B1 00 01 06 01 00 00 00 00 00` to start the status stream, again every 20 s.
- Frames `A5 65 .. .. .. LL CC [LL bytes] XX`: `LL` payload length, `CC` command, `XX` the XOR of all bytes before it.
- Command `01`, status: byte 7 outputs (bit 0 DC, bit 1 AC, bit 4 light), byte 8 state of charge (%), bytes 9–10 input W, 11–12 output W, 13–14 remaining minutes (big-endian). Command `03` (settings) is ignored.
- The station sends a status and a settings frame about once a second and is reported to drop the link after about 10 minutes; the link then reconnects. `remaining_min` is the station's own estimate; it reported 7367 min while charging with no load, so treat large values as "no estimate".

The phone apps (RedVision, ALLPOWERS, the BMS app) and this board can't hold the same device at once: while an app is connected, the link's attempts time out.

## Output

See [Contracts.hpp](../Shared/Contracts.hpp):

- `BmsPacket` (`0x05`, 12 bytes): volts (0.01 V), amps (0.01 A, signed), soc (%), remaining (0.01 Ah), temp (0.1 °C).
- `CurrentPacket` (`0x11`, 8 bytes): `deci_amps` (0.1 A, signed), `deci_volts` (0.1 V), `flags` (raw direction byte).
- `PowerStationPacket` (`0x12`, 12 bytes): `soc_percent`, `input_w`, `output_w`, `remaining_min`, `outputs` (`PS_OUT_DC`, `PS_OUT_AC`, `PS_OUT_LIGHT`).
- `RedarcPacket` (`0x13`, 18 bytes): `stage`, `mode` (0 touring, 1 storage), DC input, solar and output voltage (0.01 V) and current (0.01 A); `REDARC_NA` when not available.

Neither dashboard shows the current, power station or Redarc packets yet.
