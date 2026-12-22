# Step 5/10 (Revised): Native Windows Mosquitto (No Docker) & Lightweight HA Plan

> **Constraint Honored**: Zero Docker required. Total local disk footprint is **~75 MB** (`Mosquitto ~15 MB` + `MQTT Explorer ~60 MB`), well under the 100 MB budget.

---

## 1. MQTT Broker — Native Eclipse Mosquitto on Windows (~15 MB)

### 1.1 Install Mosquitto (Windows 64-bit)
1. Download the official Windows installer (`mosquitto-2.x.x-install-windows-x64.exe`, ~15 MB) from [mosquitto.org/download](https://mosquitto.org/download/).
2. Run the installer with default options — install path: `C:\mosquitto` (or `C:\Program Files\mosquitto`; below uses `C:\mosquitto` for clean, space-free paths).
3. Create the persistence folder:
   ```powershell
   New-Item -ItemType Directory -Force -Path "C:\mosquitto\data"
   ```
4. Copy [mosquitto.conf](file:///e:/ChatGPT/IoT/4.Smart%20Home%20Energy%20Monitoring%20System/mosquitto_windows/mosquitto.conf) to `C:\mosquitto\mosquitto.conf`.

### 1.2 Create MQTT Users (`esp32user` & `hauser`)
Open **PowerShell as Administrator** and run:
```powershell
cd C:\mosquitto

# Create password file and add ESP32 user (prompts for password)
.\mosquitto_passwd.exe -c C:\mosquitto\password.txt esp32user

# Add a separate user for Home Assistant / MQTT Explorer (omit -c!)
.\mosquitto_passwd.exe C:\mosquitto\password.txt hauser
```

### 1.3 Allow Port 1883 in Windows Firewall (Required for ESP32 on WiFi)
Without this rule, Windows Defender Firewall blocks incoming LAN connections from the ESP32:
```powershell
New-NetFirewallRule -DisplayName "Mosquitto MQTT 1883" -Direction Inbound -Protocol TCP -LocalPort 1883 -Action Allow
```
Find your laptop's LAN IP (`ipconfig` → look for WiFi `IPv4 Address`, e.g., `192.168.1.50`) and put it in `MQTT_BROKER` in your Step 4 ESP32 firmware.

### 1.4 Start Mosquitto (Windows Service OR Manual)
- **As a Windows Service (Recommended — auto-starts in background)**:
  ```powershell
  net start mosquitto
  ```
  *(To restart after editing `mosquitto.conf`: `net stop mosquitto; net start mosquitto`)*
- **Manual Foreground Mode (Great for live debugging)**:
  ```powershell
  C:\mosquitto\mosquitto.exe -c C:\mosquitto\mosquitto.conf -v
  ```

### 1.5 Verify Broker via CLI
**Terminal 1 — Subscribe to all energy topics:**
```powershell
C:\mosquitto\mosquitto_sub.exe -h localhost -t "home/energy/#" -v -u esp32user -P "YOUR_PASS"
```
**Terminal 2 — Publish a test telemetry message:**
```powershell
C:\mosquitto\mosquitto_pub.exe -h localhost -t "home/energy/device/node1/status" -m "online" -r -u esp32user -P "YOUR_PASS"

C:\mosquitto\mosquitto_pub.exe -h localhost -t "home/energy/circuit1/telemetry" -m '{"circuit":1,"current_a":4.32,"power_w":943.9,"energy_kwh":1.234,"voltage_v":230,"timestamp":1734785001}' -u esp32user -P "YOUR_PASS"
```
**Security check (anonymous must fail with `Connection Refused: not authorised`):**
```powershell
C:\mosquitto\mosquitto_sub.exe -h localhost -t "home/energy/#" -W 2
```

### 1.6 Backup Option: HiveMQ Cloud Free Tier (0 MB Local Install)
If Windows installation or corporate firewall blocks local Mosquitto, use **HiveMQ Cloud Serverless Free Tier** (up to 100 connections / 10 GB/month free, no credit card):
- **Pros**: Zero disk space on laptop, works from anywhere (even outside home LAN), always-on 24/7 even when laptop sleeps, built-in TLS encryption (`port 8883`).
- **Cons**: Requires internet connection (local outages stop publishing), requires `WiFiClientSecure` TLS on ESP32 instead of plain `WiFiClient`, slightly higher latency (~50–150 ms vs <5 ms LAN).

---

## 2. Visual Verification with MQTT Explorer (~60 MB)

1. Download the lightweight **MQTT Explorer** Windows portable/installer (~60 MB) from [mqtt-explorer.com](https://mqtt-explorer.com/).
2. Create a new connection:
   - **Host**: `localhost` (or your laptop LAN IP) | **Port**: `1883`
   - **Username**: `hauser` | **Password**: `<your password>`
   - Click **Connect**.
3. **Expected Topic Tree** (once ESP32 is powered on or test `mosquitto_pub` is sent):
   ```text
   home
    └── energy
         ├── circuit1
         │    ├── telemetry   -> {"circuit":1,"current_a":4.32,"power_w":943.9,"energy_kwh":1.234,"voltage_v":230,"timestamp":1734785001}
         │    ├── power       -> 943.9
         │    ├── current     -> 4.32
         │    └── energy      -> 1.2340
         └── device
              └── node1
                   └── status -> online   (retained)
   ```
4. **JSON Validation Checklist in MQTT Explorer**:
   - Click `home/energy/circuit1/telemetry` → right-hand panel must render **formatted JSON** (no red syntax error).
   - Confirm keys match HA templates exactly: `circuit`, `current_a`, `power_w`, `energy_kwh`, `voltage_v`, `timestamp`.
   - Confirm `home/energy/device/node1/status` has the **`retained`** badge and reads `online`.

---

## 3. Home Assistant — Lightweight Plan (No Laptop Docker)

Since your laptop has limited `C:` space and shouldn't run a heavy VM/Docker stack, use one of these two paths:

- **Option A (Recommended for now — 0 MB on laptop)**: Keep the Home Assistant config files ready in this repo (`homeassistant/mqtt.yaml` & `homeassistant/discovery_payloads.json`). When you later add a **Raspberry Pi (Pi 4 / Pi Zero 2 W)** or **Home Assistant Green**, flash HA OS and drop in the config immediately—zero rework.
- **Option B (Low-cost always-on alternative)**: Repurpose an **old Android phone** (running Home Assistant Core in Termux / Linux Deploy) or a used ₹3,000–₹4,000 mini-PC. *(Note: "Home Assistant Cloud" by Nabu Casa provides remote access for an existing HA device; it does not host a standalone HA server).*

### 3.1 Ready-to-Paste HA Sensor Config (`mqtt.yaml`)
Already prepared and verified in [mqtt.yaml](file:///e:/ChatGPT/IoT/4.Smart%20Home%20Energy%20Monitoring%20System/homeassistant/mqtt.yaml), exposing:
- `Circuit 1 Current` (`A`, `device_class: current`, `state_class: measurement`)
- `Circuit 1 Power` (`W`, `device_class: power`, `state_class: measurement`)
- `Circuit 1 Energy` (`kWh`, `device_class: energy`, `state_class: total_increasing`)
- `Circuit 1 Voltage` (`V`, `device_class: voltage`, `state_class: measurement`)
- `Circuit 1 Apparent Power` (`VA`, `device_class: apparent_power`, template `current * voltage`)
- Every sensor includes `unique_id`, shared `device` metadata (`Smart Energy Monitor Node 1`), and `availability_topic: home/energy/device/node1/status`.

### 3.2 Energy Dashboard Setup Steps (When HA Is Online)
1. **Settings → Devices & Services → + Add Integration → MQTT** → enter Mosquitto IP, port `1883`, `hauser` + password.
2. Copy [mqtt.yaml](file:///e:/ChatGPT/IoT/4.Smart%20Home%20Energy%20Monitoring%20System/homeassistant/mqtt.yaml) into HA `configuration.yaml` and reload MQTT + Template entities.
3. Go to **Settings → Dashboards → Energy → Electricity grid → Add Consumption**.
4. Select **`Circuit 1 Energy` (`sensor.circuit_1_energy`)** (eligible because `state_class: total_increasing` + `device_class: energy` + unit `kWh`).
5. Click **Save** and allow up to 1–2 hours for the first hourly energy bar to render.

---

## 4. MQTT Auto-Discovery (Zero Manual YAML When HA Connects)

Pre-built discovery payloads are saved in [discovery_payloads.json](file:///e:/ChatGPT/IoT/4.Smart%20Home%20Energy%20Monitoring%20System/homeassistant/discovery_payloads.json) under `homeassistant/sensor/energy_node1_c1_{current,power,energy,voltage}/config`.

When published with the **retain (`-r`)** flag (either once via `mosquitto_pub` or by the ESP32 on boot), Home Assistant will automatically create the device and all 4 MQTT sensors the moment it connects to Mosquitto—no manual YAML editing needed. *(Use either Auto-Discovery OR `mqtt.yaml`, not both, to avoid duplicate entities).*

---

## 5. Troubleshooting Table

| Problem | Cause | Fix |
| :--- | :--- | :--- |
| **Mosquitto service fails to start (`Error 1067`)** | Wrong path in `mosquitto.conf`, missing `password.txt`, or missing `C:\mosquitto\data\` folder | Run `C:\mosquitto\mosquitto.exe -c C:\mosquitto\mosquitto.conf -v` in PowerShell to see the exact line error; ensure forward slashes `C:/mosquitto/password.txt` and create `C:\mosquitto\data`. |
| **Mosquitto says `Permission denied` on `password.txt`** | Windows service (`LOCAL SERVICE`) cannot read a file created with restricted ACLs | Right-click `C:\mosquitto` → Properties → Security → grant `Users` / `LOCAL SERVICE` Read access (and Modify on `data\` and `mosquitto.log`). |
| **ESP32 cannot connect (`rc=-2`)** | Windows Defender Firewall blocking port `1883`, or laptop IP changed via DHCP | Run the `New-NetFirewallRule` command in Section 1.3; check `ipconfig` and assign a static DHCP reservation for your laptop in your router. |
| **ESP32 rejected (`rc=5`)** | Bad username/password or `allow_anonymous false` mismatch | Re-verify `esp32user` password with `mosquitto_pub -u esp32user -P ...` and update `MQTT_USER`/`MQTT_PASS` in Step 4 firmware. |
| **HA sensor shows `Unknown` or `Unavailable`** | `home/energy/device/node1/status` is `offline`/missing, or JSON key typo | Inspect `home/energy/#` in MQTT Explorer; verify retained `online` on `status` and exact JSON keys (`current_a`, `power_w`, `energy_kwh`, `voltage_v`). |
