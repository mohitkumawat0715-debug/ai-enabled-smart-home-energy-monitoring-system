# Step 9/10: True Power, Voltage & Power Factor (Upgrade Paths)

> [!CAUTION]
> **MANDATORY SAFETY DISCLAIMER**:
> - **Upgrade Paths A (PZEM-004T) and B (SDM120/SDM630 DIN Meter) require direct 230 V AC mains connections** (Live & Neutral voltage taps or series DIN wiring).
> - **Mains wiring MUST be performed ONLY by a licensed/qualified electrician** with the main isolator locked OFF.
> - **Students / DIYers without electrical licensing MUST NOT wire mains voltage taps** — use the non-invasive **CT-only setup (Steps 1–7)** or **Path C (Pre-certified Smart Plug)** instead.

---

## 1. Why Upgrade from Apparent Power (VA) to True Power (W)?

- **Steps 1–8 (CT-Only)**: Estimates power as $P_{\text{est}} = I_{\text{rms}} \times 230\text{ V} \times 0.95$.
  - On resistive loads (heaters, kettles, incandescent bulbs), $\text{PF} \approx 1.0$, so error is small (~2–5% from grid voltage swing).
  - On **reactive / non-linear loads** (refrigerators, ceiling fans, inverter ACs, pumps, SMPS chargers), true Power Factor ranges from **0.55 to 0.85**, causing **5–50% error**.
- **True Active Power**:
  $$P_{\text{real}} = V_{\text{rms}} \times I_{\text{rms}} \times \cos(\phi) = \frac{1}{N}\sum_{k=1}^{N} v(t_k)\cdot i(t_k)$$
- **Concrete Example — Home Refrigerator**:
  - Draws `200 W` true active power, `300 VA` apparent power ($\text{PF} = 0.67$, $I_{\text{rms}} \approx 1.30\text{ A}$ @ 230 V).
  - **CT-only system** assumes $\text{PF} = 0.95$: reports $1.30 \times 230 \times 0.95 = \mathbf{284\text{ W}}$ (**+42% over-reported**; at $\text{PF}=1.0$, **+50% over-reported**!).
  - **True Power Meter** measures real $V(t)$ and phase angle $\phi$: reports **`200 W`** accurately, matching your utility bill.

---

## 2. Upgrade Path A — PZEM-004T v3.0 (Recommended for Home Single Circuit)

### 2.1 Specifications
- Measures: **Voltage** (`80–260 V`), **Current** (`0–100 A` via included split-core CT), **Active Power** (`W`), **Power Factor** (`0.00–1.00`), **Frequency** (`Hz`), **Energy** (`kWh` stored in PZEM EEPROM).
- Interface: Opto-isolated **UART TTL** (`9600 baud, 8N1`, Modbus-RTU). Accuracy: **±0.5%–1.0%**.

### 2.2 Wiring Diagram (Electrician Required for Mains Side)

```text
  === HIGH VOLTAGE SIDE (LICENSED ELECTRICIAN ONLY) ===
  230V Live (Phase) ---+---[CT Clamp (Non-Invasive)]---> Load
                       +---(1A Fuse)---> PZEM Pin 1 (L)
  230V Neutral --------+---------------> PZEM Pin 2 (N)
  CT Leads ----------------------------> PZEM Pins 3 & 4 (CT)

  === OPTICALLY ISOLATED LOW VOLTAGE SIDE (ESP32) ===
  Isolated 5V Adapter (+5V) -----------> ESP32 VIN & PZEM 5V (and Level Shifter HV)
  ESP32 3V3 ---------------------------> Level Shifter LV
  ESP32 GND ---------------------------> PZEM GND & Level Shifter GND
  PZEM TX (5V) ---> [3.3V/5V Level Shifter or 1k/2k Divider] ---> ESP32 GPIO16 (RX2)
  PZEM RX (5V) <--- [3.3V/5V Level Shifter] <-------------------- ESP32 GPIO17 (TX2)
```

