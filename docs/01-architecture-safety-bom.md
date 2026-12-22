# Step 1/10: Architecture, Safety & BoM — AI Enabled Smart Home Energy Monitoring System

## 1. System Architecture & Data Flow

### 1.1 Architecture Diagram

```mermaid
flowchart LR
    subgraph DB["Home Distribution Box (Non-Invasive)"]
        CT1["SCT-013-000 CT #1\n(Main / AC)"]
        CT2["SCT-013-000 CT #2\n(Geyser / Kitchen)"]
        CT3["SCT-013-000 CT #3\n(Lighting / Fans)"]
        CT4["SCT-013-000 CT #4..#8\n(Expandable Circuits)"]
    end

    subgraph EDGE["Edge Node (Insulated ABS Enclosure)"]
        BIAS["Burden Resistors +\n1.65V DC Bias & TVS Clamp"]
        ADC["ESP32 ADC1 (Ch 1-6)\nor Dual ADS1115 I2C (Ch 1-8)"]
        MCU["ESP32-WROOM-32\nRMS Calc + kWh Accumulator\nRAM Ring Buffer + NVS"]
        PWR["Isolated 5V 2A\nBIS-Certified Adapter"]
    end

    subgraph SERVER["Home Server / Raspberry Pi (Docker Stack)"]
        MQTT["Eclipse Mosquitto\nMQTT Broker"]
        TEL["Telegraf\nMQTT -> InfluxDB Bridge"]
        INFLUX["InfluxDB v2\nTime-Series DB"]
        GRAF["Grafana\nAnalytics & Dashboards"]
        HA["Home Assistant\nEnergy Dashboard & Automations"]
    end

    CT1 & CT2 & CT3 & CT4 --> BIAS --> ADC --> MCU
    PWR -. "Isolated 5V DC" .-> MCU
    MCU -- "WiFi / MQTT\n(QoS 0/1 + LWT)" --> MQTT
    MQTT -- "Subscribe: home/energy/#" --> TEL --> INFLUX --> GRAF
    MQTT -- "Subscribe + Auto-Discovery" --> HA
```

### 1.2 End-to-End Data Flow
1. **Sensors (SCT-013-000 CTs)**: Clamped around single insulated live (phase) conductors inside the Distribution Box (DB). Output a scaled AC current ($I_s = I_p / 2000$).
2. **Analog Front-End (Burden + Bias)**: Converts CT secondary current into a low-voltage AC signal centered at $V_{\text{bias}} = 1.65\text{ V}$ with overvoltage clamping.
3. **Edge Node (ESP32)**: Samples each enabled circuit over an integer number of 50 Hz mains cycles (e.g., 10 cycles = 200 ms), computes $I_{\text{rms}}$, apparent/estimated real power ($P$), and integrates cumulative energy ($\text{kWh}$). Publishes readings over WiFi to the MQTT broker every 5–10 seconds.
4. **MQTT Broker (Eclipse Mosquitto)**: Decouples the ESP32 from backend consumers, manages device availability via Last Will and Testament (LWT), and fans out telemetry simultaneously to Telegraf and Home Assistant.
5. **Ingestor (Telegraf) → Time-Series DB (InfluxDB v2)**: Telegraf subscribes to `home/energy/#`, parses payloads/topics into structured measurements (`energy_telemetry` tagged by `device` and `circuit`), and batch-writes to InfluxDB v2 with configurable retention policies (e.g., 30 days raw 5 s data, 5 years 1-hour downsampled rollups).
6. **Visualization (Grafana)**: Queries InfluxDB v2 using Flux for load profiles, peak demand heatmaps, circuit-by-circuit breakdown, and estimated electricity bill slab tracking.
7. **Automations (Home Assistant)**: Subscribes to MQTT topics directly (with MQTT Auto-Discovery) to feed the built-in Home Assistant Energy Dashboard and trigger automations (e.g., high-load alerts, geyser auto-off reminders, anomaly/device-offline notifications).

