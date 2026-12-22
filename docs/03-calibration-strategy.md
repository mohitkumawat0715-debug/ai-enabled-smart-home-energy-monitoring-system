# Step 3/10: Calibration Strategy & Test Plan

> [!IMPORTANT]
> **NEVER SKIP THE REFERENCE METER.**
> Calculating load current from a device's nameplate wattage (e.g., "1000 W kettle") is only an estimate—actual mains voltage in India fluctuates between 205 V and 245 V, and heating element resistance drifts with temperature. Always measure **true RMS current** simultaneously with a calibrated True-RMS clamp meter or series multimeter.

---

## 1. Calibration Theory

### 1.1 Why Calibration Is Mandatory
Even with exact component math, real hardware introduces stacked tolerances:
1. **CT Turns Ratio & Core Tolerance**: Split-core CTs (`SCT-013`) have ±1–3% ratio error plus air-gap variance depending on how tightly the ferrite core latches.
2. **Burden Resistor Tolerance**: A 1% metal-film resistor contributes ±1% gain error (5% carbon-film would add ±5%).
3. **ESP32 ADC Nonlinearity & $V_{\text{ref}}$ Variance**: ESP32's internal 1.1 V ADC reference varies from ~1.0 V to ~1.2 V across chips (±10% uncalibrated), and the 11 dB attenuation curve is slightly non-linear near the rails.
4. **Mid-Bias & Temperature Drift**: $10\text{ k}\Omega$ divider tolerance and 3.3 V LDO drift shift the DC midpoint slightly (handled dynamically by per-window mean subtraction, while residual ADC noise sets the zero-load floor).

### 1.2 Calibration Formula
$$I_{\text{rms}} = K_{\text{cal}} \times \text{ADC\_RMS\_Counts}$$

Where:
- $\text{ADC\_RMS\_Counts} = \sqrt{\frac{1}{N}\sum_{i=1}^{N} \left(\text{ADC}_i - \overline{\text{ADC}}\right)^2}$ over 10 full 50 Hz cycles (200 ms, 400 samples @ 2 kHz).
- $K_{\text{cal}}$ is the **Calibration Factor** in **Amps per ADC RMS count** ($\text{A/count}$).

### 1.3 Theoretical Factor vs. Practical Calibrated Factor

- **Theoretical Factor** ($50\text{ A}:50\text{ mA}$ CT, $N=1000$, $R_b = 20\ \Omega$, ideal 12-bit 3.3 V ADC):
  $$V_{\text{per\_count}} = \frac{3.300\text{ V}}{4095} = 0.00080586\text{ V/count}$$
  $$I_{\text{per\_volt}} = \frac{N}{R_b} = \frac{1000}{20\ \Omega} = 50.0\text{ A/V}$$
  $$K_{\text{theoretical}} = 50.0 \times 0.00080586 = \mathbf{0.04029\text{ A/count}}$$
- **Practical Calibrated Factor**: Derived experimentally by dividing the reference clamp meter's true current by the ESP32's measured `ADC_RMS_Counts`:
  $$K_{\text{practical}} = \frac{I_{\text{true}}}{ \text{ADC\_RMS\_Counts}}$$
  In practice, $K_{\text{practical}}$ typically falls within **±5% to ±12%** of $K_{\text{theoretical}}$ (e.g., `0.0385`–`0.0435 A/count`) because it absorbs real chip $V_{\text{ref}}$, burden tolerance, and CT core gap in one single multiplier.

---

## 2. Safety Rules for Calibration

- **Bench / Extension Board Only**: Perform calibration on a dedicated test extension board on a workbench — **NOT** inside the live home Distribution Box.
- **Single-Wire Separation**: Build a short, insulated **line-splitter test lead** (or separate the insulated Live wire from the Neutral/Earth inside a safe junction box) so the CT clamps around **ONLY the insulated Live (Phase) conductor**. Clamping around a full 3-core power cord cancels the magnetic field to `0 A`.
- **Never Open-Circuit a Live CT**: Confirm the $20\ \Omega$ burden resistor is permanently soldered and CT leads are secured in `J1` **before** plugging in any test load.
- **Use Pure Resistive Loads Only**: Use incandescent bulbs, room heaters, electric kettles, or irons ($\text{PF} \approx 1.0$, clean sine wave). **Do NOT** calibrate with fans, refrigerators, inverters, or LED SMPS drivers (distorted waveforms and low power factor skew simple RMS verification).

---

## 3. Step-by-Step Calibration Procedure (Known Resistive Loads)

