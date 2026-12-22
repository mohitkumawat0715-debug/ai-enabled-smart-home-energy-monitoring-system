# Step 2/10: Sensing Fundamentals & Signal Conditioning

> [!CAUTION]
> **BENCH TEST ONLY — DO NOT CONNECT TO 230 V MAINS IN THIS STEP.**
> All wiring, bias verification, and ADC sampling tests must be completed on a low-voltage bench setup first.

---

## 1. Signal Conditioning Theory

### 1.1 Why ESP32 ADC Cannot Read AC Directly
- The ESP32 ADC is **single-ended and unipolar**: it only measures positive voltages from **0 V to 3.3 V** (with best linearity between **~0.15 V and ~3.10 V** at 11 dB attenuation).
- A CT clamp outputs an **alternating (AC) signal** that swings equally positive and negative around 0 V (e.g., **$-1.414\text{ V}$ to $+1.414\text{ V}$**).
- Feeding a negative voltage directly into an ESP32 GPIO will:
  1. **Clip** the entire negative half-cycle to 0 V (destroying RMS accuracy), and
  2. **Forward-bias internal ESD diodes** below $-0.3\text{ V}$, potentially damaging the ESP32 ADC input pin.

### 1.2 Role of the Burden Resistor ($R_{\text{burden}}$)
- A current-output CT acts as a **current source** proportional to primary current ($I_s = I_p / N$).
- The ESP32 ADC measures **voltage**, not current. Placing a precision **burden resistor** directly across the CT secondary leads converts the secondary AC current into a proportional AC voltage via Ohm's Law:
  $$V_{\text{ct}}(t) = I_s(t) \times R_{\text{burden}}$$
- **Safety function**: The burden resistor also provides a permanent closed path for secondary current, preventing lethal high-voltage spikes from an open-circuited CT.

### 1.3 Mid-Bias Concept (DC Level Shifting to 1.65 V)
- Because the CT secondary is **galvanically isolated** (floating), we can tie one side of the CT + burden loop to a stable **DC midpoint voltage** $V_{\text{bias}} = V_{CC}/2 = 1.65\text{ V}$ created by two matched $10\text{ k}\Omega$ resistors.
- The other side of the CT + burden loop then swings symmetrically around $1.65\text{ V}$:
  $$V_{\text{adc}}(t) = 1.65\text{ V} + I_s(t) \cdot R_{\text{burden}}$$
- Decoupling capacitors ($10\ \mu\text{F} \parallel 100\text{ nF}$) from the $1.65\text{ V}$ node to GND provide a low-impedance AC return path and filter high-frequency supply noise.

---

## 2. Circuit Design — 1 Channel (Repeatable to 4 Channels)

### 2.1 Burden Resistor Calculation (50 A : 50 mA)
- **CT Spec**: $I_{p,\text{rms}} = 50\text{ A}$, $I_{s,\text{rms}} = 50\text{ mA}$ (turns ratio $N = 1000:1$).
- **Peak Secondary Current**:
  $$I_{s,\text{peak}} = 0.050\text{ A} \times \sqrt{2} = 0.07071\text{ A}$$
- **Target Peak Voltage Swing**: Target $V_{\text{peak}} = 1.414\text{ V}$ ($1.000\text{ V}_{\text{rms}}$) around $1.65\text{ V}$, keeping the ADC signal between **$0.236\text{ V}$ and $3.064\text{ V}$** — safely inside the ESP32 ADC1 linear region (`0.15 V–3.10 V`).
- **Burden Calculation**:
  $$R_{\text{burden}} = \frac{V_{\text{peak}}}{I_{s,\text{peak}}} = \frac{1.414\text{ V}}{0.07071\text{ A}} = 20.0\ \Omega$$
- **Finalized Value**: **$20\ \Omega$ (1% metal film, 0.5 W)** (E24 standard; power at 50 A is $0.05^2 \times 20 = 50\text{ mW}$).
  - *Alternative if $20\ \Omega$ is unavailable*: **$18\ \Omega$** (1%, 0.5 W — gives $1.273\text{ V}$ peak, extra headroom). Avoid $22\ \Omega$ at full 50 A because $1.556\text{ V}$ peak dips to `0.094 V` / `3.206 V` (into ESP32 ADC rail nonlinearity).

