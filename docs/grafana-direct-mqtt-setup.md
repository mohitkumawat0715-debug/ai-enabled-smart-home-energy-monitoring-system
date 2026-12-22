# Grafana Direct MQTT Setup (No Docker, No InfluxDB, No Telegraf)

> **Total Disk Used**: **~165 MB** (`Grafana OSS ZIP ~150 MB` + `grafana-mqtt-datasource plugin ~15 MB`). Zero Docker, zero InfluxDB.

---

## 1. Install Grafana OSS + MQTT Plugin (Native Windows)

1. Download **Grafana OSS Windows Standalone ZIP** from [grafana.com/grafana/download?platform=windows](https://grafana.com/grafana/download?platform=windows) and extract to `C:\energy_stack\grafana\`.
2. Install the official **Grafana MQTT Data Source Plugin** in PowerShell:
   ```powershell
   C:\energy_stack\grafana\bin\grafana.exe cli plugins install grafana-mqtt-datasource
   ```
   *(Agar older Grafana version hai to `grafana-cli.exe plugins install grafana-mqtt-datasource` chalayein.)*
3. Start Grafana:
   ```powershell
   C:\energy_stack\grafana\bin\grafana-server.exe
   ```
4. Browser me **`http://localhost:3000`** kholein → Login: `admin` / `admin`.

---

## 2. Configure MQTT Data Source in Grafana

1. Go to **Connections → Data sources → Add data source → MQTT**.
2. Settings fill karein:
   - **URI**: `tcp://localhost:1883`
     > **Important**: `index.html` browser me WebSockets (`ws://localhost:9001`) use karta hai, jabki Grafana ka backend MQTT plugin seedha TCP (`tcp://localhost:1883`) use karta hai. Aapke [mosquitto.conf](file:///C:/Users/Ravi/mosquitto.conf) me dono ports (`1883` aur `9001`) already ON hain!
   - **Username / Password**: Khali chhod dein (`allow_anonymous true` set hai).
3. Click **Save & test** → green **MQTT Connected** message aayega.

---

## 3. One-Click Import Dashboard (`mqtt-live-dashboard.json`)

1. Grafana me left sidebar → **Dashboards → New → Import**.
2. **Upload dashboard JSON file** par click karein aur select karein:
   [mqtt-live-dashboard.json](file:///e:/ChatGPT/IoT/4.Smart%20Home%20Energy%20Monitoring%20System/grafana/mqtt-live-dashboard.json)
3. Dropdown me apna **MQTT** data source select karein aur **Import** dabayein.

### Dashboard Me Kya Milega (Exact `index.html` Topics)
- **Top 4 Live Cards**: `Main Power (W)`, `AC Power (W)`, `Fridge Power (W)`, `Line Voltage (V)`
- **Main Live Power Graph (0 – 2500 W)**: Teeno topics (`home/energy/main`, `home/energy/ac`, `home/energy/fridge`) ek hi graph par, `2000 W` red alert threshold line ke saath.
- **AC Load Gauge (0 – 2500 W)**: Green `< 1800 W`, Orange `1800–2000 W`, Red `> 2000 W`.
- **Live Current Graph (A)**: Teeno circuits ka live current (`current` field).

> **Note**: Direct MQTT plugin **live streaming** karta hai (in-memory while tab is open). Historical 7-day graph ke liye aapka [index.html](file:///e:/ChatGPT/IoT/4.Smart%20Home%20Energy%20Monitoring%20System/index.html) already IndexedDB me data save kar raha hai!
