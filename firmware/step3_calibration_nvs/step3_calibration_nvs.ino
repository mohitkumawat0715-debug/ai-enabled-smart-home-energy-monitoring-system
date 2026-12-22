/**
 * Step 3/10: Calibrated Current Sensing + NVS JSON Persistence + MQTT Config Update
 *
 * Libraries required (Arduino / PlatformIO):
 *   - Preferences (built-in ESP32 core)
 *   - WiFi (built-in ESP32 core)
 *   - PubSubClient (knolleary/PubSubClient)
 *   - ArduinoJson (bblanchon/ArduinoJson v7)
 *
 * NVS JSON Schema:
 *   {"circuit1":{"factor":0.0403,"offset":2.0,"burden":20,"calibrated_date":"21-12-2026"}}
 */

#include <Arduino.h>
#include <WiFi.h>
#include <Preferences.h>
#include <PubSubClient.h>
#include <ArduinoJson.h>
#include <math.h>

// --- WiFi & MQTT Credentials (replace before flashing) ---
const char* WIFI_SSID     = "YOUR_WIFI_SSID";
const char* WIFI_PASS     = "YOUR_WIFI_PASSWORD";
const char* MQTT_BROKER   = "192.168.1.100";
const uint16_t MQTT_PORT  = 1883;

const char* TOPIC_CFG_SET = "home/energy/device/node1/config/set";
const char* TOPIC_CFG_ACK = "home/energy/device/node1/config/ack";

// --- ADC Sampling Config (50 Hz India Mains) ---
constexpr uint8_t  CT_ADC_PIN         = 34;   // ADC1_CH6 (WiFi-safe)
constexpr uint16_t SAMPLE_RATE_HZ     = 2000; // 40 samples per 20 ms cycle
constexpr uint16_t SAMPLE_INTERVAL_US = 1000000 / SAMPLE_RATE_HZ;
constexpr uint16_t NUM_SAMPLES        = 400;  // 200 ms = 10 full 50 Hz cycles

// --- Calibration Struct (Default = Theoretical 50A:50mA, 20 Ohm burden) ---
struct CircuitCal {
  float factor = 0.0403f;            // Amps per ADC RMS count
  float offset = 2.0f;               // Zero-load noise floor deadband (ADC counts)
  uint16_t burden = 20;              // Burden resistor in Ohms
  char calibratedDate[12] = "UNSET"; // "DD-MM-YYYY"
};

CircuitCal calCircuit1;
Preferences prefs;
WiFiClient wifiClient;
PubSubClient mqtt(wifiClient);

uint16_t rawSamples[NUM_SAMPLES];

// --- NVS Persistence (Wear-Protected) ---
void loadCalibrationFromNvs() {
  prefs.begin("energy_cal", true); // read-only
  String jsonStr = prefs.getString("cal_json", "");
  prefs.end();

  if (jsonStr.isEmpty()) {
    Serial.println(F("[NVS] No saved calibration found. Using theoretical defaults."));
    return;
  }

  JsonDocument doc;
  if (deserializeJson(doc, jsonStr) != DeserializationError::Ok) {
    Serial.println(F("[NVS] JSON parse error. Using defaults."));
    return;
  }

  JsonObject c1 = doc["circuit1"];
  if (!c1.isNull()) {
    calCircuit1.factor = c1["factor"] | calCircuit1.factor;
    calCircuit1.offset = c1["offset"] | calCircuit1.offset;
    calCircuit1.burden = c1["burden"] | calCircuit1.burden;
    strlcpy(calCircuit1.calibratedDate, c1["calibrated_date"] | "UNSET",
            sizeof(calCircuit1.calibratedDate));
    Serial.printf("[NVS] Loaded circuit1: factor=%.4f, offset=%.2f, burden=%u, date=%s\n",
                  calCircuit1.factor, calCircuit1.offset,
                  calCircuit1.burden, calCircuit1.calibratedDate);
  }
}

bool saveCalibrationToNvs(const CircuitCal& updated) {
  // Flash-wear protection: skip NVS write if values have not changed
  bool changed = (fabsf(updated.factor - calCircuit1.factor) > 1e-6f) ||
                 (fabsf(updated.offset - calCircuit1.offset) > 1e-4f) ||
                 (updated.burden != calCircuit1.burden) ||
                 (strcmp(updated.calibratedDate, calCircuit1.calibratedDate) != 0);

  if (!changed) {
    Serial.println(F("[NVS] Calibration unchanged - skipping flash write."));
    return false;
  }

  calCircuit1 = updated;

  JsonDocument doc;
  JsonObject c1 = doc["circuit1"].to<JsonObject>();
  c1["factor"] = calCircuit1.factor;
  c1["offset"] = calCircuit1.offset;
  c1["burden"] = calCircuit1.burden;
  c1["calibrated_date"] = calCircuit1.calibratedDate;

  String out;
  serializeJson(doc, out);

  prefs.begin("energy_cal", false); // read-write
  prefs.putString("cal_json", out);
  prefs.end();

  Serial.printf("[NVS] Saved new calibration: %s\n", out.c_str());
  return true;
}

