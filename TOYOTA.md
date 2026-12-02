# Toyota Land Cruiser – architecture

The Toyota has one dashboard, ToyotaMonitor on an ESP32-P4 board. The P4 has no radio, so the ESP32-C6 on the same board runs an ESP-NOW modem (EspNowUartBridge) and passes every received packet to the P4 over UART. Connectors send their readings to the modem's MAC. The system is read-only: nothing is switched or controlled.

Concepts shared with the Volvo (ESP-NOW, packet contracts, vehicle profiles, flashing) are in the [main README](README.md). Addresses and TPMS sensor IDs for this vehicle are in [`src/Shared/Vehicles/Toyota.hpp`](src/Shared/Vehicles/Toyota.hpp).

## Topology

```mermaid
flowchart LR
  TPMS["TPMS sensors (4)"] -- "BLE advert" --> TC["TpmsConnector"]
  JBD["JBD BMS"] -- "BLE GATT" --> BC["BmsConnector"]
  ELM["ELM327 BLE dongle"] -- "BLE GATT (serial)" --> OC["ObdConnector"]
  WT["WT901BLE68 IMU"] -- "BLE GATT" --> GC["GyroConnector"]
  PS["ALLPOWERS R600 (optional)"] -- "BLE GATT" --> PC["PowerConnector (in testing)"]
  ECU["Engine + transmission ECUs"] -- "OBD-II CAN" --> ELM
  TC -- "ESP-NOW unicast<br/>TPMS" --> C6["EspNowUartBridge<br/>ESP32-C6 modem"]
  BC -- "ESP-NOW unicast<br/>BMS" --> C6
  OC -- "ESP-NOW unicast<br/>OBD" --> C6
  GC -- "ESP-NOW unicast<br/>GYRO_ANGLE" --> C6
  PC -- "ESP-NOW unicast<br/>POWER_STATION" --> C6
  C6 -- "UART 115200<br/>AA 55 frames + CRC" --> P4["ToyotaMonitor<br/>ESP32-P4"]
```

## Components