### 1.3 Resilience: WiFi Disconnect, MQTT Reconnect & Offline Buffering
- **Non-Blocking WiFi State Machine**: Sampling and $\text{kWh}$ integration run in a dedicated FreeRTOS task independent of networking. If WiFi drops, the network task retries with exponential backoff (2 s → 4 s → 8 s → capped at 60 s) without blocking ADC sampling or triggering watchdog resets.
- **MQTT Reconnect & LWT**:
  - Connects with a retained **Last Will and Testament (LWT)** publishing `offline` to `home/energy/device/<node_id>/status`. Upon connection, publishes `online` (retained).
  - Non-blocking reconnect loop (retry every 5 s while WiFi is up).
  - Uses **QoS 0** for high-frequency instantaneous telemetry (`power`, `current`, `voltage`) and **QoS 1 + Retained** for cumulative `energy` ($\text{kWh}$) and device `status`.
- **Offline Buffering & Power-Loss Safety**:
  - **RAM Ring Buffer**: Stores up to ~500 timestamped summary records (epoch time from NTP, circuit ID, average W, delta Wh) in a circular buffer during WiFi/broker outages (covers ~40–80 minutes at 5–10 s intervals, or several hours if downsampled to 1-minute buckets while offline).
  - **NVS / LittleFS Persistence**: Cumulative `energy` ($\text{kWh}$) counters per circuit are persisted to ESP32 NVS/LittleFS periodically (e.g., every 15 minutes or every 0.05 kWh delta) with wear-leveling so totals are never lost on power cuts.
  - **Controlled Drain on Reconnect**: Buffered records are drained in throttled batches (e.g., 5 messages/second) to avoid overwhelming the broker or triggering TCP buffer exhaustion.

### 1.4 Scaling from 1 Clamp to 8 Circuits Without Firmware Rewrite
- **Hardware Scaling Path**:
  - **Important ESP32 Constraint**: ESP32 **ADC2 cannot be used when WiFi is active**. Standard ESP32 DevKits expose **6 usable ADC1 pins** (`GPIO32, GPIO33, GPIO34, GPIO35, GPIO36, GPIO39`).
  - **1 to 4 (up to 6) Circuits**: Connect directly to ESP32 ADC1 pins (zero extra ADC IC required for the 4-clamp base build).
  - **Up to 8 Circuits (Full Scalability)**: Pre-wire an I2C header (`GPIO21 SDA`, `GPIO22 SCL`) on the perfboard/PCB for **2× ADS1115** (16-bit, 4-channel I2C ADCs at addresses `0x48` and `0x49`, providing 8 high-precision channels), or a single `CD74HC4051` 8:1 analog multiplexer feeding one ADC1 pin.
- **Config-Driven Firmware (Zero Rewrite)**:
  - Firmware implements a generic Channel Abstraction Layer supporting both `esp32_adc1` and `ads1115` backends.
  - Circuit definitions are stored in a JSON config file on LittleFS (editable via captive-portal Web UI or retained MQTT config topic) containing per-circuit fields: `circuit_id`, `label`, `enabled`, `backend`, `pin_or_ch`, `ct_ratio`, `burden_ohms`, `cal_factor`, `pf_default`, `noise_floor_a`.
  - Enabling circuits 2–8 requires only plugging in the CT + burden resistor and updating the config—no recompilation or reflashing.

---

## 2. MQTT Topic Design

Namespace convention: `home/energy/<scope>/<metric>` (lowercase, singular metrics, explicit units documented in metadata/HA discovery).

### 2.1 Per-Circuit Telemetry Topics
| Topic Pattern | Payload Format | Unit | QoS | Retain | Description |
| :--- | :--- | :--- | :---: | :---: | :--- |
| `home/energy/circuit{1..8}/power` | Float (`1245.6`) | W | 0 | No | Instantaneous active/estimated real power |
| `home/energy/circuit{1..8}/energy` | Float (`142.385`) | kWh | 1 | Yes | Cumulative monotonically increasing energy |
| `home/energy/circuit{1..8}/voltage` | Float (`230.0`) | V | 0 | No | Measured RMS voltage (or configured nominal 230 V) |
| `home/energy/circuit{1..8}/current` | Float (`5.42`) | A | 0 | No | Measured RMS current |
| `home/energy/circuit{1..8}/apparent_power` | Float (`1246.6`) | VA | 0 | No | Apparent power ($V_{\text{rms}} \times I_{\text{rms}}$) |
| `home/energy/circuit{1..8}/power_factor` | Float (`0.95`) | ratio | 0 | No | Measured PF (if voltage sensor present) or configured PF |