> [!WARNING]
> **Logic Level Protection**: PZEM-004T v3.0 uses **5 V TTL** on `TX`/`RX`. Always place a ₹30 bidirectional 3.3 V–5 V logic level shifter (or `1 kΩ / 2 kΩ` divider on PZEM `TX → ESP32 GPIO16`) to protect ESP32's 3.3 V UART2 pins.

- **Sketch**: [step9_pzem004t_true_power.ino](file:///e:/ChatGPT/IoT/4.Smart%20Home%20Energy%20Monitoring%20System/firmware/step9_pzem004t_true_power/step9_pzem004t_true_power.ino)
- **Pros / Cons**: Affordable (~₹800), easy UART library, true V/I/P/PF/Hz/kWh; **1 circuit per PZEM** (needs 1 PZEM per circuit or Modbus address daisy-chain).

---

## 3. Upgrade Path B — Eastron SDM120 / SDM630 DIN Rail Meter (Professional)

### 3.1 Specifications
- **MID-Certified (Class 1 / ±1% billing-grade)** DIN-rail energy meter (`SDM120-Modbus` for 1-phase 45 A; `SDM630-Modbus` for 3-phase 100 A).
- Interface: **RS-485 Modbus RTU** (up to 1000 m cable run, multi-drop daisy-chain).

### 3.2 Wiring Diagram (Licensed Electrician Mandatory)

```text
  === DB BOX DIN RAIL (LICENSED ELECTRICIAN ONLY) ===
  Mains L/N In ---> [SDM120 DIN Meter (Series)] ---> House Load L/N Out

  === ISOLATED RS-485 LOW VOLTAGE SIDE ===
  SDM120 RS485 A (+) <---> MAX485 A
  SDM120 RS485 B (-) <---> MAX485 B   (120 Ohm termination resistor across A-B for long runs)
  ESP32 GPIO16 (RX2) <---- MAX485 RO  (Use 3.3V MAX3485, OR 1k/2k divider if 5V MAX485)
  ESP32 GPIO17 (TX2) ----> MAX485 DI
  ESP32 GPIO4        ----> MAX485 DE + RE (tied together for TX/RX direction control)
```

### 3.3 Eastron SDM120-Modbus Register Map (Function Code `0x04` — Input Registers)
> **Datasheet Note**: Live telemetry on SDM120 uses **Input Registers (FC `0x04`)**, NOT Holding Registers (`0x03`). Each value is a **32-bit IEEE-754 Big-Endian float** spanning 2 consecutive 16-bit registers (`2400 baud, 8N1, Slave ID 1` factory default).

| Parameter | Hex Address | Registers | Data Type | Unit |
| :--- | :---: | :---: | :---: | :---: |
| **Line Voltage** | `0x0000` | 2 | IEEE-754 Float | `V` |
| **Current** | `0x0006` | 2 | IEEE-754 Float | `A` |
| **Active Power** | `0x000C` | 2 | IEEE-754 Float | `W` |
| **Apparent Power** | `0x0012` | 2 | IEEE-754 Float | `VA` |
| **Power Factor** | `0x001E` | 2 | IEEE-754 Float | ratio |
| **Frequency** | `0x0046` | 2 | IEEE-754 Float | `Hz` |
| **Total Active Energy** | `0x0156` | 2 | IEEE-754 Float | `kWh` |

- **Sketch**: [step9_sdm120_modbus_true_power.ino](file:///e:/ChatGPT/IoT/4.Smart%20Home%20Energy%20Monitoring%20System/firmware/step9_sdm120_modbus_true_power/step9_sdm120_modbus_true_power.ino)
- **Pros / Cons**: Billing-grade accuracy, DIN-rail safety, supports 3-phase (`SDM630`), long RS-485 runs; expensive (₹2,500–₹6,000) and requires licensed electrician DB installation.

---

## 4. Upgrade Path C — Power-Monitoring Smart Plug (Safest for Students)

- **Hardware**: Pre-certified 10 A / 16 A smart plug with integrated metering IC (`BL0937`, `HLW8012`, or `CSE7766`), e.g., **Athom Pre-Flashed Tasmota/ESPHome 16 A Plug**, **Sonoff S31**, or compatible Indian 16 A smart plugs flashed with Tasmota/ESPHome.
- **Setup**: Plug into wall socket → plug appliance (fridge, AC, geyser, PC) into smart plug → configure Mosquitto IP/credentials in Tasmota Web UI → publishes `Voltage`, `Current`, `Power`, `ApparentPower`, `Factor`, `Total` (`kWh`) directly to MQTT / Home Assistant.
- **Pros / Cons**: **Zero mains wiring, zero shock risk**, true V/I/P/PF/kWh; limited to single appliances ≤ 16 A (cannot monitor whole-home DB feeders).

---

## 5. Unified Firmware Integration (`mode` Config Flag)

To switch seamlessly between `ct`, `pzem`, and `modbus` without breaking Grafana (Step 6) or Home Assistant (Steps 5 & 8):

1. **NVS Config Flag**: Store `meter_mode` (`"ct"` | `"pzem"` | `"modbus"`, default `"ct"`) in ESP32 NVS.
2. **Runtime MQTT Switch**: Publish to `home/energy/device/node1/config/set`:
   ```json
   {"mode": "pzem"}
   ```
   ESP32 persists `meter_mode` to NVS, sends `{"status":"mode_updated","mode":"pzem","rebooting":true}` on `config/ack`, and reboots into the selected driver. If PZEM/Modbus fails to respond at boot, firmware logs a warning and falls back to `"ct"` mode safely.
3. **Backward-Compatible JSON Payload** on `home/energy/circuit1/telemetry`:
   ```json
   {
     "circuit": 1,
     "mode": "pzem",
     "current_a": 1.30,
     "power_w": 200.4,
     "energy_kwh": 14.523,
     "voltage_v": 231.6,
     "power_factor": 0.67,
     "frequency_hz": 50.0,
     "timestamp": 1734785001
   }
   ```
   - All existing Step 4–8 keys remain identical (`current_a`, `power_w`, `energy_kwh`, `voltage_v`, `timestamp`).
   - `energy_kwh` reads directly from the PZEM/SDM hardware meter register (survives ESP32 reboots/NVS wipes).

---

## 6. Path Comparison Table & Updated BoM

### 6.1 Upgrade Path Comparison
| Path | Approx Cost (INR) | Accuracy | Safety Risk | Circuits | Best For |
| :--- | :---: | :---: | :---: | :---: | :--- |
| **CT-Only + ADS1115 (Step 7)** | ₹3,590 | ±2–15% *(reactive loads)* | **Very Low** (Non-invasive) | 4–8 ch | Multi-circuit DIY / Students |
| **Path A: PZEM-004T v3** | ~₹900 / circuit | **±0.5–1.0%** | **Medium** *(Mains V-tap)* | 1 ch / module | Home main / key appliance *(with electrician)* |
| **Path B: SDM120 / SDM630** | ₹2,800 – ₹6,300 | **±0.5–1.0% (MID)** | **High** *(Series DB wiring)* | 1-ph / 3-ph main | Permanent billing-grade home DB *(electrician)* |
| **Path C: Smart Plug (16 A)** | ₹900 – ₹1,800 / plug | **±1–2%** | **Zero** (Plug-in) | 1 appliance | Students / Renters / Per-appliance testing |

### 6.2 Incremental BoM per Upgrade Path (On Top of ESP32 + 5V Adapter)
- **Path A (PZEM-004T v3)**: `PZEM-004T v3.0 + 100A CT` (₹800) + `4-ch 3.3V/5V Logic Level Shifter` (₹40) + `Inline 1A Glass Fuse Holder` (₹50) = **~₹890**
- **Path B (SDM120 Modbus)**: `Eastron SDM120-Modbus DIN Meter` (₹2,600–₹3,200; or `SDM630` ₹5,800) + `MAX3485 (3.3V) RS-485 Module` (₹120) + `Twisted Pair Shielded Cable` (₹100) = **~₹2,820–₹6,020**
- **Path C (Smart Plug)**: `16A Tasmota/ESPHome Metering Smart Plug` = **~₹1,000–₹1,600** (no ESP32 needed!)
