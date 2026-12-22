/**
 * Step 9/10 — Upgrade Path A: ESP32 + PZEM-004T v3.0 (True Power, Vrms, PF, Hz, kWh)
 *
 * SAFETY: Mains L/N tap on PZEM-004T MUST be wired by a licensed electrician only.
 *         Use a 3.3V-5V logic level shifter between PZEM TX/RX and ESP32 GPIO16/17!
 *
 * Config Flag: Supports NVS `meter_mode` ("ct" | "pzem" | "modbus") via MQTT config/set.
 *              Falls back to CT ADC1 (GPIO34) if PZEM does not respond.
 *
 * Libraries required:
 *   - PZEM004Tv30 (mandulaj/PZEM-004T-v30)
 *   - PubSubClient, ArduinoJson v7, WiFi, Preferences
 */

#include <Arduino.h>
#include <WiFi.h>
#include <Preferences.h>
#include <PubSubClient.h>
#include <ArduinoJson.h>
#include <PZEM004Tv30.h>
#include <time.h>
#include <math.h>

// --- User Config ---
static const char*    WIFI_SSID   = "YOUR_WIFI_SSID";
static const char*    WIFI_PASS   = "YOUR_WIFI_PASSWORD";
static const char*    MQTT_BROKER = "192.168.1.50";
static const uint16_t MQTT_PORT   = 1883;
static const char*    MQTT_USER   = "esp32user";
static const char*    MQTT_PASS   = "YOUR_MQTT_PASSWORD";
static const char*    NODE_ID     = "node1";

// --- Hardware Pins ---
constexpr uint8_t PZEM_RX_PIN = 16; // ESP32 UART2 RX2 <- Level Shifter <- PZEM TX
constexpr uint8_t PZEM_TX_PIN = 17; // ESP32 UART2 TX2 -> Level Shifter -> PZEM RX
constexpr uint8_t CT_FALLBACK_PIN = 34;

PZEM004Tv30  pzem(Serial2, PZEM_RX_PIN, PZEM_TX_PIN);
Preferences  prefs;
WiFiClient   wifiClient;
PubSubClient mqtt(wifiClient);

static String g_mode = "pzem"; // "ct" | "pzem" | "modbus"
static double g_fallbackKwh = 0.0;

static uint32_t getEpoch() {
  time_t now = 0;
  time(&now);
  return (now > 1700000000) ? static_cast<uint32_t>(now) : (millis() / 1000);
}

// Fallback CT-only RMS reader (preserves Step 4 compatibility if PZEM offline)
static float readCtFallbackCurrentA() {
  constexpr uint16_t N = 400;
  uint16_t buf[N];
  uint32_t sum = 0;
  int64_t nextUs = esp_timer_get_time();
  for (uint16_t i = 0; i < N; i++) {
    while (esp_timer_get_time() < nextUs) {}
    nextUs += 500;
    buf[i] = analogReadMilliVolts(CT_FALLBACK_PIN);
    sum += buf[i];
  }
  double mean = static_cast<double>(sum) / N;
  double sumSq = 0.0;
  for (uint16_t i = 0; i < N; i++) {
    double d = buf[i] - mean;
    sumSq += d * d;
  }
  float iRms = 0.0500f * static_cast<float>(sqrt(sumSq / N));
  return (iRms < 0.06f) ? 0.0f : iRms;
}

static void onMqttMessage(char* topic, byte* payload, unsigned int len) {
  String cfgTopic = String("home/energy/device/") + NODE_ID + "/config/set";
  if (cfgTopic != topic) return;

  JsonDocument doc;
  if (deserializeJson(doc, payload, len) != DeserializationError::Ok) return;

  if (doc["mode"].is<const char*>()) {
    String nextMode = doc["mode"].as<String>();
    if (nextMode == "ct" || nextMode == "pzem" || nextMode == "modbus") {
      prefs.begin("energy_mode", false);
      prefs.putString("mode", nextMode);
      prefs.end();
      g_mode = nextMode;

      String ackTopic = String("home/energy/device/") + NODE_ID + "/config/ack";
      String ack = String("{\"status\":\"mode_updated\",\"mode\":\"") + nextMode + "\"}";
      mqtt.publish(ackTopic.c_str(), ack.c_str(), false);
      Serial.printf("[CFG] Mode switched to: %s\n", g_mode.c_str());
    }
  }
}