### 2.2 Aggregated, Device Health & Control Topics
| Topic Pattern | Payload Format | QoS | Retain | Description |
| :--- | :--- | :---: | :---: | :--- |
| `home/energy/total/power` | Float (`W`) | 0 | No | Sum of enabled branch circuits (or main feeder CT) |
| `home/energy/total/energy` | Float (`kWh`) | 1 | Yes | Total cumulative energy |
| `home/energy/device/{node_id}/status` | `online` / `offline` | 1 | Yes | LWT availability topic |
| `home/energy/device/{node_id}/diagnostics` | JSON (`rssi`, `uptime_s`, `free_heap`, `buffered_msgs`, `fw_ver`) | 0 | No | Edge node health telemetry (every 60 s) |
| `home/energy/device/{node_id}/config/set` | JSON | 1 | No | Runtime circuit/calibration config updates (no reflash) |
| `home/energy/device/{node_id}/batch` | JSON array (timestamped) | 1 | No | Offline buffer drain payload for Telegraf/InfluxDB backfill |
| `homeassistant/sensor/energy_{node_id}_{ch}_{metric}/config` | JSON | 1 | Yes | Home Assistant MQTT Auto-Discovery descriptors |

---

## 3. Sensor Engineering & Signal Conditioning

### 3.1 Selected Sensor: YHDC SCT-013-000 (100A : 50mA)
- **Type**: Non-invasive split-core current transformer (current output, requires external burden resistor).
- **Turns Ratio**: $N = 2000:1$ ($100\text{ A}_{\text{rms}}$ primary $\rightarrow 50\text{ mA}_{\text{rms}}$ secondary).
- **Why `-000` over `-030` (voltage-output variant)?** The `-000` lets us tailor the external burden resistor per circuit (e.g., $22\ \Omega$ for a 100 A main feeder vs. $68\ \Omega$ for a 30 A branch circuit), maximizing ADC resolution without buying different CT models.

### 3.2 Burden Resistor Calculation
For a pure sinusoidal primary current $I_{p,\text{rms}}$:
$$I_{s,\text{rms}} = \frac{I_{p,\text{rms}}}{2000}, \qquad I_{s,\text{peak}} = I_{s,\text{rms}} \times \sqrt{2}$$

With ESP32 $V_{CC} = 3.3\text{ V}$ and midpoint bias $V_{\text{bias}} = 1.65\text{ V}$, the theoretical max peak swing is $1.65\text{ V}$. To avoid ESP32 ADC nonlinearity near the rails, target $V_{\text{peak}} \approx 1.45\text{–}1.55\text{ V}$:

$$R_{\text{burden}} = \frac{V_{\text{peak}}}{I_{s,\text{peak}}}$$

- **Case A — 100 A Main Feeder Circuit**:
  - $I_{s,\text{rms}} = 0.050\text{ A} \implies I_{s,\text{peak}} = 0.07071\text{ A}$
  - $R_{\text{ideal}} = 1.65 / 0.07071 = 23.33\ \Omega \rightarrow$ **Use standard $22\ \Omega$ (1% metal film, 0.25 W or 0.5 W)**.
  - At 100 A: $V_{\text{peak}} = 1.556\text{ V}$ (safe headroom), resistor power dissipation $P = (0.050)^2 \times 22 = 55\text{ mW}$.
- **Case B — 30 A Residential Branch Circuit (AC, Geyser, Sockets — Recommended for better accuracy)**:
  - $I_{s,\text{rms}} = 0.015\text{ A} \implies I_{s,\text{peak}} = 0.02121\text{ A}$
  - $R_{\text{ideal}} = 1.50 / 0.02121 = 70.7\ \Omega \rightarrow$ **Use standard $68\ \Omega$ (1% metal film, 0.25 W or 0.5 W)**.
  - Gives ~3× higher ADC resolution on low-to-medium loads (100 W–5 kW) while safely measuring up to ~32 A RMS before clipping.

