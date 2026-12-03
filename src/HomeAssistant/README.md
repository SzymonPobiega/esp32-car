# Home Assistant

A Toyota dashboard in Home Assistant, talking to the car's [CarHub](https://github.com/SzymonPobiega/meshtastic-firmware/blob/carhub/src/modules/CarHub/README.md) over Meshtastic. It polls the CarHub's `ha` command for the status and sends the CarHub's text commands to control the heater.

```
Home Assistant ──Wi-Fi, TCP──► LilyGO T3 (stock Meshtastic) ~~LoRa, PKI direct messages~~► CarHub (T-Beam in the car)
```

The T3 does for Home Assistant what the WisMesh Tag does for the phone: Home Assistant sends direct messages through it with the [Meshtastic integration](https://github.com/meshtastic/home-assistant) and gets the replies as `meshtastic_api_text_message` events.

| File | What it is |
| --- | --- |
| `packages/toyota_carhub.yaml` | Sensors, controls, scripts and the polling automations |
| `dashboards/toyota.yaml` | The dashboard view |

## How it works

- **Status.** `script.toyota_carhub_refresh` sends `ha`. A trigger-based template sensor, `sensor.toyota_carhub_report`, takes the reply lines from the CarHub's node and merges their `key=value` pairs into its `kv` attribute, turning the ages into timestamps. The other sensors read from `kv`. Its state is when the last report arrived. A lost message only leaves its own values stale.
- **Polling.** Every 10 minutes, and every 2 minutes while the heater is burning (`input_boolean.toyota_carhub_polling` turns it off). Each poll costs about three LoRa messages each way, so don't poll faster: EU 868 has a duty-cycle limit, and the mesh is shared.
- **Commands.** `switch.toyota_heater_power` (`heat on` / `heat off`), `number.toyota_heater_level` (`heat level N`), `number.toyota_heater_target_temperature` (`heat temp N`), `switch.toyota_morning_run_armed` (`morning on` / `off`), and `script.toyota_morning_set_time` (`morning HH:MM` from `input_datetime.toyota_morning_time`). Everything goes through `script.toyota_carhub_send`, which queues the commands and spaces them 3 s apart.
- **After a command.** The CarHub replies once the heater confirms. Any message from the CarHub that isn't a report (a command reply or an alert) triggers a refresh 5 s later, so the controls settle on the car's real state. The text lands in `sensor.toyota_carhub_message`, which the dashboard shows and the logbook keeps.
- **Out of range.** If the car is away, nothing comes back. Every reading shows its own age, so stale data is obvious.

## Setup

### 1. The T3 (LilyGO T3 V1.6.1, 868 MHz)

Flash stock Meshtastic with the [web flasher](https://flasher.meshtastic.org): device **LILYGO T-LoRa V2.1-1.6**, the same major version as the CarHub (2.8). Then:

```powershell
meshtastic --port COMx --set lora.region EU_868
meshtastic --port COMx --set-owner "Home" --set-owner-short "HOME"
meshtastic --port COMx --set network.wifi_enabled true --set network.wifi_ssid "<ssid>" --set network.wifi_psk "<password>"
meshtastic --port COMx --info    # note security.public_key and the node's IP address
```

The channel settings must match the CarHub's (stock LongFast unless it was changed). With Wi-Fi on, the T3's Bluetooth is off; it serves the API on TCP port 4403. Only one API client can be connected at a time, so close the web client and the CLI once Home Assistant is set up.

### 2. The CarHub

Add the T3's public key as a second admin key (the phone's stays):

```powershell
meshtastic --port COM30 --set security.admin_key base64:<T3 public key>
meshtastic --port COM30 --get security.admin_key    # both keys listed
```

Both nodes need each other's public key for PKI direct messages. They swap them in node info broadcasts, so wait until each node lists the other with a key (`meshtastic --nodes`). Until then the CarHub answers "not authorized".

The CarHub must run firmware that has the `ha` command (`help` lists it).

### 3. Home Assistant

1. HACS > three dots > Custom repositories: `https://github.com/meshtastic/home-assistant`, type Integration. Install **Meshtastic**, restart.
2. Settings > Devices & services > Add integration > Meshtastic > TCP, with the T3's IP address. A DHCP reservation for the T3 helps. Select the CarHub's node when it offers nodes to add.
3. Enable packages, if they aren't already, in `configuration.yaml`:

   ```yaml
   homeassistant:
     packages: !include_dir_named packages
   ```

   Copy `packages/toyota_carhub.yaml` to `/config/packages/`.
4. Fill in the placeholders in the package:
   - `!d0377211`, the CarHub's node id (three places), already filled in for the Toyota. For another CarHub, read it from `meshtastic --nodes` on the T3 or `from_id` in a received event.
   - `CARHUB_DEVICE_ID` in `script.toyota_carhub_send`. In Developer Tools > Actions, choose **Meshtastic: Send direct message**, pick the CarHub node in the UI, then switch to YAML mode to read the device id.
5. Developer Tools > YAML > check the configuration, then restart.
6. Add the view: open a dashboard, Edit > three dots > Raw configuration editor, and paste `dashboards/toyota.yaml` as an entry under `views:`.

## Checking it

- **Sending.** In Developer Tools > Actions, run `script.toyota_carhub_send` with `message: s`. The reply should appear in `sensor.toyota_carhub_message`.
- **Receiving.** In Developer Tools > Events, listen for `meshtastic_api_text_message` and send `ha`. The `from_id` must match the package, and `sensor.toyota_carhub_report` should update with the values in its `kv` attribute.
- **If sending fails** with a schema error about `to`, the integration's version wants a different form of the target. Try the node number (decimal, the `from` field of a received event) in place of the device id.
