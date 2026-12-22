# Step 5/10: MQTT Broker, Home Assistant, and Entity Setup

> Scope: **Eclipse Mosquitto + Home Assistant only** (InfluxDB & Grafana come in Step 6).

---

## 1. Eclipse Mosquitto Setup (Docker)

Files created:
- [docker-compose.yml](file:///e:/ChatGPT/IoT/4.Smart%20Home%20Energy%20Monitoring%20System/docker/mosquitto/docker-compose.yml)
- [mosquitto.conf](file:///e:/ChatGPT/IoT/4.Smart%20Home%20Energy%20Monitoring%20System/docker/mosquitto/config/mosquitto.conf)

### 1.1 Create Separate MQTT Users (`esp32_user` & `ha_user`)
Using separate credentials lets you revoke or rotate ESP32 credentials without touching Home Assistant, and makes broker logs easy to audit.

Run from `docker/mosquitto/` (on Linux / Raspberry Pi / Docker Desktop):

```bash
# 1. Create required directories
mkdir -p config data log

# 2. Start Mosquitto container (initially ensure passwd file exists)
touch config/passwd
docker compose up -d

# 3. Create ESP32 user (-c creates/overwrites file; -b passes password non-interactively)
docker exec mosquitto mosquitto_passwd -c -b /mosquitto/config/passwd esp32_user 'STRONG_ESP32_PASS'

# 4. Add Home Assistant user (omit -c so esp32_user is preserved!)
docker exec mosquitto mosquitto_passwd -b /mosquitto/config/passwd ha_user 'STRONG_HA_PASS'

# 5. Lock file permissions & restart broker to load credentials
docker exec mosquitto sh -c "chmod 0700 /mosquitto/config/passwd && chown mosquitto:mosquitto /mosquitto/config/passwd"
docker compose restart mosquitto
```

> Update `MQTT_USER` / `MQTT_PASS` in [step4_esp32_mqtt_monitor.ino](file:///e:/ChatGPT/IoT/4.Smart%20Home%20Energy%20Monitoring%20System/firmware/step4_esp32_mqtt_monitor/step4_esp32_mqtt_monitor.ino) to `esp32_user` / `STRONG_ESP32_PASS`, and update the healthcheck password in `docker-compose.yml`.

### 1.2 Broker Verification Commands (`mosquitto_pub` / `mosquitto_sub`)

**Test 1 — Subscribe to all energy topics (Terminal 1):**
```bash
docker exec -it mosquitto mosquitto_sub -h localhost -t "home/energy/#" -v -u ha_user -P 'STRONG_HA_PASS'
```

**Test 2 — Simulate ESP32 online + telemetry publish (Terminal 2):**
```bash
docker exec mosquitto mosquitto_pub -h localhost -t "home/energy/device/node1/status" -m "online" -r -u esp32_user -P 'STRONG_ESP32_PASS'

docker exec mosquitto mosquitto_pub -h localhost -t "home/energy/circuit1/telemetry" \
  -m '{"circuit":1,"current_a":4.32,"power_w":943.9,"energy_kwh":1.234,"voltage_v":230,"timestamp":1734785001}' \
  -u esp32_user -P 'STRONG_ESP32_PASS'
```

**Test 3 — Verify anonymous access is blocked (must return `Connection Refused: not authorised`):**
```bash
docker exec mosquitto mosquitto_sub -h localhost -t "home/energy/#" -W 2
```

---

## 2. Home Assistant MQTT Integration & Sensors

### 2.1 Connect Home Assistant to Mosquitto
1. In Home Assistant UI, go to **Settings → Devices & Services → + Add Integration → MQTT**.
2. Enter Broker IP (your Docker host LAN IP, e.g. `192.168.1.100`), Port `1883`, Username `ha_user`, Password `STRONG_HA_PASS`.
3. Click **Submit** → verify the MQTT integration shows connected.

### 2.2 Add Circuit 1 Sensors
Copy [mqtt.yaml](file:///e:/ChatGPT/IoT/4.Smart%20Home%20Energy%20Monitoring%20System/homeassistant/mqtt.yaml) into your Home Assistant `configuration.yaml` (or split via `mqtt: !include mqtt.yaml`), then go to **Developer Tools → YAML → Check Configuration → Reload MQTT Entities & Template Entities**.

**Entities Created (all linked under Device: `Smart Energy Monitor Node 1`)**:
| Entity ID | Source | Unit | `device_class` | `state_class` |
| :--- | :--- | :---: | :---: | :---: |
| `sensor.circuit_1_current` | `value_json.current_a` | `A` | `current` | `measurement` |
| `sensor.circuit_1_power` | `value_json.power_w` | `W` | `power` | `measurement` |
| `sensor.circuit_1_energy` | `value_json.energy_kwh` | `kWh` | `energy` | `total_increasing` |
| `sensor.circuit_1_voltage` | `value_json.voltage_v` | `V` | `voltage` | `measurement` |
| `sensor.circuit_1_apparent_power` | Template (`I * V`) | `VA` | `apparent_power` | `measurement` |

All MQTT entities share `availability_topic: home/energy/device/node1/status` (`online`/`offline`), so if the ESP32 loses power or WiFi, sensors cleanly display **Unavailable** instead of stale values.

---

## 3. Home Assistant Energy Dashboard Setup

### 3.1 Step-by-Step UI Walkthrough
1. **Open Energy Settings**: Left sidebar → **Settings → Dashboards → Energy** *(Screen shows cards for Electricity grid, Solar panels, Home battery, Gas, Water)*.
2. **Add Grid Consumption**: Under **Electricity grid → Grid consumption**, click **Add Consumption**.
3. **Select Sensor**: In the **Consumed energy** dropdown, select **`Circuit 1 Energy` (`sensor.circuit_1_energy`)**.
4. **Configure Tariff (Optional)**: Select **Use a static price** (e.g., `8.00 INR/kWh`) or a slab-rate helper entity to see daily/monthly cost estimates.
5. **Save & Wait**: Click **Save**. Open **Energy** from the left sidebar *(Note: Home Assistant aggregates Energy Dashboard bar charts on the top of each hour—wait up to 1–2 hours after first data arrives for the first hourly bar to render)*.

### 3.2 Why `state_class: total_increasing` Is Mandatory
- Home Assistant's **Long-Term Statistics (LTS)** engine only lists sensors in the Energy Dashboard dropdown if they have `device_class: energy`, a valid energy unit (`Wh` or `kWh`), and `state_class: total_increasing` (or `total`).
- `total_increasing` tells HA that the counter monotonically increases over time—and if the ESP32 ever resets its counter back to `0` (e.g., NVS wipe), HA automatically treats the drop as a new meter cycle rather than subtracting negative kWh from your daily total.

### 3.3 Power (W) vs. Energy (kWh)
- **Power (`W`)** is an **instantaneous rate** (like a car's speedometer in km/h). A 1000 W kettle draws 1000 W right now. Used for **real-time gauges and overload alerts**.
- **Energy (`kWh`)** is **accumulated consumption over time** (like a car's odometer in km). Running a 1000 W kettle for 1 hour consumes `1.0 kWh` (1 electricity unit). The **Energy Dashboard requires Energy (`kWh`)**, never Power (`W`).

---

## 4. MQTT Auto-Discovery (Optional, Recommended for 4–8 Circuits)

Pre-built retained discovery payloads are in [discovery_payloads.json](file:///e:/ChatGPT/IoT/4.Smart%20Home%20Energy%20Monitoring%20System/homeassistant/discovery_payloads.json).
To publish one via CLI (or directly from ESP32 on MQTT connect, retained = `true`):
```bash
docker exec mosquitto mosquitto_pub -h localhost -r \
  -t "homeassistant/sensor/energy_node1_c1_energy/config" \
  -m '{"name":"Circuit 1 Energy","unique_id":"energy_node1_circuit1_energy","state_topic":"home/energy/circuit1/telemetry","value_template":"{{ value_json.energy_kwh }}","unit_of_measurement":"kWh","device_class":"energy","state_class":"total_increasing","availability_topic":"home/energy/device/node1/status","payload_available":"online","payload_not_available":"offline","device":{"identifiers":["esp32_energy_node1"],"name":"Smart Energy Monitor Node 1","manufacturer":"Custom DIY (ESP32)","model":"ESP32-SCT013-Monitor"}}' \
  -u esp32_user -P 'STRONG_ESP32_PASS'
```

### Auto-Discovery vs. Manual YAML
| Aspect | MQTT Auto-Discovery | Manual YAML (`mqtt.yaml`) |
| :--- | :--- | :--- |
| **Scaling (1 → 8 circuits)** | Zero HA edits—ESP32 announces new circuits automatically | Must duplicate YAML blocks for each new circuit |
| **Version Control / Git** | Config lives in broker retained DB / ESP32 firmware | Cleanly tracked in HA `mqtt.yaml` |
| **Template Sensors (VA)** | Cannot auto-create HA template sensors directly | Full Jinja2 template support in YAML |
| **Recommendation** | Use **Auto-Discovery** once scaling past 2–4 circuits | Use **Manual YAML** now for transparent debugging; don't enable both for the same `unique_id`! |

---

## 5. End-to-End Testing & Debugging

### Verification Checklist
- [ ] **Mosquitto running**: `docker ps` shows `mosquitto` as `Up (healthy)`.
- [ ] **ESP32 online**: `mosquitto_sub -t "home/energy/device/node1/status"` immediately prints retained `online`.
- [ ] **Telemetry arriving**: `mosquitto_sub -t "home/energy/#" -v` prints 1 Hz JSON payloads from `circuit1/telemetry`.
- [ ] **HA entities live**: **Settings → Devices & Services → MQTT → Smart Energy Monitor Node 1** shows all 4 MQTT sensors + Apparent Power template updating every second.
- [ ] **LWT test**: Unplug ESP32 USB power → within ~45 s (1.5× keepalive), all HA sensors transition to **Unavailable**. Plug back in → recover automatically.
- [ ] **Energy Dashboard**: `sensor.circuit_1_energy` selectable under Grid Consumption and populates after the top of the hour.

### Debugging Tools
1. **ESP32 Serial Monitor (`115200` baud)**: Verify `[WiFi] Connected`, `[MQTT] Connected`, and `[PUB]` lines.
2. **MQTT Explorer (GUI)** or `mosquitto_sub -v`: Visually inspect exact topic tree, retained flags, and JSON syntax.
3. **Home Assistant Logs**: **Settings → System → Logs** (filter by `mqtt` or `template` for Jinja2 parse errors).

### Troubleshooting Table
| Problem | Likely Cause | Fix |
| :--- | :--- | :--- |
| **ESP32 MQTT fails with `rc=5`** | Wrong username/password or `allow_anonymous false` without credentials | Verify `esp32_user` credentials in `.ino` and test with `mosquitto_pub -u esp32_user -P ...`. |
| **ESP32 MQTT fails with `rc=-2`** | Firewall blocking port `1883` or wrong broker LAN IP | Confirm Docker host IP (`ip a` / `ipconfig`), allow TCP `1883` in host firewall. |
| **HA sensors stuck on `Unavailable`** | `home/energy/device/node1/status` is `offline` or missing | Check ESP32 LWT topic matches `availability` topic exactly; verify retained `online` in MQTT Explorer. |
| **HA sensors show `Unknown`** | Telemetry topic mismatch or invalid JSON key | Confirm ESP32 publishes to `home/energy/circuit1/telemetry` with exact keys `current_a`, `power_w`, `energy_kwh`, `voltage_v`. |
| **`Circuit 1 Energy` missing from Energy Dashboard dropdown** | Missing `device_class: energy`, `state_class: total_increasing`, or wrong unit (`kWh`) | Check **Developer Tools → States** for `sensor.circuit_1_energy` attributes; fix YAML and reload. |
| **Energy Dashboard shows `0 kWh` for first 30 min** | HA Long-Term Statistics compiles hourly | Wait until the next top-of-the-hour (up to 60–90 min) after `energy_kwh` starts increasing. |
| **Duplicate entities (`_2` suffix) in HA** | Both Manual YAML and Auto-Discovery enabled for the same circuit | Use **either** Manual YAML **or** Auto-Discovery; clear retained discovery topic with empty `-m "" -r` if switching back to YAML. |