### 3.3 ADC Biasing, Sampling & RMS Calculation
- **DC Midpoint Bias Circuit**:
  - Two matched $10\text{ k}\Omega$ (1%) resistors between 3.3 V and GND create $V_{\text{bias}} = 1.65\text{ V}$.
  - Decoupled with a $10\ \mu\text{F}$ electrolytic + $100\text{ nF}$ ceramic capacitor in parallel to GND so the midpoint acts as a stiff AC ground.
  - **Input Protection**: $1\text{ k}\Omega$ series resistor + dual Schottky clamp diodes (e.g., `BAT54S` to 3.3 V and GND) protecting each ESP32 ADC pin from inductive spikes.
- **ADC Sampling Strategy (50 Hz India Mains)**:
  - Sample each channel over an **integer number of full 50 Hz cycles** (e.g., 10 cycles = 200 ms) at 1–2 kSPS per channel (20–40 samples/cycle) to capture non-sinusoidal waveforms from SMPS/inverter loads.
  - Use ESP32 factory eFuse ADC calibration (`analogReadMilliVolts` / `esp_adc_cal`) at 11 dB attenuation to compensate for per-chip reference voltage variance.
- **RMS & Power Calculation**:
  - Dynamic DC offset removal: compute the window mean $\bar{v} = \frac{1}{N}\sum_{i=1}^{N} v_i$ (or 1-pole digital high-pass filter) and subtract it from each sample so resistor tolerance and $V_{CC}$ drift never bias the RMS result.
  - RMS voltage across burden: $V_{\text{rms}} = \sqrt{\frac{1}{N}\sum_{i=1}^{N} (v_i - \bar{v})^2}$.
  - Primary RMS current: $I_{\text{rms}} = K_{\text{cal}} \cdot \frac{V_{\text{rms}}}{R_{\text{burden}}} \cdot 2000$.
  - Apparent Power: $S = V_{\text{nom}} \cdot I_{\text{rms}}$ ($V_{\text{nom}} = 230\text{ V}$). Estimated Real Power: $P = S \cdot \text{PF}_{\text{cfg}}$ (configurable per circuit; upgradeable to true real power $P = \frac{1}{N}\sum v_i i_i$ by adding an isolated 9V AC-AC adapter later).
  - Energy integration: $\Delta E_{\text{kWh}} = \frac{P \cdot \Delta t_{\text{s}}}{3{,}600{,}000}$.

### 3.4 Calibration, Noise & Zero-Offset Handling
- **Zero-Load Calibration**: With circuit MCB OFF (0 A), measure residual RMS noise (typically 15–40 mA equivalent on ESP32 ADC1). Set a per-circuit **deadband/squelch threshold** (e.g., $0.05\text{–}0.08\text{ A}$) below which current is clamped to `0.0 A` to prevent phantom kWh drift overnight.
- **Reference Calibration**: Clamp onto a known resistive load (e.g., 1000 W–2000 W kettle/iron, $\text{PF} \approx 1.0$) alongside a calibrated clamp meter. Compute $K_{\text{cal}} = I_{\text{meter}} / I_{\text{esp32}}$ and save to circuit config.
- **Noise Mitigation**: Use twisted-pair leads for CTs, keep ADC ground traces star-routed away from ESP32 WiFi RF bursts, add $100\ \mu\text{F} + 100\text{ nF}$ decoupling on the ESP32 3.3 V rail, and avoid running CT leads parallel to high-current mains cables.

### 3.5 Comparison: SCT-013 CT Clamp vs. PZEM-004T