// --- MQTT Runtime Calibration Handler (No Re-Flash Needed) ---
void onMqttMessage(char* topic, byte* payload, unsigned int length) {
  if (strcmp(topic, TOPIC_CFG_SET) != 0) return;

  JsonDocument doc;
  if (deserializeJson(doc, payload, length) != DeserializationError::Ok) {
    mqtt.publish(TOPIC_CFG_ACK, "{\"status\":\"error\",\"reason\":\"invalid_json\"}");
    return;
  }

  JsonObject c1 = doc["circuit1"];
  if (c1.isNull()) return;

  CircuitCal candidate = calCircuit1;
  candidate.factor = c1["factor"] | candidate.factor;
  candidate.offset = c1["offset"] | candidate.offset;
  candidate.burden = c1["burden"] | candidate.burden;
  if (c1["calibrated_date"].is<const char*>()) {
    strlcpy(candidate.calibratedDate, c1["calibrated_date"], sizeof(candidate.calibratedDate));
  }

  // Sanity bounds validation before committing to NVS
  if (candidate.factor <= 0.001f || candidate.factor >= 1.0f ||
      candidate.offset < 0.0f || candidate.offset > 100.0f ||
      candidate.burden < 1 || candidate.burden > 1000) {
    mqtt.publish(TOPIC_CFG_ACK, "{\"status\":\"error\",\"reason\":\"out_of_bounds\"}");
    return;
  }

  bool written = saveCalibrationToNvs(candidate);
  mqtt.publish(TOPIC_CFG_ACK, written ? "{\"status\":\"saved\"}" : "{\"status\":\"unchanged\"}");
}

// --- Sampling & Calibrated RMS Calculation ---
void measureCircuit1(float& outAdcRmsCounts, float& outCurrentA) {
  uint32_t sum = 0;
  uint32_t nextUs = micros();

  for (uint16_t i = 0; i < NUM_SAMPLES; i++) {
    while ((int32_t)(micros() - nextUs) < 0) {}
    nextUs += SAMPLE_INTERVAL_US;

    uint16_t raw = static_cast<uint16_t>(analogRead(CT_ADC_PIN));
    rawSamples[i] = raw;
    sum += raw;
  }

  float mean = static_cast<float>(sum) / static_cast<float>(NUM_SAMPLES);

  double sumSq = 0.0;
  for (uint16_t i = 0; i < NUM_SAMPLES; i++) {
    double diff = static_cast<double>(rawSamples[i]) - static_cast<double>(mean);
    sumSq += diff * diff;
  }

  outAdcRmsCounts = static_cast<float>(sqrt(sumSq / static_cast<double>(NUM_SAMPLES)));

  // Zero-load deadband squelch
  if (outAdcRmsCounts <= calCircuit1.offset) {
    outCurrentA = 0.0f;
  } else {
    outCurrentA = calCircuit1.factor * outAdcRmsCounts;
  }
}

void ensureMqttConnected() {
  if (WiFi.status() != WL_CONNECTED) return;
  if (mqtt.connected()) return;

  static uint32_t lastAttemptMs = 0;
  if (millis() - lastAttemptMs < 5000) return;
  lastAttemptMs = millis();

  if (mqtt.connect("esp32-energy-cal-node1")) {
    mqtt.subscribe(TOPIC_CFG_SET, 1);
    Serial.println(F("[MQTT] Connected and subscribed to config/set"));
  }
}

void setup() {
  Serial.begin(115200);
  delay(400);

  analogReadResolution(12);
  analogSetPinAttenuation(CT_ADC_PIN, ADC_11db);

  loadCalibrationFromNvs();

  WiFi.mode(WIFI_STA);
  WiFi.begin(WIFI_SSID, WIFI_PASS);

  mqtt.setServer(MQTT_BROKER, MQTT_PORT);
  mqtt.setCallback(onMqttMessage);

  Serial.println(F("\n=== Step 3/10: Calibration & NVS Test ==="));
  Serial.println(F("ADC_RMS_Counts | Cal_Factor | I_rms (A)"));
}

void loop() {
  ensureMqttConnected();
  mqtt.loop();

  static uint32_t lastSampleMs = 0;
  if (millis() - lastSampleMs >= 1000) {
    lastSampleMs = millis();

    float adcRms = 0.0f;
    float iRmsA = 0.0f;
    measureCircuit1(adcRms, iRmsA);

    Serial.printf("%14.2f | %10.4f | %9.3f\n", adcRms, calCircuit1.factor, iRmsA);
  }
}
