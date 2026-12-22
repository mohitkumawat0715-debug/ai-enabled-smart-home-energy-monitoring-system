# Step 10/10 (Final): Enclosure, OTA, Native Windows Services & 7-Day Validation

> **Zero Docker Constraint**: All backend services run natively on Windows with auto-start, crash recovery, persistent data directories, and a rolling `< 100 MB/day` nightly backup script.

---

## 1. Hardware — Enclosure, Cable Management & Safety Packaging

### 1.1 Enclosure Layout Diagram (Mounted OUTSIDE Metal DB Box)
> Mounting inside a metal DB box creates a Faraday cage that kills ESP32 2.4 GHz WiFi and places low-voltage electronics dangerously close to exposed busbars. Mount the **IP65 ABS enclosure** on the wall adjacent to the DB box. *(Optional alternative: low-voltage DIN-rail plastic enclosure mounted in a dedicated low-voltage compartment).*

```text
  +-------------------------------------------------------------------+
  |  IP65 ABS ENCLOSURE (150 x 110 x 70 mm, UL94-V0 Flame Retardant)  |
  |                                                                   |
  |   +---------------------------+      +-------------------------+  |
  |   |  ESP32 DevKit V1          |      |  Perfboard / PCB        |  |
  |   |  (PCB Antenna near top    | I2C  |  - ADS1115 (0x48)       |  |
  |   |   ABS wall — NO metal!)   |<---->|  - 4x Burden (20Ω)      |  |
  |   +---------------------------+      |  - 4x Bias + Clamp      |  |
  |          ^                           |  - 4x Screw Terminals   |  |
  |          | Isolated 5V USB           +----+----+----+----+-----+  |
  |          |                                |    |    |    |        |
  +------[PG7 Gland]---------------------[PG9 Rubber Grommets]--------+
             |                             |    |    |    |
     BIS-Certified 5V 2A            Twisted-Pair CT Leads (Strain-Relieved)
      Isolated Adapter              C1-Main  C2-AC  C3-Geyser  C4-Fridge
                                    (Bottom-facing 3mm vent holes only)
```

### 1.2 Enclosure Parts List
| Item | Qty | Specification | Approx Cost (INR) |
| :--- | :---: | :--- | :---: |
| **ABS IP65 Junction Box** | 1 | `150 × 110 × 70 mm`, flame-retardant ABS | ₹300 |
| **Rubber Grommets / PG7–PG9 Cable Glands** | 5 | Protects CT & 5 V USB leads from sharp edges + strain relief | ₹80 |
| **Nylon Cable Ties & Adhesive Mounts** | 1 pack | Keeps CT twisted pairs neat and separated from mains | ₹50 |
| **Printable Waterproof Labels** | 1 sheet | Channel IDs + High-Voltage/CT warning tags | ₹40 |

### 1.3 Printable Channel & Safety Label Template
Print on sticker paper, laminate with clear tape, and apply to both the screw terminals inside the box and each CT cable near the clamp:

```text
+--------------------+  +--------------------+  +--------------------+  +--------------------+
| C1 - MAIN FEEDER   |  | C2 - BEDROOM AC    |  | C3 - GEYSER/HEATER |  | C4 - FRIDGE / LOAD |
| Pin: ADS1115 A0    |  | Pin: ADS1115 A1    |  | Pin: ADS1115 A2    |  | Pin: ADS1115 A3    |
| Burden: 20Ω (1%)   |  | Burden: 20Ω (1%)   |  | Burden: 20Ω (1%)   |  | Burden: 20Ω (1%)   |
+--------------------+  +--------------------+  +--------------------+  +--------------------+

+-----------------------------------------------------------------+
|  ⚠️ WARNING: LIVE CURRENT TRANSFORMER LEADS                     |
|  DO NOT DISCONNECT CT TERMINALS WHILE CIRCUIT MCB IS ON.        |
|  ESP32 POWER: ISOLATED 5V DC ONLY — NO DIRECT 230V MAINS.       |
+-----------------------------------------------------------------+
```

### 1.4 Final Pre-Close Safety Checklist (Mandatory Before Closing Lid)
- [ ] **Burden Resistors Soldered**: Verified with multimeter (`~20 Ω`) across every CT terminal before clamping.
- [ ] **No Open-Circuited CT**: Every clamped CT is firmly screwed into `J1–J4` with tug-tested strain relief.
- [ ] **Isolated 5 V Adapter**: BIS/UL/CE-certified 5 V 2 A adapter used; zero non-isolated power supplies.
- [ ] **Zero Bare Mains**: No 230 V conductors enter the ABS enclosure; only insulated low-voltage CT leads pass through rubber grommets.
- [ ] **Cable Separation**: Twisted-pair CT leads routed away from DB busbars and parallel mains bundles.
- [ ] **Ventilation & Drip Loop**: Small 3 mm vent holes drilled on the **bottom face only** (no water ingress); external cables form a drip loop before entering glands.