> [!IMPORTANT]
> **Hardware Part-Number Check (`SCT-013-050` vs `SCT-013-000`)**:
> - Commercial YHDC **`SCT-013-050`** units often ship with an **internal $20\ \Omega$ burden resistor** (outputting 0–1 V RMS directly). Measure resistance across the CT leads with a multimeter before soldering:
>   - **~18–25 Ω**: Internal burden is ALREADY installed → **omit** external $R_b$ (or use as voltage-output directly into the bias circuit).
>   - **~60–200 Ω** (winding resistance only, like `SCT-013-000` 100A:50mA): **No internal burden** → you **MUST** solder the external burden resistor permanently before ever clamping onto a live wire.

### 2.2 Single-Channel Schematic (ASCII)

```text
                           +3.3V (ESP32 3V3 Rail)
                             |
                             +-------------------+
                             |                   |
                           [ R1 ] 10k 1%         |
                             |                (Cathode)
                             |                 [ D1 ] BAT54S / 1N5819
                             |                (Anode)
    J1 (2-Pin Screw Term)    |                   |
   +--------------------+    |                   |
   | Pin 1 (CT Lead A) -+----+-------+-----------+------[ Rprot 1k ]-----> ESP32 ADC1
   |                    |    |       |           |                         (e.g. GPIO34)
   |                [ Rb 20Ω ]       |        (Cathode)
   |                (0.5W 1%)        |         [ D2 ] BAT54S / 1N5819
   |                    |            |        (Anode)
   | Pin 2 (CT Lead B) -+----+       |           |
   +--------------------+    |       |           |
                             |       |           |
                     V_bias (1.65V)  |           |
                             |       |           |
                    +--------+-------+           |
                    |        |       |           |
                 [ R2 ]   [ C1 ]  [ C2 ]         |
                 10k 1%   10µF    100nF          |
                    |     (25V)  (Ceramic)       |
                    |        |       |           |
                   GND      GND     GND         GND
```

**Signal Flow Verification**:
- `CT Lead B` connects to `V_bias` (1.65 V midpoint between `R1` and `R2`, decoupled to GND by `C1` and `C2`).
- `Rb` ($20\ \Omega$) connects **directly across `J1` Pin 1 and Pin 2** (permanently soldered).
- `CT Lead A` carries `1.65 V ± V_ct`, clamped safely between `GND - 0.3 V` and `3.3 V + 0.3 V` by Schottky diodes `D1`/`D2`, then passes through `Rprot` ($1\text{ k}\Omega$ series current-limiting resistor) to `ESP32 GPIO34`.
- **Repeating to 4 Channels**: Duplicate `J1, Rb, D1, D2, Rprot` (and optionally `R1, R2, C1, C2` per channel for zero inter-channel crosstalk) onto **ADC1 pins `GPIO34, GPIO35, GPIO32, GPIO33`**.

---

## 3. Component List (Exact Values)

| Ref | Component | Value / Spec | Qty (1 Ch) | Qty (4 Ch) | Purpose |
| :--- | :--- | :--- | :---: | :---: | :--- |
| `CT1` | Split-Core CT | SCT-013-050 (50A:50mA) | 1 | 4 | Non-invasive AC current sensing |
| `J1` | Screw Terminal | 2-pin, 5.08 mm pitch, PCB mount | 1 | 4 | Permanent, vibration-proof CT termination |
| `Rb` | Burden Resistor | **20 Ω**, 0.5 W, 1% metal film *(omit if CT has internal burden)* | 1 | 4 | Converts 0–50 mA AC to 0–1.0 V RMS |
| `R1, R2` | Bias Divider | **10 kΩ**, 0.25 W, 1% metal film | 2 | 8 | Generates stable 1.65 V midpoint ($V_{CC}/2$) |
| `C1` | Bulk Bypass Cap | **10 µF**, 25 V electrolytic | 1 | 4 | Low-impedance AC return path at 50 Hz |
| `C2` | HF Bypass Cap | **100 nF**, 50 V X7R ceramic | 1 | 4 | Suppresses WiFi/digital RF switching noise |
| `D1, D2` | Clamp Diodes | **1N5819** (through-hole) or **BAT54S** (SMD dual) Schottky | 2 | 8 | Clamps transient spikes to 3.3 V / GND rails |
| `Rprot` | Series Resistor | **1 kΩ**, 0.25 W, 1% metal film | 1 | 4 | Limits fault current into ESP32 ADC pin |