| Criterion | SCT-013-000 CT Clamp + ESP32 | PZEM-004T (v3.0) Module |
| :--- | :--- | :--- |
| **Invasiveness** | **100% Non-invasive** (split-core clips onto existing insulated wire) | **Invasive** (requires tapping Live & Neutral mains terminals directly onto PCB) |
| **Safety** | No exposed mains voltage on monitor PCB; isolated 5V supply | Exposed 230 V AC on module screw terminals; higher shock/fire risk in DIY builds |
| **Measurements** | Current, Apparent Power, estimated Real Power & kWh (add 9V AC-AC for true V/PF) | True RMS Voltage, Current, Real Power, Power Factor, Frequency, Energy |
| **Multi-Circuit Scaling (4–8 ch)** | Single ESP32 + 4–8 small clamps; minimal DB box clutter | Requires 1 PZEM module per circuit (4–8 bulky modules + RS485/UART daisy-chain) |
| **Cost for 4–8 Circuits** | Lower (~₹450/additional circuit) | Higher (~₹900–₹1,200/additional circuit + mains wiring) |
| **Failure Mode** | Passive transformer; safe if burden is permanently attached | Active mains-powered electronics inside/near DB box |

**Justification**: **SCT-013-000** is chosen because it eliminates all direct mains wiring (mandatory safety requirement), fits cleanly inside a standard Indian residential DB box for 4–8 circuits, and scales economically on a single ESP32. If true voltage and power factor are needed in a later phase, a single **non-invasive isolated 9V AC-AC plug-in adapter** can be added to one ADC channel without touching mains wiring.

---

## 4. Safety Architecture & Home DB Box Installation Checklist (MANDATORY)

### 4.1 Core Electrical Safety Rules
1. **NEVER Open-Circuit a Live CT**: A current-output CT (`SCT-013-000`) clamped on a live wire acts as a current source. If disconnected from its burden resistor, secondary voltage spikes dangerously high, risking insulation breakdown, arcing, or shock.
   - **Mandatory Engineering Control**: Permanently solder burden resistors onto the perfboard/PCB **and** use screw terminals (preferred over unplugging 3.5 mm jacks) or never unplug a 3.5 mm jack while the clamp is on an energized wire. Do **not** rely solely on internal TVS diodes (clone CTs often omit them).
2. **Galvanic Isolation**: Power the ESP32 exclusively via a **BIS/UL/CE-certified isolated 5V 2A SMPS adapter**. Never use non-isolated capacitive droppers or bare buck modules wired to mains.
3. **Insulated Enclosure**: House the ESP32 and analog board in a **flame-retardant (UL94-V0) IP54/IP65 ABS/polycarbonate enclosure** mounted outside/adjacent to the metal DB box. Pass CT leads through rubber grommets/cable glands.
4. **No Direct Mains Contact**: Clamp **only** around a single **insulated** phase (Live) conductor—never bare busbars, and never around a twin-core cable containing both Live and Neutral (fields cancel to 0 A).

### 4.2 Home DB Box Installation Safety Checklist

#### Phase A — Pre-Installation
- [ ] Switch **OFF** the Main Isolator / Main MCB and RCCB/ELCB feeding the DB box.
- [ ] Notify household members and place a clear "DO NOT SWITCH ON — WORK IN PROGRESS" tag/tape over the main breaker.
- [ ] Verify zero voltage on target conductors using a Non-Contact Voltage Tester (NCVT) and/or CAT III multimeter.
- [ ] Wear dry rubber-soled footwear; ensure hands and workspace are completely dry; use VDE-insulated screwdrivers.
- [ ] Inspect all CT clamps for cracked ferrite cores, damaged insulation, or loose hinges.

#### Phase B — Bench Verification (Before Opening DB)
- [ ] Verify every burden resistor ($22\ \Omega$ or $68\ \Omega$) is permanently soldered across its CT input channel using a multimeter (resistance check).
- [ ] Verify CT leads are securely terminated to the board (screw terminals tightened or 3.5 mm plugs fully seated and strain-relieved) **before** clamping any wire.
- [ ] Power the ESP32 on the bench with the isolated 5V adapter and confirm $V_{\text{bias}} \approx 1.65\text{ V}$ on each ADC channel and stable WiFi/MQTT telemetry.