| Module | Board | Role | Inputs | Outputs |
| --- | --- | --- | --- | --- |
| [TpmsConnector](src/TpmsConnector/README.md) | ESP32 | TPMS gateway | BLE scan (`TPMS*` adverts) | ESP-NOW unicast to the modem |
| [BmsConnector](src/BmsConnector/README.md) | ESP32 | House battery gateway | BLE GATT to JBD BMS | ESP-NOW unicast to the modem |
| [ObdConnector](src/ObdConnector/README.md) | ESP32 | Transmission and boost readings | BLE ELM327 dongle | ESP-NOW unicast to the modem |
| [GyroConnector](src/GyroConnector/README.md) | ESP32 | Attitude gateway | BLE GATT to WT901 | ESP-NOW unicast to the modem |
| [PowerConnector](src/PowerConnector/README.md) | ESP32 | In testing, to replace BmsConnector: BMS and the optional power station on one board | BLE GATT to the JBD BMS and the ALLPOWERS R600 | ESP-NOW unicast to the modem |
| [EspNowUartBridge](src/EspNowUartBridge/README.md) | ESP32-C6 (on the P4 board) | ESP-NOW modem | ESP-NOW | UART to the P4 |
| [ToyotaMonitor](src/ToyotaMonitor/README.md) | ESP32-P4, 480×800 MIPI-DSI | Dashboard | UART from the modem | Display |
| [CarHub](https://github.com/SzymonPobiega/meshtastic-firmware/blob/carhub/src/modules/CarHub/README.md) | LilyGO T-Beam (ESP32, LoRa 868 MHz), always powered | LoRa gateway: status and heater control from a phone or Home Assistant over Meshtastic | ESP-NOW copies from the connectors; BLE to the BMS, gyro and TPMS while the ignition is off; Meshtastic direct messages | Meshtastic direct messages; ESP-NOW heater commands |

## Dashboard

ToyotaMonitor has four tabs (TYRES, GYRO, TRANS, HEAT), a diagnostics page behind the cog, a round-robin button that rotates the tabs every 30 s, and a status bar that is visible on every page. Swiping left or right also changes tab. The screenshots below show made-up readings from the demo mode (`UI_DEMO_PAGE`), except the diagnostics, which were recorded on the bench.

<img width="240" alt="Startup diagnostics" src="images/toyota/diagnostics.gif" />
<img width="240" alt="Tyres tab" src="images/toyota/tyres.png" />
<img width="240" alt="Gyro tab" src="images/toyota/gyro.png" />
<img width="240" alt="Transmission tab" src="images/toyota/transmission.png" />
<img width="240" alt="Heater tab" src="images/toyota/heater.png" />

- **Diagnostics.** Shown at startup: checks the modem, each connector, the diesel heater, the OBD dongle and the ECU link, then scans the engine, gearbox and ABS/VSC modules for fault codes. At startup, if everything passes, the dashboard moves on to the rotating tabs; otherwise it stays here. Tapping the cog runs the check again and stays on this page afterwards, pass or fail, so the OTA buttons are at hand. The animation shortens two 30 s timeouts. The buttons along the bottom (TPMS, BMS, OBD, GYRO, HEAT, ALL) put connectors into OTA update mode when held; see [Over-the-air updates](README.md#over-the-air-updates-connectors).
- **Tyres.** Four tyre pressure gauges with temperature, and the seconds since each sensor's last reading.
- **Gyro.** Pitch and roll indicators, driven by the gyro.
- **Transmission.** Current gear, torque converter lockup, ATF pan and outlet temperatures (orange from 105 °C, red from 115 °C), coolant temperature (orange from 105 °C, red from 110 °C), boost with a 0–2 bar bar, MAP, and the starter battery voltage as the engine ECU sees it. The FREE OBD switch beside the converter state works like the heater's phone switch: the OBD connector lets go of the dongle so a phone app can use it, and takes it back at once when switched off, or within 30 s when the dashboard loses power.
- **Heater.** State, mode, setting, supply voltage, and case and cabin temperatures of the HCalory diesel heater. Hold the power button to start or stop it; level / thermostat mode and `-` / `+` change the setting. When armed, the heater connector runs the morning run on its own, using its DS1302 clock: every day at the set time it starts the heater (unless the heater reports 10 V or less; it reports whole volts) and stops it 30 minutes after ignition. The status line shows the connector's clock and the run's progress. The FREE HEATER FOR PHONE switch makes the connector disconnect from the heater, so the HCalory app can connect: while it is on, the dashboard repeats the request every 15 s, and the connector keeps off the heater for 30 s after each one. Switching it off reconnects at once; if the dashboard loses power instead, the connector reconnects within 30 s.
- **Status bar.** House battery values (V, A, SOC, °C), greyed out after 10 s without data, and five connector status lights: TPMS, OBD, BMS, GYRO and HEAT. A light is grey before the first packet, green with a flash on each packet, and red when packets stop (15 s for TPMS and OBD, 10 s for BMS and gyro).

## Remote access (CarHub)

The CarHub, an always-powered LilyGO T-Beam running Meshtastic with a custom module, makes the car reachable over LoRa: from a phone through a Meshtastic node such as a RAK WisMesh Tag, and from Home Assistant through a Meshtastic node at home (a LilyGO T3). Every connector also sends it a copy of its packets. With the ignition off, when the BMS, gyro and TPMS connectors are unpowered, it reads those sensors over BLE itself; it keeps off a sensor whose connector it has heard recently, so the connectors get their sensors back when the ignition comes on. It answers text commands (`status`, `heat on`, `morning 06:30`, ...) sent as Meshtastic direct messages from authorised nodes, and sends alerts (heater started or stopped, low house battery, ignition on or off). The module lives in a Meshtastic fork; see its [README](https://github.com/SzymonPobiega/meshtastic-firmware/blob/carhub/src/modules/CarHub/README.md).

Home Assistant polls the CarHub's machine-readable `ha` status every 10 minutes (every 2 while the heater burns) and controls the heater with the same text commands; the package, the dashboard and the setup are in [src/HomeAssistant](src/HomeAssistant/README.md).

## Communication links

| Link | Transport | Addressing | Framing | Reliability |
| --- | --- | --- | --- | --- |
| TPMS sensors → TpmsConnector | BLE advertising (active scan) | Name prefix `TPMS` | Vendor advert, fixed offsets | 120 s scans restarted every 5 s |
| JBD BMS → BmsConnector | BLE GATT notify + write (FF00/FF01/FF02) | `Vehicle::BMS_BLE_MAC` (public) | JBD `DD … 77` frames | State machine, 5 s retry |
| ALLPOWERS R600 → PowerConnector | BLE GATT notify + write (FFF0/FFF1/FFF2), no pairing | `Vehicle::POWER_STATION_BLE_MAC` (public) | `A5 65` frames, XOR check | Optional: 30 s retry; status request every 20 s; reconnect after 15 s without frames |
| ELM327 dongle → ObdConnector | BLE GATT serial service (auto-detected) | Name / known ELM service, or `Vehicle::OBD_DONGLE_MAC` | ELM327 text commands, `>` prompt | Rescan on disconnect; value cleared after 3 failed reads |
| Connectors → modem | ESP-NOW unicast | `Vehicle::DISPLAY_MAC`, `Vehicle::BMS_DEST_MAC` (both the modem) | Packed struct | Radio ACK; pings every 1–5 s |
| Connectors → CarHub | ESP-NOW unicast, a copy of each packet | `Vehicle::CARHUB_MAC` | Packed struct | None (the CarHub keeps the latest value with its age) |
| CarHub ↔ phone, Home Assistant | Meshtastic (LoRa 868 MHz) direct messages, PKI-encrypted | Meshtastic node numbers; commands only from admin keys | Text commands and replies | Meshtastic ACK and retries |
| Modem → ToyotaMonitor | UART, 115200 8N1, C6 GPIO 16 TX → P4 GPIO 32 | Point to point | `AA 55` sync, kind, length, CRC-16 | CRC check; heartbeat every 1 s |

## Node addresses

From [`src/Shared/Vehicles/Toyota.hpp`](src/Shared/Vehicles/Toyota.hpp):

| Constant | MAC | Board |
| --- | --- | --- |
| `MODEM_MAC` (= `DISPLAY_MAC`, `BMS_DEST_MAC`) | 9C:13:9E:C3:FF:60 | EspNowUartBridge on the C6 |
| `CARHUB_MAC` | A4:F0:0F:D8:B4:40 | CarHub (T-Beam) |

| Sensor | Address / IDs |
| --- | --- |
| BMS | `A5:C2:37:2B:DC:A1` |
| Gyro (WT901BLE68) | `db:dd:a8:10:0b:fa` |
| OBD dongle | auto-detected (empty) |
| TPMS | 4 sensors: 7549971, 1126691, 14554163, 4592707 (gauge order) |

Physical boards and their board settings are listed in [`src/boards.json`](src/boards.json).

## Key data flows

1. **Tyre pressure.** TPMS advert → TpmsConnector parses it and increments `sequence` → ESP-NOW to the modem → UART → ToyotaMonitor stores the reading if `sequence` is higher than the last one. Every 5 s the connector repeats the last packet as a ping; before any sensor has been heard, the ping carries sensor ID 0, which the dashboard treats as "connected, no reading yet".
2. **OBD.** ObdConnector polls the ELM327: `21DA` (gear, lockup) and `010B` (MAP) every cycle, `21D9` (ATF temperatures) every 2 s, `2105` (coolant) and `2142` (starter battery) from the engine ECU every 3 s, `0133` (barometric pressure) every 30 s. It sends an `ObdPacket` up to 4 times a second, and about once a second while it searches for the dongle or the vehicle doesn't answer, with a status field saying which.
3. **Battery.** BMS polled every 1 s → `BmsPacket` every 1 s → status bar.
4. **Modem health.** The modem sends a heartbeat every second with its MAC and receive counters. The dashboard logs `ESP-NOW modem up` / `ESP-NOW modem lost`, and every 10 s the modem's receive and drop counts.

## Known issues

- **Gear and lockup decoding is unverified** on the 2008 VDJ200 (`21DA`, bits taken from related Toyota gearboxes). The gear tile shows the raw code. See [`src/Toyota Techstream PIDs.pdf`](src/Toyota%20Techstream%20PIDs.pdf).
- **One TPMS sequence for all sensors.** If TpmsConnector reboots while the dashboard stays on, its sequence restarts at 1 and readings are ignored until the dashboard restarts too.
- **Opening the P4's USB serial port resets it**, which clears the readings shown on the dashboard.