---

## 4. Safety — Low-Voltage Wiring Plan

1. **Solder Burden First**: Always solder `Rb` permanently across `J1` (or verify internal burden with a multimeter) **before** ever clamping a CT onto a live conductor.
2. **Zero Open-Circuit Tolerance**: Never disconnect CT wires from `J1` while the CT is clamped on an energized circuit.
3. **Twisted Pair CT Leads**: Twist the two CT leads together (1–2 twists/inch) from the clamp to `J1` to reject common-mode 50 Hz electromagnetic interference.
4. **Physical Separation**: Route low-voltage ESP32/breadboard wires completely separate from any AC mains wiring; never cross or bundle them together.
5. **Bench-First Rule**: Validate the 1.65 V bias, diode clamping, and ADC waveform on a low-voltage bench source before going anywhere near a mains distribution box.

---

## 5. Breadboard Wiring Steps (Channel 1)

1. **Power Rails**: Connect ESP32 `3V3` pin to breadboard `+` rail and ESP32 `GND` to breadboard `-` rail. **Keep ESP32 unplugged from USB while wiring.**
2. **1.65 V Bias Network**:
   - Place `R1` ($10\text{ k}\Omega$) from `+3.3 V` rail to a free row (`V_bias`).
   - Place `R2` ($10\text{ k}\Omega$) from `V_bias` to `GND` rail.
   - Place `C1` ($10\ \mu\text{F}$, observing polarity: `+` leg to `V_bias`, `-` stripe to `GND`) and `C2` ($100\text{ nF}$) from `V_bias` to `GND`.
3. **Burden & Screw Terminal**:
   - Insert `J1` (2-pin screw terminal) across two separate rows (`CT_A` and `CT_B`).
   - Connect `Rb` ($20\ \Omega$) directly across `CT_A` and `CT_B` (on final perfboard, solder `Rb` permanently across `J1` pins).
   - Connect `CT_B` to `V_bias`.
4. **Clamping & ADC Connection**:
   - Connect `D1` (Schottky): Anode to `CT_A`, Cathode (band) to `+3.3 V`.
   - Connect `D2` (Schottky): Anode to `GND`, Cathode (band) to `CT_A`.
   - Connect `Rprot` ($1\text{ k}\Omega$) from `CT_A` to a new row, then jumper that row to **ESP32 `GPIO34`** (ADC1_CH6).
5. **Pre-Power Check**:
   - Use a multimeter in continuity/ohms mode to confirm no short between `3V3` and `GND`, and confirm `Rb` measures `~20 Ω` across `J1`.
   - Power ESP32 via USB and measure `V_bias` to `GND` with a DC voltmeter → must read **`1.65 V ± 0.03 V`**.

---

## 6. ADC Configuration & Signal Processing

- **Pin Selection**: **ADC1 only** (`GPIO34`, `GPIO35`, `GPIO32`, `GPIO33`, `GPIO36`, `GPIO39`). **Never use ADC2** (`GPIO0, 2, 4, 12–15, 25–27`) because ESP32 WiFi locks ADC2.
- **Resolution & Attenuation**: 12-bit (`0–4095`), **11 dB attenuation** (`ADC_11db`), read via `analogReadMilliVolts()` to automatically apply factory eFuse calibration.
- **Sampling Window (50 Hz Mains)**:
  - 1 mains cycle = $20\text{ ms}$.
  - Sample for **10 full cycles = $200\text{ ms}$** at **$2\text{ kHz}$** ($500\ \mu\text{s}$ interval) = **400 samples** (40 samples per 50 Hz cycle). Sampling an exact integer number of cycles eliminates spectral leakage in the RMS calculation.
