/**
 * Step 2/10: ESP32 ADC Sampling & RMS Bench Test (No MQTT, No Mains)
 * Hardware: SCT-013-050 (50A:50mA) + 20 Ohm burden + 1.65V mid-bias -> GPIO34 (ADC1)
 *
 * Sampling: 10 full 50 Hz cycles (200 ms) @ 2000 Hz (400 samples)
 * Zero-offset: Dynamic per-window mean subtraction
 * Deadband: 0.06 A noise-floor squelch
 */

#include <Arduino.h>
#include <math.h>

// --- Hardware & Sensor Configuration ---
constexpr uint8_t  CT_ADC_PIN        = 34;      // ADC1_CH6 (input-only, WiFi-safe)
constexpr float    CT_TURNS_RATIO    = 1000.0f; // 50A : 50mA => 1000:1
constexpr float    BURDEN_OHMS       = 20.0f;   // 20 Ohm 1% burden => 1.0Vrms @ 50A
constexpr float    CAL_FACTOR        = 1.00f;   // Fine-tune during bench calibration
constexpr float    NOISE_DEADBAND_A  = 0.06f;   // Clamp currents < 0.06A to 0.0A

// --- Sampling Configuration (50 Hz India Mains) ---
constexpr uint16_t SAMPLE_RATE_HZ    = 2000;    // 40 samples per 20 ms cycle
constexpr uint16_t SAMPLE_INTERVAL_US = 1000000 / SAMPLE_RATE_HZ; // 500 us
constexpr uint16_t NUM_SAMPLES       = 400;     // 400 * 500 us = 200 ms (10 cycles)

uint16_t sampleBufferMv[NUM_SAMPLES];

struct ChannelReading {
  float vBiasMv;
  float vMinMv;
  float vMaxMv;
  float vRmsMv;
  float iRmsA;
};

ChannelReading sampleChannelRms(uint8_t pin) {
  uint32_t sumMv = 0;
  uint16_t minMv = 65535;
  uint16_t maxMv = 0;

  uint32_t nextSampleUs = micros();

  // Pass 1: Deterministic 2 kHz sampling over 200 ms (10 full 50 Hz cycles)
  for (uint16_t i = 0; i < NUM_SAMPLES; i++) {
    while ((int32_t)(micros() - nextSampleUs) < 0) {
      // Wait for exact sample instant
    }
    nextSampleUs += SAMPLE_INTERVAL_US;

    // analogReadMilliVolts() uses ESP32 factory eFuse ADC calibration
    uint16_t mv = static_cast<uint16_t>(analogReadMilliVolts(pin));
    sampleBufferMv[i] = mv;
    sumMv += mv;
    if (mv < minMv) minMv = mv;
    if (mv > maxMv) maxMv = mv;
  }

  // Dynamic zero-offset (exact DC midpoint of this 200 ms window)
  float meanMv = static_cast<float>(sumMv) / static_cast<float>(NUM_SAMPLES);

  // Pass 2: RMS calculation around dynamic midpoint
  double sumSq = 0.0;
  for (uint16_t i = 0; i < NUM_SAMPLES; i++) {
    double diff = static_cast<double>(sampleBufferMv[i]) - static_cast<double>(meanMv);
    sumSq += diff * diff;
  }

  float vRmsMv = static_cast<float>(sqrt(sumSq / static_cast<double>(NUM_SAMPLES)));

  // Convert burden voltage (mV) -> secondary current (mA) -> primary current (A)
  // I_p (A) = (V_rms_mV / 1000.0) / R_burden * CT_TURNS_RATIO
  float iRmsA = ((vRmsMv / 1000.0f) / BURDEN_OHMS) * CT_TURNS_RATIO * CAL_FACTOR;

  // Noise-floor deadband squelch
  if (iRmsA < NOISE_DEADBAND_A) {
    iRmsA = 0.0f;
  }

  return { meanMv, static_cast<float>(minMv), static_cast<float>(maxMv), vRmsMv, iRmsA };
}

void setup() {
  Serial.begin(115200);
  delay(500);

  // Configure ESP32 ADC1: 12-bit resolution, 11 dB attenuation (~0.15V - 3.10V)
  analogReadResolution(12);
  analogSetPinAttenuation(CT_ADC_PIN, ADC_11db);

  Serial.println(F("\n=== Step 2/10: ESP32 CT ADC Bench Test ==="));
  Serial.println(F("BENCH TEST ONLY - DO NOT CONNECT TO MAINS"));
  Serial.println(F("V_bias(mV) | V_min(mV) | V_max(mV) | V_rms(mV) | I_rms(A)"));
}

void loop() {
  ChannelReading r = sampleChannelRms(CT_ADC_PIN);

  Serial.printf("%9.1f | %9.1f | %9.1f | %9.2f | %8.3f\n",
                r.vBiasMv, r.vMinMv, r.vMaxMv, r.vRmsMv, r.iRmsA);

  delay(800); // ~1 reading per second (200 ms sampling + 800 ms pause)
}