#### Phase C — DB Box Clamping & Routing
- [ ] Identify a **single insulated Phase (Live)** wire for each target circuit (downstream of its respective MCB).
- [ ] Clip each SCT-013 clamp firmly around the single insulated conductor until the latch clicks shut (ensure the ferrite core faces sit flush with zero air gap).
- [ ] Verify **no** CT clamp or CT lead touches bare copper busbars, exposed terminals, or sharp metal knockouts.
- [ ] Route CT leads out of the DB box through an insulated grommet/conduit into the external ABS enclosure; secure with nylon cable ties.
- [ ] Confirm the metal DB box door/body earth bonding wire is intact.

#### Phase D — Enclosure & Energization
- [ ] Close and screw shut the DB box front cover and the external ABS ESP32 enclosure.
- [ ] Plug in the isolated 5V adapter for the ESP32; verify online status on MQTT.
- [ ] Switch **ON** the Main Isolator / RCCB and individual MCBs one by one.
- [ ] Confirm readings appear on MQTT/Grafana and check that no abnormal heat, humming, or odor is present after 15 minutes of load.

---

## 5. Final Bill of Materials (BoM)

### 5.1 Core 4-Circuit Build

| Component | Qty | Specification | Approx Cost (INR) | Source / Link |
| :--- | :---: | :--- | :---: | :--- |
| **ESP32 DevKit V1** | 1 | ESP-WROOM-32, 38-pin (WiFi/BLE, 6 usable ADC1 pins) | ₹450 | [Robu.in](https://robu.in) / [Evelta](https://www.evelta.com) |
| **SCT-013-000 CT Clamp** | 4 | YHDC 100A:50mA split-core non-invasive CT (13×13 mm window) | ₹1,800 (₹450 × 4) | [Robu.in](https://robu.in) / [ElectronicsComp](https://www.electronicscomp.com) |
| **Burden Resistors** | 10 | 22 Ω & 68 Ω, 0.5 W, 1% tolerance metal film (pack) | ₹50 | [Evelta](https://www.evelta.com) / [Robu.in](https://robu.in) |
| **ADC Bias & Protection Kit** | 1 set | 10× 10 kΩ (1%), 10× 1 kΩ, 10× 10 µF 25V electrolytic, 10× 100 nF ceramic, 10× 1N5819/BAT54S Schottky diodes | ₹120 | [Robu.in](https://robu.in) / [ElectronicsComp](https://www.electronicscomp.com) |
| **CT Termination Connectors** | 4 | 2-pin 5.08 mm PCB screw terminals (recommended) or 3.5 mm TRS PCB jacks | ₹80 | [Robu.in](https://robu.in) |
| **Isolated 5V Power Adapter** | 1 | BIS-certified 5V 2A isolated SMPS adapter + USB cable | ₹300 | [Amazon.in](https://www.amazon.in) |
| **Perfboard & Headers** | 1 set | Double-sided FR4 7×9 cm protoboard + 2.54 mm female headers | ₹100 | [Robu.in](https://robu.in) / [Robocraze](https://robocraze.com) |
| **Insulated Enclosure + Glands** | 1 | ABS IP65 junction box (~150×110×70 mm) + PG7/PG9 cable glands | ₹350 | [Amazon.in](https://www.amazon.in) / Local electrical store |
| **Wiring & Consumables** | 1 set | 22 AWG hookup wire, jumper wires, heat-shrink tubing, nylon cable ties | ₹150 | [Robu.in](https://robu.in) / Local store |
| **TOTAL (4-Circuit Base)** | — | **Complete 4-circuit edge node** | **₹3,400** | *(Approx. ₹3,200–₹3,800 incl. shipping)* |

### 5.2 Optional Expansion (For 8-Circuit Upgrade & True Voltage/PF)

| Component | Qty | Specification | Approx Cost (INR) | Purpose |
| :--- | :---: | :--- | :---: | :--- |
| **ADS1115 ADC Module** | 2 | 16-bit, 4-ch I2C ADC (`0x48`, `0x49`) | ₹360 (₹180 × 2) | Scales to 8 high-accuracy channels via I2C |
| **Additional SCT-013-000** | 4 | 100A:50mA split-core CT clamps | ₹1,800 (₹450 × 4) | Circuits 5–8 |
| **9V AC-AC Isolated Adapter** | 1 | 230V AC → 9V AC transformer adapter (non-rectified) | ₹250 | Non-invasive real-time RMS Voltage & True PF |

*(Assumes existing Raspberry Pi / mini-PC / home server for running Mosquitto, Telegraf, InfluxDB, Grafana, and Home Assistant via Docker.)*

---

## 6. Tech Stack Confirmation

| Layer | Technology | Status & Justification |
| :--- | :--- | :--- |
| **Edge MCU** | **ESP32 (ESP-WROOM-32)** | Confirmed. Dual-core (isolates ADC sampling from WiFi/MQTT), built-in WiFi, NVS/LittleFS, low cost. |
| **Message Broker** | **Eclipse Mosquitto (MQTT)** | Confirmed. Lightweight, standard LWT/QoS/retain support, native Home Assistant integration. |
| **MQTT → DB Bridge** | **Telegraf** *(Added)* | **Justified Addition**: InfluxDB v2 does not natively subscribe to MQTT brokers. Telegraf (`inputs.mqtt_consumer` → `outputs.influxdb_v2`) is the official, low-overhead, zero-code bridge. |
| **Time-Series DB** | **InfluxDB v2** | Confirmed. High write throughput, Flux query language, built-in downsampling/retention policies. |
| **Dashboards** | **Grafana** | Confirmed. Best-in-class time-series visualization, alerting, and slab-based billing panels. |
| **Home Automation** | **Home Assistant** | Confirmed. Native MQTT Discovery, built-in Energy Dashboard, mobile notifications & automations. |

---

## 7. Risks & Assumptions

### 7.1 Technical & Safety Risks
| Risk | Impact | Mitigation |
| :--- | :--- | :--- |
| **ESP32 ADC2 conflict with WiFi** | ADC2 reads fail when WiFi is active | Restrict direct CT inputs strictly to **ADC1** (`GPIO32–36, 39`); use I2C **ADS1115** for >6 circuits. |
| **ESP32 ADC nonlinearity & noise** | ±3–8% error at low loads (<100 W) | Use $68\ \Omega$ burden on 30 A circuits, factory `esp_adc_cal`, deadband squelch, or upgrade to ADS1115. |
| **No real-time voltage/PF sensing in base build** | Reports Apparent Power (VA) or PF-estimated Watts; ±5–15% variance on inductive/inverter loads or voltage sags (200–245 V) | Document clearly as apparent/estimated power; support per-circuit PF config and optional isolated 9V AC-AC adapter in a later phase. |
| **Open-circuited CT during maintenance** | High voltage spike on CT leads | Solder burden resistors permanently on board; prefer screw terminals over unplugging 3.5 mm jacks live. |
| **Cramped metal DB box** | Physical fitment & WiFi signal attenuation | Mount ESP32 in external ABS enclosure outside metal DB; route only insulated CT leads inside DB. |
| **Clone SCT-013 accuracy / missing TVS** | Poor linearity or no internal overvoltage clamp | Buy genuine YHDC units from reputable distributors; always install external burden + board-level clamping diodes. |

### 7.2 Key Assumptions
1. **Mains Supply**: Single-phase 230 V AC, 50 Hz residential supply (India). *(For 3-phase homes, 3 clamps can monitor R/Y/B phases, and voltage reference would need phase-aware configuration).*
2. **Backend Host**: User has (or will provision) a local always-on Linux host (Raspberry Pi 4 / mini-PC / NAS) running Docker for Mosquitto, Telegraf, InfluxDB, Grafana, and Home Assistant.
3. **WiFi Coverage**: Reliable 2.4 GHz WiFi signal is available at the DB box location (external ABS enclosure helps avoid Faraday cage attenuation from the metal DB).
4. **DB Box Access**: Individual insulated phase wires are physically accessible downstream of MCBs with enough clearance for the 13×13 mm SCT-013 core window.