---

## 2. Firmware OTA (Over-The-Air Remote Updates) & Versioning

Drop-in header: [ota_helper.h](file:///e:/ChatGPT/IoT/4.Smart%20Home%20Energy%20Monitoring%20System/firmware/step10_ota_module/ota_helper.h)

### 2.1 How to Update Firmware Without a USB Cable (Arduino IDE)
1. Flash your ESP32 **once via USB** with `ota_helper.h` included and Partition Scheme set to **`Default 4MB with spiffs (1.2MB APP/1.5MB SPIFFS)`** (provides dual OTA slots: `app0` and `app1`).
2. Ensure your laptop and ESP32 are on the same 2.4 GHz WiFi network (and Windows Firewall allows mDNS / UDP 5353 & TCP 3232).
3. In Arduino IDE: go to **Tools → Port → Network Ports → `energy-node1 at 192.168.1.xx`**.
4. Click **Upload** → enter `OTA_PASSWORD` when prompted.
5. ESP32 pauses sampling (`g_otaInProgress = true`), writes new firmware to the inactive OTA partition, and reboots.

### 2.2 Automatic Dual-Partition Rollback
- On first boot into a new OTA partition, the ESP32 bootloader marks it `PENDING_VERIFY`.
- Only after WiFi and MQTT connect cleanly does firmware call `esp_ota_mark_app_valid_cancel_rollback()` and publish `home/energy/device/node1/firmware_version = "v1.0.0"` (retained).
- If the new firmware crashes, hangs (Watchdog reset), or fails to connect before confirmation, the bootloader **automatically rolls back to the previous working partition** on the next reboot.

### 2.3 Semantic Versioning Rules
- **`v1.0.0` → `v1.0.1` (PATCH)**: Bug fixes, calibration tweaks, watchdog/reconnect patches (no MQTT schema change).
- **`v1.0.0` → `v1.1.0` (MINOR)**: New backward-compatible features (e.g., adding ADS1115 channels 5–8 or PZEM `power_factor` field).
- **`v1.0.0` → `v2.0.0` (MAJOR)**: Breaking MQTT topic or JSON schema changes.

---

## 3. Native Windows Services Setup (No Docker, Auto-Start & Crash Recovery)

### 3.1 Persistent Data Folders (NEVER in `%TEMP%`)
| Service | Binary Path | Persistent Data Folder | Default Port |
| :--- | :--- | :--- | :---: |
| **Mosquitto** | `C:\mosquitto\mosquitto.exe` | `C:\mosquitto\data` | `1883` |
| **InfluxDB v2** | `C:\energy_stack\influxdb2\influxd.exe` | `C:\energy_stack\influxdb2\data` | `8086` |
| **Telegraf** | `C:\energy_stack\telegraf\telegraf.exe` | `C:\energy_stack\telegraf\telegraf.conf` | — |
| **Grafana OSS** | `C:\energy_stack\grafana\bin\grafana-server.exe` | `C:\energy_stack\grafana\data` | `3000` |

### 3.2 Register All 4 Services for Auto-Start on Boot (Using NSSM, ~300 KB)
Download **NSSM** (`nssm.exe`, ~300 KB) from [nssm.cc](https://nssm.cc/download) to `C:\energy_stack\nssm.exe`, then run in **Admin PowerShell**:

```powershell
# 1. Mosquitto (already installs as a Windows Service; set Automatic + Recovery)
Set-Service -Name mosquitto -StartupType Automatic
sc.exe failure mosquitto reset= 86400 actions= restart/5000/restart/15000/restart/30000

# 2. InfluxDB v2 (explicit persistent engine/bolt paths)
C:\energy_stack\nssm.exe install InfluxDB "C:\energy_stack\influxdb2\influxd.exe" "--bolt-path C:\energy_stack\influxdb2\data\influxd.bolt --engine-path C:\energy_stack\influxdb2\data\engine"
C:\energy_stack\nssm.exe set InfluxDB Start SERVICE_AUTO_START
sc.exe failure InfluxDB reset= 86400 actions= restart/5000/restart/15000/restart/30000

# 3. Telegraf (native Windows service installer)
C:\energy_stack\telegraf\telegraf.exe --service install --config C:\energy_stack\telegraf\telegraf.conf
Set-Service -Name telegraf -StartupType Automatic
sc.exe failure telegraf reset= 86400 actions= restart/5000/restart/15000/restart/30000

# 4. Grafana OSS
C:\energy_stack\nssm.exe install Grafana "C:\energy_stack\grafana\bin\grafana-server.exe" "--homepath C:\energy_stack\grafana"
C:\energy_stack\nssm.exe set Grafana Start SERVICE_AUTO_START
sc.exe failure Grafana reset= 86400 actions= restart/5000/restart/15000/restart/30000

# Start all 4 services
Start-Service mosquitto, InfluxDB, telegraf, Grafana
```

### 3.3 Service Health Monitoring Checklist
- **Services UI**: Press `Win + R` → `services.msc` → confirm `mosquitto`, `InfluxDB`, `telegraf`, `Grafana` are all **Running** (`Automatic`).
- **Quick PowerShell Check**: `Get-Service mosquitto, InfluxDB, telegraf, Grafana`
- **Web Endpoints**: `http://localhost:8086` (InfluxDB UI) and `http://localhost:3000` (Grafana Dashboards).

---

## 4. Nightly Lightweight Backup (< 100 MB/Day)

Backup script: [nightly_backup.bat](file:///e:/ChatGPT/IoT/4.Smart%20Home%20Energy%20Monitoring%20System/scripts/nightly_backup.bat)

- **What it backs up**: InfluxDB hot backup (`energy` + `energy_daily`), `grafana.db` + `custom.ini`, `mosquitto.conf` + `password.txt`, `telegraf.conf`, and ESP32 `.bin` firmware files.
- **Estimated Daily Size**: **~15–65 MB** (for 1–4 circuits within 30-day retention); auto-prunes backups older than 7 days.
- **Schedule Daily at 2:00 AM (Admin PowerShell)**:
  ```powershell
  schtasks /Create /TN "EnergyMonitor_NightlyBackup" /TR "\"E:\ChatGPT\IoT\4.AI Enabled Smart Home Energy Monitoring System\scripts\nightly_backup.bat\"" /SC DAILY /ST 02:00 /RL HIGHEST /F
  ```
  *(Edit `BACKUP_ROOT` in `nightly_backup.bat` to point to your `D:` drive or Google Drive sync folder).*

---

## 5. 7-Day Validation Procedure & Report Template

Before declaring the system production-ready, record daily totals at the **exact same time each morning (e.g., 08:00 AM)** for 7 consecutive days against your **Utility Meter** (or a calibrated reference Smart Plug).

$$\text{Error (\%)} = \frac{\text{Our Daily kWh} - \text{Reference Daily kWh}}{\text{Reference Daily kWh}} \times 100$$

- **Pass Targets**: **`≤ ±5–8%`** for CT-only apparent power (Steps 1–7); **`≤ ±2%`** for True Power PZEM/SDM120 (Step 9).

| Day | Date | Our System (kWh) | Utility Meter / Ref (kWh) | Error (%) | Pass / Fail | Notes (AC/Geyser/Voltage) |
| :---: | :---: | :---: | :---: | :---: | :---: | :--- |
| **1** | `____-__-__` | `____.__` | `____.__` | `___._%` | `[ ]` | |
| **2** | `____-__-__` | `____.__` | `____.__` | `___._%` | `[ ]` | |
| **3** | `____-__-__` | `____.__` | `____.__` | `___._%` | `[ ]` | |
| **4** | `____-__-__` | `____.__` | `____.__` | `___._%` | `[ ]` | |
| **5** | `____-__-__` | `____.__` | `____.__` | `___._%` | `[ ]` | |
| **6** | `____-__-__` | `____.__` | `____.__` | `___._%` | `[ ]` | |
| **7** | `____-__-__` | `____.__` | `____.__` | `___._%` | `[ ]` | |
| **Avg** | **7-Day Total** | **`____.__`** | **`____.__`** | **`___._%`** | **`[ ]`** | **Final Sign-Off** |

### Troubleshooting If Error > 8%
1. **Consistent +10% to +25% over-reporting**: Lower configured `pf` (e.g., from `0.95` to `0.85` for inductive-heavy circuits) via MQTT `config/set`, or check if actual local grid voltage averages `215 V` instead of `230 V`.
2. **Consistent under-reporting**: Verify CT ferrite core is latched completely flush (any air gap reduces output) and check for double-burden on `SCT-013-050`.
3. **Drifting / missing kWh overnight**: Check `home/energy/device/node1/status` for dropouts, verify laptop didn't sleep (stopping Telegraf/InfluxDB), and re-check `deadbandA` (`0.03–0.06 A`).
4. **Still > 8% on heavy inverter/motor loads**: Upgrade main feeder to Step 9 **PZEM-004T v3** or **SDM120 DIN meter** (via licensed electrician) for true PF/Vrms metering.
