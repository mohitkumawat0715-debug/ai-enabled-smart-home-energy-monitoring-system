# Step 6/10 (Revised): Native Windows InfluxDB v2, Telegraf & Grafana (No Docker)

> **Storage Budget Honored**: Zero Docker. All 3 tools are lightweight native Windows ZIP/EXE installs totaling **~280–330 MB** (`InfluxDB ~100 MB` + `Telegraf ~50 MB` + `Grafana ~150 MB`), well under the 500 MB limit.

---

## 1. InfluxDB v2 OSS — Native Windows Setup (~100 MB)

### 1.1 Download & Extract (Portable ZIP — No Installer Needed)
1. Download **InfluxDB v2.7.x (Windows amd64 ZIP)** (~100 MB) from [portal.influxdata.com/downloads](https://portal.influxdata.com/downloads/).
2. Extract to `C:\energy_stack\influxdb2\`.
3. Start InfluxDB from PowerShell:
   ```powershell
   cd C:\energy_stack\influxdb2
   .\influxd.exe
   ```
4. Open **`http://localhost:8086`** in your browser and click **Get Started**:
   - **Username**: `admin` (choose a strong password)
   - **Initial Organization Name**: `home`
   - **Initial Bucket Name**: `energy`
5. **Set 30-Day Retention Policy** on `energy`:
   - Go to **Load Data → Buckets → `energy` → Settings** → set **Delete Data** = **Older than 30 days**.
6. **Create Long-Term Bucket (`energy_daily`)**:
   - Click **+ Create Bucket** → Name: `energy_daily`, Delete Data: **Older than 1 year** (or **Never**).
7. **Generate API Token for Telegraf & Grafana**:
   - Go to **Load Data → API Tokens → + Generate API Token → Custom API Token**:
     - Description: `telegraf-energy-rw` → Permissions: **Write** on `energy`, **Read** on `energy` & `energy_daily`.
     - Copy the generated token immediately (shown only once!).

### 1.2 Lightweight Fallback (If InfluxDB Feels Too Heavy on Laptop)
- **Alternative**: Uncomment `[[outputs.file]]` (`data_format = "csv"`) in `telegraf.conf` or write to a local **SQLite** file via a tiny Python subscriber.
- **Pros**: Near-zero RAM (~5 MB), instant Excel/Python analysis, tiny footprint.
- **Cons**: No native Flux downsampling, no automatic 30-day TTL retention, and Grafana requires a SQLite/CSV plugin instead of built-in InfluxDB support. **First preference remains InfluxDB v2.**

---

## 2. Telegraf — Native Windows MQTT-to-InfluxDB Bridge (~50 MB)

### 2.1 Install & Configure
1. Download **Telegraf Windows amd64 ZIP** (~50 MB, single `telegraf.exe`) from [portal.influxdata.com/downloads](https://portal.influxdata.com/downloads/).
2. Extract to `C:\energy_stack\telegraf\`.
3. Copy [telegraf.conf](file:///e:/ChatGPT/IoT/4.Smart%20Home%20Energy%20Monitoring%20System/telegraf/telegraf.conf) to `C:\energy_stack\telegraf\telegraf.conf`.
4. Edit two placeholders in `telegraf.conf`:
   - `password = "REPLACE_WITH_STEP5_PASSWORD"` (your Step 5 Mosquitto `hauser` password)
   - `token = "REPLACE_WITH_INFLUXDB_API_TOKEN"` (your InfluxDB v2 API token)

### 2.2 How Telegraf Parses the ESP32 JSON
Input JSON on `home/energy/circuit1/telemetry`:
`{"circuit":1,"current_a":4.32,"power_w":943.9,"energy_kwh":1.234,"voltage_v":230,"timestamp":1734785001}`
- **Measurement**: `energy_telemetry`
- **Tag** (indexed for fast Grafana grouping): `circuit="1"` (promoted from numeric JSON via `[[processors.converter]]`)
- **Fields** (time-series values): `current_a`, `power_w`, `energy_kwh`, `voltage_v`
- **Timestamp**: Parsed directly from ESP32 `timestamp` (Unix seconds), so offline ring-buffer backfills land at their exact historical timestamps!

### 2.3 Test & Run Telegraf
```powershell
cd C:\energy_stack\telegraf

# Dry-run test (validates config & prints parsed Influx Line Protocol to console without writing)
.\telegraf.exe --config .\telegraf.conf --test --test-wait 5

# Run live bridge
.\telegraf.exe --config .\telegraf.conf
```
*(Optional Windows Service install in Admin PowerShell: `.\telegraf.exe --service install --config C:\energy_stack\telegraf\telegraf.conf` then `net start telegraf`.)*

---

## 3. Grafana OSS — Native Windows Dashboards (~150 MB)

### 3.1 Install & Start
1. Download **Grafana OSS Windows Standalone ZIP** (~150 MB) from [grafana.com/grafana/download?platform=windows](https://grafana.com/grafana/download?platform=windows).
2. Extract to `C:\energy_stack\grafana\`.
3. Start Grafana:
   ```powershell
   C:\energy_stack\grafana\bin\grafana-server.exe
   ```
4. Open **`http://localhost:3000`** → login `admin` / `admin` (set new password).

### 3.2 Add InfluxDB v2 Data Source (Flux)
1. Go to **Connections → Data sources → Add data source → InfluxDB**.
2. Configure:
   - **Query Language**: `Flux`
   - **URL**: `http://localhost:8086`
   - **Organization**: `home`
   - **Token**: `<your InfluxDB API token>`
   - **Default Bucket**: `energy`
3. Click **Save & test** → confirm green `datasource is working. 2 buckets found`.

### 3.3 One-Click Dashboard Import & Copy-Paste Flux Queries
Import [smart-energy-dashboard.json](file:///e:/ChatGPT/IoT/4.Smart%20Home%20Energy%20Monitoring%20System/grafana/smart-energy-dashboard.json) via **Dashboards → New → Import → Upload dashboard JSON file** and select your InfluxDB datasource.

**Panel 1 — Real-Time Power (W), Last 1 Hour (Per Circuit):**
```flux
from(bucket: "energy")
  |> range(start: -1h)
  |> filter(fn: (r) => r._measurement == "energy_telemetry" and r._field == "power_w")
  |> aggregateWindow(every: 5s, fn: mean, createEmpty: false)
  |> group(columns: ["circuit"])
  |> yield(name: "power_w")
```

**Panel 2 — Daily kWh Bar Chart, Last 7 Days (Per Circuit):**
```flux
from(bucket: "energy")
  |> range(start: -7d)
  |> filter(fn: (r) => r._measurement == "energy_telemetry" and r._field == "energy_kwh")
  |> group(columns: ["circuit"])
  |> aggregateWindow(every: 1d, fn: spread, createEmpty: false)
  |> yield(name: "daily_kwh")
```

**Panel 3 — Peak Time Analysis, Hourly Max Power (W):**
```flux
from(bucket: "energy")
  |> range(start: -7d)
  |> filter(fn: (r) => r._measurement == "energy_telemetry" and r._field == "power_w")
  |> group(columns: ["circuit"])
  |> aggregateWindow(every: 1h, fn: max, createEmpty: false)
  |> yield(name: "hourly_peak_w")
```

**Panel 4 — Per-Circuit Comparison, Total kWh Share (%):**
```flux
from(bucket: "energy")
  |> range(start: -7d)
  |> filter(fn: (r) => r._measurement == "energy_telemetry" and r._field == "energy_kwh")
  |> group(columns: ["circuit"])
  |> spread()
  |> yield(name: "circuit_share_kwh")
```

---

## 4. Storage Estimate & Downsampling Task (Laptop Disk Protection)

### 4.1 Storage Estimate (1 Circuit @ 1 Hz)
- **Rate**: $1\text{ msg/s} \times 86{,}400\text{ s/day} = \mathbf{86{,}400\text{ points/day}}$ (4 float fields = 345,600 values/day).
- **InfluxDB v2 TSM Compressed Size**: ~12–20 bytes/point on disk → **~1.2 – 2.0 MB/day** per circuit (~3 MB/day worst-case with WAL/index overhead).
- **30-Day Retention Total**:
  - 1 circuit @ 1 Hz: **~40–65 MB**
  - 4 circuits @ 1 Hz: **~160–260 MB**
- **Why 30-Day Retention Only?** Keeping 1-second raw data forever would grow to ~0.7–1.1 GB/year per circuit (~3–4.5 GB/year for 4 circuits) and slow down yearly queries on a laptop with 14 GB free. Keeping 30 days of high-res data + 1 year of daily rollups caps total DB size under **~300 MB**.

### 4.2 InfluxDB Downsampling Task (Daily kWh → `energy_daily`)
In InfluxDB UI (**Tasks → + Create Task → New Task**, Schedule: `Every 1d` at `00:05`):
```flux
option task = {name: "downsample_daily_kwh", every: 1d, offset: 5m}

from(bucket: "energy")
  |> range(start: -24h)
  |> filter(fn: (r) => r._measurement == "energy_telemetry" and r._field == "power_w")
  |> group(columns: ["circuit"])
  |> integral(unit: 1h)
  |> map(fn: (r) => ({r with _field: "daily_kwh", _value: r._value / 1000.0}))
  |> to(bucket: "energy_daily", org: "home")
```
*(Downsampled `energy_daily` consumes **< 50 KB per year**!)*

---

## 5. End-to-End Testing & Troubleshooting

### Verification Checklist
- [ ] **Mosquitto**: `mosquitto_sub -h localhost -t "home/energy/#" -u hauser -P ...` shows live 1 Hz JSON.
- [ ] **Telegraf**: `telegraf --config telegraf.conf --test --test-wait 5` prints `> energy_telemetry,circuit=1 current_a=...,power_w=...,energy_kwh=...,voltage_v=...`.
- [ ] **InfluxDB Data Explorer**: Open `http://localhost:8086` → **Data Explorer** → bucket `energy` → measurement `energy_telemetry` → Submit shows live graph.
- [ ] **Grafana**: Open `http://localhost:3000` → **AI Enabled Smart Home Energy Monitoring System (Step 6)** renders all 4 panels with live data.

### Troubleshooting Table
| Problem | Cause | Fix |
| :--- | :--- | :--- |
| **Telegraf `--test` prints nothing** | Wrong MQTT credentials, Mosquitto stopped, or topic mismatch | Check `net start mosquitto`; verify ESP32 publishes to `home/energy/circuit1/telemetry` (matches `home/energy/+/telemetry`). |
| **`circuit` shows as field instead of tag** | Missing `[[processors.converter]]` block in `telegraf.conf` | Keep `[[processors.converter]]` (`tag = ["circuit"]`) so numeric `"circuit": 1` converts to an InfluxDB tag. |
| **Telegraf logs `401 Unauthorized` writing to InfluxDB** | Invalid/expired API token or wrong `organization`/`bucket` name | Regenerate token in InfluxDB UI with Write permission on bucket `energy` and org `home`. |
| **Grafana shows `No data`** | Time range mismatch, wrong ESP32 timestamp (NTP not synced → 1970 epoch!), or wrong bucket | Check ESP32 Serial log: `ts=` must be current Unix epoch (`> 1700000000`); inspect raw points in InfluxDB Data Explorer. |
| **Port 8086 or 3000 already in use** | Another service bound to port | Change InfluxDB `--http-bind-address=:8087` or Grafana `conf/custom.ini` `http_port = 3001`. |
