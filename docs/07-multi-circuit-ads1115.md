# Step 7/10: Multi-Circuit Scaling & Higher Accuracy (ADS1115 16-Bit ADC)

---

## 1. Why Upgrade from ESP32 Internal ADC to ADS1115?

### 1.1 Limitations of ESP32 Internal ADC
- **Low Effective Resolution**: Nominally 12-bit (`0–4095`), but nonlinearity near the rails (`< 0.15 V`, `> 3.1 V`) and internal noise yield only **~9–10 ENOB** (Effective Number of Bits).
- **WiFi RF Coupling**: High-current WiFi TX bursts inject switching noise into the ESP32 analog domain, raising the zero-load noise floor.
- **Channel Limit**: Only 6 ADC1 pins are usable alongside WiFi (ADC2 is locked by WiFi).

### 1.2 Benefits of ADS1115
- **16-Bit Signed Delta-Sigma ADC** (~15-bit effective in single-ended mode) with an internal ultra-stable precision voltage reference.
- **Programmable Gain Amplifier (PGA)**: Selectable ranges (`±6.144 V` down to `±0.256 V`).
- **I2C Scalability**: Up to **4× ADS1115** on just 2 GPIO pins (`GPIO21 SDA`, `GPIO22 SCL`) using `ADDR` pin strapping (`0x48, 0x49, 0x4A, 0x4B`) → **up to 16 single-ended circuits** (1× ADS1115 = 4 circuits; 2× ADS1115 = 8 circuits).
- **Noise Immunity**: Sits off-chip away from ESP32 WiFi RF bursts.

### 1.3 Resolution Comparison at 100 W Load (~0.43 A @ 230 V, $R_b = 20\ \Omega$)
At `0.43 A` on `SCT-013-050` (50A:50mA) + $20\ \Omega$ burden: $V_{\text{rms}} = 8.60\text{ mV}$, $V_{\text{pp}} = 24.3\text{ mV}$.

| Metric | ESP32 Internal ADC1 (12-bit, 11 dB) | ADS1115 (`GAIN_ONE` ±4.096 V, Single-Ended) |
| :--- | :---: | :---: |
| **Step Size (LSB)** | `~0.806 mV / count` | **`0.125 mV / count`** (6.4× finer) |
| **Effective Bits (ENOB)** | ~9–10 bits | **~15 bits** |
| **Counts @ 100 W (0.43 A)** | **~10.7 counts RMS** (~30 counts p-p) | **~68.8 counts RMS** (~195 counts p-p)* |
| **Zero-Load Noise Floor** | ~2–4 counts (~0.08–0.16 A) | **< 1 count (~0.005–0.01 A)** |
| **Expected Error (< 1 A)** | ±5% – ±12% | **±1.5% – ±3.0%** |
| **Expected Error (> 1 A)** | ±2% – ±4% | **±0.8% – ±1.5%** |

*\*Note: In differential mode (`GAIN_TWO` / `GAIN_FOUR`, 2 channels per chip), ADS1115 yields `138–275+ counts RMS` (`390–780 counts p-p`) at 100 W. For 4 channels per single ADS1115 with 0–3.3 V biased signals, single-ended `GAIN_ONE` is used.*

---

## 2. Hardware Design — 4-Channel ADS1115 Front-End & I2C Wiring

### 2.1 Gain Justification: `GAIN_ONE` (±4.096 V) vs. `GAIN_TWO` (±2.048 V)
- Each single-ended CT channel is biased at **`1.65 V`** and swings **`0.236 V` to `3.064 V`** at 50 A max.
- **`GAIN_TWO` (±2.048 V) WILL CLIP** any single-ended voltage above `2.048 V` (clips above ~14 A RMS!).
- **`GAIN_ONE` (±4.096 V, `0.125 mV/LSB`) is REQUIRED** for single-ended `0–3.3 V` inputs so the full 0–50 A waveform fits without clipping while Schottky diodes keep pins strictly $\le 3.3\text{ V} + 0.3\text{ V}$.

### 2.2 4-Channel Schematic & I2C Wiring Diagram

```text
                      +3.3V (ESP32 3V3)
                        |          |
                     [4.7k]     [4.7k]   (I2C Pull-Ups; omit if ADS1115 breakout has built-in)
                        |          |
  ESP32 GPIO21 (SDA) ---+----------+-------------> ADS1115 #1 (0x48) SDA  [+ ADS1115 #2 (0x49) SDA]
  ESP32 GPIO22 (SCL) --------------+-------------> ADS1115 #1 (0x48) SCL  [+ ADS1115 #2 (0x49) SCL]
  ESP32 3V3 -------------------------------------> ADS1115 VDD (3.3V ONLY - NOT 5V!)
  ESP32 GND -------------------------------------> ADS1115 GND & ADDR (ADDR=GND -> 0x48; ADDR=VDD -> 0x49)

  Analog Front-End (Repeat x4 for Circuits 1..4):
  =====================================================================
  CT1 (J1) + [Rb 20Ω] + [1.65V Bias] + [D1/D2 Clamp] + [1k] ---> ADS1115 A0  (Circuit 1)
  CT2 (J2) + [Rb 20Ω] + [1.65V Bias] + [D1/D2 Clamp] + [1k] ---> ADS1115 A1  (Circuit 2)
  CT3 (J3) + [Rb 20Ω] + [1.65V Bias] + [D1/D2 Clamp] + [1k] ---> ADS1115 A2  (Circuit 3)
  CT4 (J4) + [Rb 20Ω] + [1.65V Bias] + [D1/D2 Clamp] + [1k] ---> ADS1115 A3  (Circuit 4)

  Scaling to 8 Circuits:
  Add ADS1115 #2 with ADDR tied to 3.3V (I2C Address 0x49) -> A0..A3 = Circuits 5..8
```