static void ensureConnected() {
  if (WiFi.status() != WL_CONNECTED) return;
  if (mqtt.connected()) return;

  static uint32_t lastTry = 0;
  if (millis() - lastTry < 5000) return;
  lastTry = millis();

  String statusTopic = String("home/energy/device/") + NODE_ID + "/status";
  String cfgTopic    = String("home/energy/device/") + NODE_ID + "/config/set";
  if (mqtt.connect("esp32-pzem-node1", MQTT_USER, MQTT_PASS,
                   statusTopic.c_str(), 1, true, "offline")) {
    mqtt.publish(statusTopic.c_str(), "online", true);
    mqtt.subscribe(cfgTopic.c_str(), 1);
    Serial.println(F("[MQTT] Connected."));
  }
}

void setup() {
  Serial.begin(115200);
  analogReadResolution(12);
  analogSetPinAttenuation(CT_FALLBACK_PIN, ADC_11db);

  prefs.begin("energy_mode", true);
  g_mode = prefs.getString("mode", "pzem");
  prefs.end();
  Serial.printf("[BOOT] Active metering mode: %s\n", g_mode.c_str());

  WiFi.mode(WIFI_STA);
  WiFi.begin(WIFI_SSID, WIFI_PASS);
  configTime(0, 0, "pool.ntp.org");

  mqtt.setServer(MQTT_BROKER, MQTT_PORT);
  mqtt.setBufferSize(512);
  mqtt.setCallback(onMqttMessage);
}

void loop() {
  ensureConnected();
  mqtt.loop();

  static uint32_t lastPollMs = 0;
  if (millis() - lastPollMs < 1000) return;
  lastPollMs = millis();

  float voltage = NAN, current = NAN, power = NAN, energy = NAN, pf = NAN, freq = NAN;
  bool usedPzem = false;

  if (g_mode == "pzem") {
    voltage = pzem.voltage();
    current = pzem.current();
    power   = pzem.power();
    energy  = pzem.energy();     // Hardware Wh/kWh counter from PZEM EEPROM
    pf      = pzem.pf();
    freq    = pzem.frequency();
    usedPzem = (!isnan(voltage) && !isnan(power));
  }

  // Fallback to CT-only mode if mode=="ct" or PZEM read failed
  if (!usedPzem) {
    current = readCtFallbackCurrentA();
    voltage = 230.0f;
    pf      = 0.95f;
    freq    = 50.0f;
    power   = current * voltage * pf;
    g_fallbackKwh += (static_cast<double>(power) * 1.0) / 3600000.0;
    energy  = static_cast<float>(g_fallbackKwh);
  }

  // Backward-compatible Step 4-8 JSON + new True Power fields
  JsonDocument doc;
  doc["circuit"]      = 1;
  doc["mode"]         = usedPzem ? "pzem" : "ct_fallback";
  doc["current_a"]    = roundf(current * 100.0f) / 100.0f;
  doc["power_w"]      = roundf(power * 10.0f) / 10.0f;
  doc["energy_kwh"]   = roundf(energy * 1000.0f) / 1000.0f;
  doc["voltage_v"]    = roundf(voltage * 10.0f) / 10.0f;
  doc["power_factor"] = roundf(pf * 100.0f) / 100.0f;
  doc["frequency_hz"] = roundf(freq * 10.0f) / 10.0f;
  doc["timestamp"]    = getEpoch();

  char payload[256];
  serializeJson(doc, payload, sizeof(payload));

  if (mqtt.connected()) {
    mqtt.publish("home/energy/circuit1/telemetry", payload, false);
  }
  Serial.println(payload);
}