### Equipment Required
- ESP32 + Step 2 signal conditioning circuit (burden verified, $V_{\text{bias}} \approx 1.65\text{ V}$)
- Calibrated **True-RMS Clamp Meter** (e.g., Fluke 302+, Uni-T UT210E, or equivalent)
- Insulated single-wire line-splitter test cord
- Pure resistive loads: **100 W incandescent bulb**, **1000 W kettle/heater**, **2000 W room heater**

### Procedure
1. **Setup**: Clamp **both** the SCT-013 CT and the reference True-RMS clamp meter onto the **same single insulated Live wire** of the test cord (keep them ~5 cm apart so their magnetic cores don't interfere).
2. **Step A — Zero-Load Calibration (0 A)**:
   - Keep the test load **OFF** (unplugged).
   - Observe ESP32 Serial output for 30 seconds.
   - Record the average `ADC_RMS_Counts` noise floor (typically `1.5–4.0` counts). Set `offset` (deadband threshold in ADC counts) to **$1.5\times$ the observed zero-load noise floor** (e.g., if noise is `2.0` counts, set `offset = 3.0` counts $\approx 0.12\text{ A}$, or `1.5` counts $\approx 0.06\text{ A}$ on a clean soldered board).
3. **Step B — 100 W Incandescent Bulb (~0.43 A @ 230 V)**:
   - Switch ON the 100 W bulb and wait 10 seconds for filament stabilization.
   - Simultaneously record `True Current (A)` from the reference clamp meter and 10-reading average `ADC_RMS_Counts` from ESP32 Serial.
4. **Step C — 1000 W Heater / Kettle (~4.34 A @ 230 V)** *(Primary Calibration Anchor)*:
   - Switch ON the 1000 W load and wait 10 seconds.
   - Simultaneously record `True Current (A)` and average `ADC_RMS_Counts`.
   - Compute $K_{\text{1000W}} = I_{\text{true}} / \text{ADC\_RMS\_Counts}$.
5. **Step D — 2000 W Heater (~8.69 A @ 230 V)**:
   - Switch ON the 2000 W load and wait 10 seconds.
   - Simultaneously record `True Current (A)` and average `ADC_RMS_Counts`.
   - Compute $K_{\text{2000W}} = I_{\text{true}} / \text{ADC\_RMS\_Counts}$.
6. **Finalize Factor**:
   - Compute the average factor from the mid/high-load points (Steps C & D, where SNR is highest):
     $$K_{\text{final}} = \frac{K_{\text{1000W}} + K_{\text{2000W}}}{2}$$
   - Push $K_{\text{final}}$ and `offset` to the ESP32 via MQTT config topic (or Serial) and re-run Steps A–D to verify linearity.

---

## 4. Calibration Calculation Sheet (Template)

*(Theoretical reference values shown in parentheses for sanity-checking your hardware.)*

| Step | Test Load (Resistive) | Nominal Current @ 230 V | True Current $I_{\text{true}}$ (Ref Meter, A) | ESP32 `ADC_RMS_Counts` *(Expected ~)* | Calculated Factor $K = I_{\text{true}} / \text{ADC}$ |
| :---: | :--- | :---: | :---: | :---: | :---: |
| **A** | No Load (OFF) | 0.00 A | `0.00 A` | `____` *(~1.5–3.5 noise)* | N/A *(record as `offset`)* |
| **B** | 100 W Bulb | ~0.43 A | `____ A` | `____` *(~10.7 counts)* | `____` *(check only)* |
| **C** | 1000 W Kettle/Heater | ~4.34 A | `____ A` | `____` *(~107.7 counts)* | `____` *(~0.0403)* |
| **D** | 2000 W Heater | ~8.69 A | `____ A` | `____` *(~215.7 counts)* | `____` *(~0.0403)* |
| **Final** | **Adopted $K_{\text{cal}}$** | — | — | **Avg of Steps C & D:** | **`____` A/count** |

---

## 5. Linearity Check & Troubleshooting

After applying $K_{\text{final}}$ and `offset`, re-measure all 4 points and compute error:

$$\text{Error (\%)} = \frac{I_{\text{measured}} - I_{\text{true}}}{I_{\text{true}}} \times 100$$

### Accuracy Targets
- **Loads > 1 A** (1000 W, 2000 W): **Error < ±2%**
- **Loads < 1 A** (100 W): **Error < ±5%**
- **0 A (No Load)**: **Exactly `0.00 A`** (zero drift)

### Troubleshooting If Error > 5%
| Symptom | Likely Root Cause | Adjustment to Make |
| :--- | :--- | :--- |
| **High error only at < 1 A (100 W), accurate at 1000–2000 W** | Low ADC count (~10 counts) swamped by noise or excessive deadband | 1) Lower `offset` deadband if it's clipping small loads; 2) Move from breadboard to soldered perfboard; 3) Increase burden resistor (e.g., `68 Ω` for 15 A circuits) to boost mV/A; 4) Use `ADS1115` 16-bit ADC. |
| **Consistent % offset across all loads (e.g., all +6% high)** | Incorrect `factor` or uncalibrated ADC $V_{\text{ref}}$ | Recompute $K_{\text{cal}} = K_{\text{old}} \times (I_{\text{true}} / I_{\text{measured}})$ and update via MQTT. |
| **Error grows at high loads (2000 W+)** | Signal clipping near 0 V / 3.3 V rails or wrong burden value | Check `V_min` / `V_max` on Serial; reduce burden resistor if clipping, or verify CT is not double-burdened. |
| **Readings ~50% lower than expected** | External `20 Ω` burden placed on an `SCT-013-050` that already has an internal `20 Ω` burden ($20 \parallel 20 = 10\ \Omega$) | Remove external burden resistor (verify CT resistance with multimeter). |
| **Non-zero reading at 0 A** | EMI pickup or breadboard ground noise | Twist CT leads, add `100 nF` cap at bias node, raise `offset` deadband slightly. |

