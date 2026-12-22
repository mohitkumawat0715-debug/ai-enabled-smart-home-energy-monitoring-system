# ⚡ AI Enabled Smart Home Energy Monitoring System

[![ESP32](https://img.shields.io/badge/MCU-ESP32-blue?logo=espressif)](https://www.espressif.com/)
[![MQTT](https://img.shields.io/badge/Protocol-MQTT%20%2F%20WebSockets-purple?logo=eclipsemosquitto)](https://mosquitto.org/)
[![Grafana](https://img.shields.io/badge/Analytics-Grafana%20Direct%20MQTT-orange?logo=grafana)](https://grafana.com/)
[![Home Assistant](https://img.shields.io/badge/Automation-Home%20Assistant-41BDF5?logo=homeassistant)](https://www.home-assistant.io/)

A modular, non-invasive, safety-first **IoT Smart Home Energy Monitoring & Control System** supporting real-time per-appliance metering (**Main, AC, Fridge**), live remote **Relay ON/OFF** control, automated **> 2000 W overload cut-off**, built-in **7-day IndexedDB history** (zero Docker / zero heavy DB required), and optional **Grafana Direct MQTT** & **Home Assistant** integration.

---

## 📸 Screenshots & Architecture

### Live Energy Dashboard (`index.html`)
![AI Enabled Smart Home Energy Monitoring System](images/dashboard.png)

### Hardware & IoT Architecture Diagram
![Hardware Setup Diagram](images/hardware-setup.png)

---

## ✨ Key Features

- **Per-Appliance Multi-Circuit Monitoring**: Independent live **Power (W)**, **Voltage (V)**, **Current (A)**, **Today kWh**, and **Today Cost (₹8/unit)** cards for **Main**, **AC**, and **Fridge** (scalable up to 8 circuits via dual ADS1115).
- **Remote Relay Control**: Dedicated **Relay ON / OFF** buttons per circuit over MQTT (`home/relay/main`, `home/relay/ac`, `home/relay/fridge`) with live state sync.
- **Automated Overload Protection**: Continuous `> 2000 W` detection for `60 seconds` triggers a prominent **RED Alert Banner**, automatically publishes `"OFF"` to that circuit's relay, and logs timestamped alerts in **Alert History**.
- **Built-In 7-Day History (No Docker / No InfluxDB Required)**: Automatically saves power snapshots every 10 seconds to browser **IndexedDB** with **Last 1 Hour | Last 24 Hours | Last 7 Days** graph views (`0 – 2500 W` Y-axis) that survive page refreshes.
- **Zero-Touch Grafana Direct MQTT**: Optional one-command PowerShell setup (`scripts/setup-grafana-mqtt.ps1`) installs `grafana-mqtt-datasource` and auto-imports the live Grafana dashboard directly from Mosquitto (`tcp://localhost:1883`).
- **Production ESP32 Firmware Suite**: Dual-core FreeRTOS sampling (`Core 1` ADC / ADS1115 / PZEM-004T / SDM120 Modbus, `Core 0` WiFi/MQTT/NVS/OTA), 500-record offline ring buffer, 15 s hardware watchdog, and password-protected `ArduinoOTA` with dual-partition rollback.

---

## 🛠️ Tech Stack

| Layer | Technology |
| :--- | :--- |
| **Sensors & Metering** | SCT-013 Split-Core CT Clamps + ADS1115 (16-bit ADC) / PZEM-004T v3 / Eastron SDM120 (Modbus RTU) |
| **Edge Microcontroller** | ESP32-WROOM-32 (Arduino Framework, Dual-Core FreeRTOS, NVS, ArduinoOTA) |
| **Message Broker** | Eclipse Mosquitto 2.x (Native Windows — TCP `1883` + WebSockets `9001`) |
| **Live Web Dashboard** | HTML5, CSS3 (Responsive Dark UI), JavaScript, `mqtt.js`, `Chart.js`, `IndexedDB` + `localStorage` |
| **Optional Analytics & Automation** | Grafana OSS (Direct MQTT Plugin / InfluxDB v2 + Telegraf), Home Assistant (Energy Dashboard + Alerts) |
| **Hardware Simulator** | Python 3 + `paho-mqtt` (3-circuit simulator with live relay feedback) |

---

## 📡 MQTT Topics

### Live Web Dashboard & 3-Circuit Simulator
| Topic | Direction | Payload Example | Purpose |
| :--- | :---: | :--- | :--- |
| `home/energy/main` | ESP32 → Broker | `{"power_w":985.4,"voltage":231.2,"current":4.26}` | Main circuit live telemetry |
| `home/energy/ac` | ESP32 → Broker | `{"power_w":1940.0,"voltage":230.5,"current":8.42}` | AC circuit live telemetry |
| `home/energy/fridge` | ESP32 → Broker | `{"power_w":178.2,"voltage":231.0,"current":0.77}` | Fridge circuit live telemetry |
| `home/relay/main` | Dashboard → ESP32 | `ON` / `OFF` | Main relay control & Auto-OFF |
| `home/relay/ac` | Dashboard → ESP32 | `ON` / `OFF` | AC relay control & Auto-OFF |
| `home/relay/fridge` | Dashboard → ESP32 | `ON` / `OFF` | Fridge relay control & Auto-OFF |

### ESP32 Device Health, Config & OTA
| Topic | Payload / Description |
| :--- | :--- |
| `home/energy/circuit{1..8}/telemetry` | Extended JSON (`circuit`, `current_a`, `power_w`, `energy_kwh`, `voltage_v`, `power_factor`, `frequency_hz`, `timestamp`) |
| `home/energy/device/node1/status` | Retained LWT availability (`online` / `offline`) |
| `home/energy/device/node1/config/{set,ack}` | Runtime calibration (`factor`, `pf`, `voltage`, `mode`) without re-flashing |
| `home/energy/device/node1/firmware_version` | Retained semantic version (`v1.0.0`) published after OTA boot confirmation |

---

## 🚀 How to Run (Lightweight Native Windows — Zero Docker)

### 1. Start Eclipse Mosquitto (TCP `1883` + WebSockets `9001`)
Ensure your `mosquitto.conf` includes:
```conf
listener 1883 0.0.0.0
allow_anonymous true

listener 9001
protocol websockets
```
Start Mosquitto:
```powershell
& "C:\Program Files\mosquitto\mosquitto.exe" -c "C:\Users\Ravi\mosquitto.conf" -v
```

### 2. Start the 3-Circuit Simulator (or Flash Real ESP32 Hardware)
```powershell
pip install paho-mqtt
python C:\Users\Ravi\esp32_simulator.py
```

### 3. Open the Live Dashboard
Double-click `index.html` or run:
```powershell
Start-Process ".\index.html"
```
Verify the green **Connected (Live)** badge in the top-right corner. Test **Relay ON/OFF** buttons and watch the 60-second `> 2000 W` AC Auto-OFF alert in action.

### 4. (Optional) One-Click Grafana Direct MQTT Dashboard
```powershell
powershell -ExecutionPolicy Bypass -File ".\scripts\setup-grafana-mqtt.ps1"
```

---

## 📂 Project Structure & 10-Step Engineering Docs

| Path | Description |
| :--- | :--- |
| `index.html` | Complete 3-circuit live MQTT WebSockets dashboard with Relay control, ₹/kWh cost, IndexedDB 7-day history & Auto-OFF alerts |
| `docs/01-architecture-safety-bom.md` – `docs/10-enclosure-ota-deployment.md` | Full 10-step senior engineering documentation (Architecture, Signal Conditioning, Calibration, Safety, BoM, OTA, Validation) |
| `firmware/` | ESP32 Arduino sketches: ADC bench test, NVS calibration, Dual-Core MQTT, 4-Ch ADS1115, PZEM-004T v3, SDM120 Modbus, OTA helper |
| `grafana/` | `mqtt-live-dashboard.json` (Direct MQTT) & `smart-energy-dashboard.json` (InfluxDB Flux) |
| `homeassistant/` | Copy-paste ready `mqtt.yaml`, `helpers.yaml`, `automations.yaml`, and `discovery_payloads.json` |
| `scripts/` | `setup-grafana-mqtt.ps1` (auto Grafana MQTT setup) & `nightly_backup.bat` (lightweight backup) |

---

## ⚠️ Electrical Safety Notice
- **Never** open-circuit a current transformer (`SCT-013`) while clamped onto a live conductor—always solder the burden resistor permanently before clamping.
- **Direct 230 V AC mains wiring** (PZEM-004T voltage taps, SDM120 DIN meters, or mains relays) **must be performed only by a licensed electrician**.
- Always power the ESP32 from a **BIS/UL/CE-certified isolated 5 V adapter** inside a flame-retardant IP65 ABS enclosure mounted outside the metal DB box.
