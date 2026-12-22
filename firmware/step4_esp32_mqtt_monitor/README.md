# Step 4/10: ESP32 Energy Monitor Firmware (Sampling, RMS, kWh & MQTT)

## 1. Dual-Core FreeRTOS Architecture

| Task | Core | Priority | Responsibilities |
| :--- | :---: | :---: | :--- |
| **`samplingTask`** | **Core 1** | 3 (High) | Deterministic 2 kHz ADC1 sampling (`400` samples = `200 ms` = 10 full 50 Hz cycles), dynamic mean subtraction, RMS, power & `kWh` integration, pushing 1 Hz records into RAM ring buffer. Uses `vTaskDelayUntil()` (zero `delay()`). |
| **`commsTask`** | **Core 0** | 1 (Normal) | Non-blocking WiFi & NTP, MQTT reconnect with exponential backoff (2 s → 60 s) + LWT, 1 Hz live publish, throttled offline buffer drain (max 5 msgs/s), MQTT config updates, and 60 s NVS `kWh` persistence. |

### Why Separate Cores?
- ESP32's WiFi/TCP-IP stack runs on **Core 0** and generates multi-millisecond RF/LWIP interrupts during beacons, roaming, or broker reconnects.
- Running ADC sampling on **Core 1** eliminates timing jitter across the 500 µs sample intervals, guarantees uninterrupted `kWh` accumulation during WiFi/MQTT outages, and (combined with using **ADC1 `GPIO34`** only) completely avoids ESP32's ADC2/WiFi hardware conflict.

---

## 2. How to Flash & Configure

### Prerequisites (Arduino IDE 2.x or PlatformIO)
1. Install **ESP32 Board Package** (`esp32` by Espressif Systems, v2.0.14+ or v3.0.x).
2. Install libraries via Library Manager:
   - **`PubSubClient`** by Nick O'Leary
   - **`ArduinoJson`** by Benoit Blanchon (**v7.x**)
3. Open [step4_esp32_mqtt_monitor.ino](file:///e:/ChatGPT/IoT/4.Smart%20Home%20Energy%20Monitoring%20System/firmware/step4_esp32_mqtt_monitor/step4_esp32_mqtt_monitor.ino) and edit Section 1:
   - `WIFI_SSID`, `WIFI_PASS`
   - `MQTT_BROKER` (local Mosquitto LAN IP, e.g. `192.168.1.100`), `MQTT_PORT` (`1883`)
   - `MQTT_USER`, `MQTT_PASS` (leave empty if Mosquitto allows anonymous local connections)
4. Select board **ESP32 Dev Module**, upload speed `921600` (or `115200`), and click **Upload**.
5. Open **Serial Monitor** at **`115200` baud**.

### Updating Calibration / PF / Voltage Over MQTT (No Re-Flash)
Publish to `home/energy/device/node1/config/set`:
```json
{"factor": 0.0512, "pf": 0.95, "voltage": 230.0, "deadband": 0.06, "name": "circuit1"}
```
ESP32 validates bounds, persists to NVS only if values changed, and replies on `home/energy/device/node1/config/ack`.

---

## 3. Expected Serial Monitor Sample Log

```text
=== Step 4/10: ESP32 Smart Energy Monitor (Dual-Core + MQTT) ===
[NVS] Restored: name=circuit1 factor=0.0500 V=230.0 PF=0.95 deadband=0.06A kWh=1.2340
[WiFi] Connected! IP: 192.168.1.42, RSSI: -54 dBm
[MQTT] Connected, published online (LWT armed), subscribed config/set
[PUB] I=4.32A | P=943.9W | E=1.2343kWh | V=230V | ts=1734785001 | buf=0
[PUB] I=4.31A | P=941.7W | E=1.2345kWh | V=230V | ts=1734785002 | buf=0
[PUB] I=4.33A | P=946.1W | E=1.2348kWh | V=230V | ts=1734785003 | buf=0
... (60 seconds elapsed) ...
[NVS] Persisted cumulative energy: 1.2498 kWh
... (WiFi drops for 12 seconds — Core 1 keeps sampling & buffering) ...
[WiFi] Reconnecting (backoff 2s)...
[WiFi] Connected! IP: 192.168.1.42, RSSI: -56 dBm
[MQTT] Connected, published online (LWT armed), subscribed config/set
[PUB-BUF] I=4.32A | P=943.9W | E=1.2501kWh | V=230V | ts=1734785064 | buf=11
[PUB-BUF] I=4.32A | P=943.9W | E=1.2503kWh | V=230V | ts=1734785065 | buf=10
...
[PUB] I=4.31A | P=941.7W | E=1.2532kWh | V=230V | ts=1734785076 | buf=0
```

---

## 4. Error Handling Matrix

| Failure Mode | Detection Mechanism | Recovery & Data Protection |
| :--- | :--- | :--- |
| **WiFi Drop / Router Reboot** | `WiFi.status() != WL_CONNECTED` | Non-blocking exponential backoff (`2 s → 4 s → ... → 60 s`). Core 1 sampling & `kWh` integration continue uninterrupted; readings buffer in 500-slot RAM ring buffer. |
| **MQTT Broker Down** | `!g_mqtt.connected()` | Broker immediately publishes LWT `offline` (retained). ESP32 retries with exponential backoff; upon reconnect publishes `online` (retained) and drains buffered records at ≤ 5 msgs/s. |
| **Ring Buffer Overflow (> 8.3 min outage)** | `g_ringCount == 500` | Circular overwrite drops oldest 1-second snapshots (`g_droppedRecords++`), while cumulative `g_energyKwh` remains 100% accurate and never loses total energy. |
| **Unexpected Power Cut** | NVS recovery on boot | Restores `c1_kwh` saved within the last ≤ 60 s (max possible loss: < 60 s of energy). Clean `REBOOT` / `SAVE` persists immediately. |
| **Malformed / Out-of-Bounds MQTT Config** | JSON parse + range validation | Rejects invalid values (`factor`, `pf`, `voltage`, `deadband`), keeps active config untouched, and publishes `{"status":"error"}` to `config/ack`. |
| **Task Hang / Deadlock** | ESP32 Hardware Task Watchdog (15 s) | Both Core 1 and Core 0 tasks must reset TWDT every cycle; any hang triggers automatic watchdog reboot. |
| **NTP Not Synced Yet** | `time(&now) <= 1700000000` | Falls back safely to uptime seconds until NTP syncs, preventing blocked sampling. |
| **Corrupted / NaN NVS Value** | `isnan(g_energyKwh) \|\| g_energyKwh < 0` | Resets `g_energyKwh` to `0.0` cleanly instead of propagating `NaN` into JSON payloads. |