- **Dynamic Mean Subtraction (Zero-Offset Removal)**:
  - Compute the exact mean voltage $\bar{v} = \frac{1}{N}\sum_{i=1}^{N} v_i$ over the 400 samples in each window, then compute RMS of $(v_i - \bar{v})$. This automatically cancels resistor tolerance and 3.3 V LDO drift.
- **Noise-Floor Deadband**:
  - Clamp readings below **`0.06 A`** (configurable `0.05–0.08 A`) to `0.00 A` so ADC thermal/WiFi noise does not accumulate phantom kWh.

### ADC Sampling & RMS Sketch (No MQTT)
Saved to [step2_adc_bench_test.ino](file:///e:/ChatGPT/IoT/4.Smart%20Home%20Energy%20Monitoring%20System/firmware/step2_adc_bench_test/step2_adc_bench_test.ino).

---

## 7. Bench Test Procedure & Expected Results

### 7.1 Safe Bench Test Methods (Zero Mains Contact)
Choose one of the following low-voltage bench methods:
1. **Method A — Function Generator (Best)**: Disconnect CT from `J1`. Inject a **50 Hz sine wave** directly across `J1` (via a $10\ \mu\text{F}$ series coupling cap if generator is earth-referenced) at `0 mV`, `100 mV RMS` (simulates 5 A), `200 mV RMS` (simulates 10 A), and `1000 mV RMS` (simulates 50 A).
2. **Method B — Smartphone/PC Audio Tone Generator**: Play a pure **50 Hz sine wave** from a phone/laptop headphone jack (isolated on battery!) through a $10\ \mu\text{F}$ coupling cap across `J1`. Measure the injected AC voltage with a multimeter in AC mV mode and compare against ESP32 `V_rms_mV`.
3. **Method C — Low-Voltage Multi-Turn Loop**: Pass a low-voltage 12 V AC transformer load (e.g., 12 V 20 W halogen bulb = ~1.67 A) **6 times** through the CT clamp window ($6 \times 1.67\text{ A} = 10\text{ A}$ effective primary current!) — 100% isolated low voltage.

### 7.2 Expected Results Table ($50\text{ A}:50\text{ mA}$, $R_b = 20\ \Omega$, $V_{\text{bias}} = 1.65\text{ V}$)

| Simulated Load ($I_{p,\text{rms}}$) | Secondary Current ($I_{s,\text{rms}}$) | Burden $V_{\text{rms}}$ | Burden $V_{\text{peak}}$ | Expected Pin Swing (mV) | Approx. 12-bit ADC Count Swing | Expected Serial `I_rms_A` |
| :---: | :---: | :---: | :---: | :---: | :---: | :---: |
| **0 A** | 0 mA | 0 mV | 0 mV | 1650 mV (steady ±5 mV) | ~2048 (±8 counts) | **0.00 A** *(deadband)* |
| **5 A** | 5 mA | 100 mV | 141 mV | 1509 – 1791 mV | ~1872 – 2223 | **5.00 A ± 0.15 A** |
| **10 A** | 10 mA | 200 mV | 283 mV | 1367 – 1933 mV | ~1696 – 2399 | **10.00 A ± 0.25 A** |
| **25 A** | 25 mA | 500 mV | 707 mV | 943 – 2357 mV | ~1170 – 2925 | **25.00 A ± 0.50 A** |
| **50 A (Max)** | 50 mA | 1000 mV | 1414 mV | 236 – 3064 mV | ~293 – 3802 | **50.00 A ± 1.00 A** |

**Pass Criteria**:
- At 0 A: `V_bias` reads `1650 mV ± 30 mV`, `V_rms` < `5 mV`, `I_rms` reports `0.00 A`.
- At 5 A & 10 A simulated: `V_rms_mV` matches bench multimeter AC mV within ±3%, and `V_min`/`V_max` remain symmetric around `V_bias` with zero clipping.