---

## 6. NVS Storage & Runtime MQTT Calibration Updates

### 6.1 NVS JSON Schema
Stored in ESP32 NVS (`Preferences` namespace `energy_cal`, key `cal_json`):

```json
{
  "circuit1": {
    "factor": 0.0403,
    "offset": 2.0,
    "burden": 20,
    "calibrated_date": "21-12-2026"
  }
}
```

### 6.2 Updating Calibration Without Re-Flashing
1. Publish a JSON payload to `home/energy/device/<node_id>/config/set` (QoS 1, non-retained):
   `{"circuit1": {"factor": 0.0412, "offset": 2.2, "burden": 20, "calibrated_date": "21-12-2026"}}`
2. The ESP32 parses and validates bounds (`0.001 < factor < 1.0`, `0 <= offset <= 100`, `1 <= burden <= 1000`).
3. Updates active RAM config immediately and publishes confirmation to `home/energy/device/<node_id>/config/ack`.

### 6.3 Flash-Wear Protection Strategy
- ESP32 flash supports ~10,000–100,000 erase/write cycles per sector.
- **Rules enforced in firmware**:
  1. **Never write NVS inside `loop()`** or on periodic timers.
  2. **Diff-before-write**: Compare incoming `factor`, `offset`, `burden`, and `calibrated_date` against current RAM values. If unchanged (within `1e-6`), skip the NVS write completely.
  3. **Write only on validated MQTT config change** (a few times over the lifetime of the device).

### 6.4 Firmware Implementation
Saved to [step3_calibration_nvs.ino](file:///e:/ChatGPT/IoT/4.Smart%20Home%20Energy%20Monitoring%20System/firmware/step3_calibration_nvs/step3_calibration_nvs.ino).

---

## 7. Linearity Test Report Format (Fill After Hardware Bench Test)

- **Date**: `DD-MM-YYYY`
- **Device / Channel**: `ESP32-Node-01 / circuit1 (GPIO34)`
- **CT Model & Verified Resistance**: `SCT-013-050` | `____ Ω`
- **Burden Resistor (Measured)**: `____ Ω`
- **Reference Meter Model**: `________________`
- **Mains Voltage During Test**: `____ V AC`
- **Applied Calibration**: `factor = ______ A/count`, `offset = ____ counts`

| Test Point | Load Description | True Current $I_{\text{true}}$ (A) | Measured Current $I_{\text{meas}}$ (A) | Error (%) | Target | Pass / Fail |
| :---: | :--- | :---: | :---: | :---: | :---: | :---: |
| **1** | No Load (0 W) | `0.00` | `____` | N/A | `0.00 A` | `[ ]` |
| **2** | 100 W Bulb (~0.43 A) | `____` | `____` | `____ %` | `< ±5%` | `[ ]` |
| **3** | 1000 W Kettle (~4.34 A) | `____` | `____` | `____ %` | `< ±2%` | `[ ]` |
| **4** | 2000 W Heater (~8.69 A) | `____` | `____` | `____ %` | `< ±2%` | `[ ]` |

**Overall Verdict**: `[ ] PASS — Ready for Step 4` / `[ ] ADJUST — See Section 5`
**Notes / Observations**: `________________________________________`