> [!WARNING]
> **Power ADS1115 from `3.3 V` (NOT `5 V`)** so its I2C lines (`SDA`/`SCL`) and maximum input ratings match the ESP32's `3.3 V` logic level.

---

## 3. Sampling Strategy & Timing Analysis (860 SPS)

- **Data Rate**: `RATE_ADS1115_860SPS` (`1.163 ms` per conversion).
- **Sequential Sampling (Chosen) vs. Round-Robin**:
  - **Sequential**: Start continuous conversion on `A0`, collect **172 samples over 200 ms** (= 10 full 50 Hz cycles, ~17.2 samples/cycle), compute RMS, then advance to `A1` → `A2` → `A3`.
  - **Why not per-sample round-robin?** Changing the ADS1115 multiplexer every sample requires single-shot restarts + settling, dropping effective rate to ~40–50 SPS/channel (< 1 sample per 50 Hz cycle → severe aliasing).
- **Total Loop Timing**:
  - `4 channels × 200 ms = 800 ms` + `~20 ms` I2C/RMS overhead = **`~820 ms` per full 4-circuit scan**.
  - **1-Second Publish Cadence Preserved**: `vTaskDelayUntil(..., 1000 ms)` leaves **~180 ms headroom** every second on Core 1, while Core 0 publishes `home/energy/circuit{1..4}/telemetry` concurrently.
- **Auto-Detect Fallback**: At boot, firmware probes I2C `0x48`. If ADS1115 is absent, it automatically falls back to ESP32 ADC1 (`GPIO34, 35, 32, 33`) without breaking single- or multi-circuit operation.

---

## 4. Calibration for ADS1115 (4 Circuits)

### 4.1 New Theoretical Factor (`GAIN_ONE`, $R_b = 20\ \Omega$, 50A:50mA)
$$K_{\text{ADS,theoretical}} = \frac{N}{R_b} \times V_{\text{LSB}} = \frac{1000}{20\ \Omega} \times 0.000125\text{ V/count} = \mathbf{0.00625\text{ A/count}}$$

### 4.2 4-Circuit Calibration Table Template (Fill with Reference Clamp Meter)

| Circuit | ADS1115 Pin | 0 W Noise (counts) | 100 W (~0.43 A) `True / Counts` | 1000 W (~4.34 A) `True / Counts` | 2000 W (~8.69 A) `True / Counts` | Final `K_cal` (A/count) | Max Error (%) |
| :---: | :---: | :---: | :---: | :---: | :---: | :---: | :---: |
| **Circuit 1** | `A0` | `___` | `___ / ___` *(~69)* | `___ / ___` *(~694)* | `___ / ___` *(~1390)* | `0.00____` | `___ %` |
| **Circuit 2** | `A1` | `___` | `___ / ___` | `___ / ___` | `___ / ___` | `0.00____` | `___ %` |
| **Circuit 3** | `A2` | `___` | `___ / ___` | `___ / ___` | `___ / ___` | `0.00____` | `___ %` |
| **Circuit 4** | `A3` | `___` | `___ / ___` | `___ / ___` | `___ / ___` | `0.00____` | `___ %` |

Update any circuit at runtime over MQTT (`home/energy/device/node1/config/set`) without re-flashing:
```json
{"circuit": 2, "factor": 0.00631, "pf": 0.95, "voltage": 230.0, "deadband": 0.03}
```

---

## 5. Updated Bill of Materials (Step 1 + ADS1115)

| Item | Qty | Spec | Approx Cost (INR) |
| :--- | :---: | :--- | :---: |
| **Step 1 Core 4-Circuit BoM** | 1 set | ESP32 DevKit, 4× SCT-013, burdens, bias kit, 5 V adapter, perfboard, IP65 box, wires | ₹3,400 |
| **ADS1115 16-Bit ADC Module** | 1 | 4-channel I2C breakout (`0x48`, 3.3 V) | ₹180 |
| **I2C Pull-Up Resistors** | 2 | `4.7 kΩ`, 0.25 W (optional if breakout includes pull-ups) | ₹10 |
| **UPDATED TOTAL (4-Ch High-Accuracy)** | — | **Complete 4-circuit 16-bit edge node** | **₹3,590** |

*(8-Circuit Expansion: add 1× ADS1115 @ `0x49` [₹180] + 4× SCT-013 [₹1,800] + 4-ch bias/burden [₹150] = +₹2,130).*

---

## 6. Firmware

Complete backward-compatible 4-circuit firmware saved to [step7_ads1115_4ch_monitor.ino](file:///e:/ChatGPT/IoT/4.Smart%20Home%20Energy%20Monitoring%20System/firmware/step7_ads1115_4ch_monitor/step7_ads1115_4ch_monitor.ino) (Step 4 single-circuit firmware remains untouched).
