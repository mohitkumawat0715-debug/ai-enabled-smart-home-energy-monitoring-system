/**
 * Step 7/10: 4-Circuit Smart Home Energy Monitor — ADS1115 16-Bit ADC + Auto-Fallback to ESP32 ADC1
 *
 * Features:
 *   - Auto-detects ADS1115 on I2C (GPIO21 SDA, GPIO22 SCL, 0x48) at boot.
 *   - ADS1115 Mode: GAIN_ONE (+/-4.096V, 0.125 mV/LSB), 860 SPS continuous, sequential 200 ms/ch
 *                   (4 ch x 200 ms = ~820 ms total -> preserves 1 Hz MQTT publish!).
 *   - Fallback Mode: Automatically uses ESP32 ADC1 (GPIO34, 35, 32, 33) if ADS1115 not found.
 *   - Independent NVS calibration & kWh persistence for all 4 circuits (saved every 60 s).
 *   - Publishes identical Step 4 JSON schema to home/energy/circuit{1..4}/telemetry.
 *
 * Libraries required:
 *   - Wire, WiFi, Preferences, esp_task_wdt (ESP32 Arduino Core 2.x / 3.x)
 *   - Adafruit ADS1X15 (adafruit/Adafruit ADS1X15)
 *   - PubSubClient (knolleary/PubSubClient)
 *   - ArduinoJson v7 (bblanchon/ArduinoJson)
 */

#include <Arduino.h>
#include <Wire.h>
#include <WiFi.h>
#include <Preferences.h>
#include <PubSubClient.h>
#include <ArduinoJson.h>
#include <Adafruit_ADS1X15.h>
#include <esp_task_wdt.h>
#include <esp_idf_version.h>
#include <time.h>
#include <math.h>

// ============================================================================
// 1. USER CONFIGURATION
// ============================================================================
static const char*    WIFI_SSID        = "YOUR_WIFI_SSID";
static const char*    WIFI_PASS        = "YOUR_WIFI_PASSWORD";
static const char*    MQTT_BROKER      = "192.168.1.50";
static const uint16_t MQTT_PORT        = 1883;
static const char*    MQTT_USER        = "esp32user";
static const char*    MQTT_PASS        = "YOUR_MQTT_PASSWORD";
static const char*    NODE_ID          = "node1";
static const char*    NTP_SERVER       = "pool.ntp.org";

// ============================================================================
// 2. HARDWARE & TIMING CONSTANTS
// ============================================================================
constexpr uint8_t  NUM_CIRCUITS        = 4;
constexpr uint8_t  I2C_SDA_PIN         = 21;
constexpr uint8_t  I2C_SCL_PIN         = 22;
constexpr uint8_t  ADS1115_ADDR        = 0x48;

// Fallback ESP32 ADC1 pins (WiFi-safe)
constexpr uint8_t  FALLBACK_ADC1_PINS[NUM_CIRCUITS] = {34, 35, 32, 33};

// ADS1115 sampling: 200 ms = 10 full 50 Hz cycles @ 860 SPS (~172 samples)
constexpr uint32_t WINDOW_US           = 200000; // 200 ms per channel
constexpr uint16_t MAX_ADS_SAMPLES     = 200;
constexpr uint16_t ESP_ADC_SAMPLES     = 400;    // 200 ms @ 2 kHz in fallback mode

constexpr uint32_t SCAN_PERIOD_MS      = 1000;   // 1 Hz publish cadence
constexpr uint32_t NVS_SAVE_PERIOD_MS  = 60000;  // Save kWh every 60 s
constexpr uint32_t WDT_TIMEOUT_S       = 15;
constexpr size_t   RING_BUFFER_SIZE    = 500;
constexpr uint8_t  DRAIN_MAX_PER_SEC   = 12;     // Supports 4 ch live + backfill

// Default calibration factors (50A:50mA CT, 20 Ohm burden)
constexpr float    DEFAULT_ADS_FACTOR  = 0.00625f; // A per ADS1115 count (GAIN_ONE: 0.125 mV/LSB)
constexpr float    DEFAULT_ESP_FACTOR  = 0.05000f; // A per mV (analogReadMilliVolts fallback)

// ============================================================================
// 3. DATA STRUCTURES
// ============================================================================
struct CircuitState {
  uint8_t id          = 1;
  bool    enabled     = true;
  float   calFactor   = DEFAULT_ADS_FACTOR;
  float   voltageV    = 230.0f;
  float   powerFactor = 0.95f;
  float   deadbandA   = 0.03f; // Tighter deadband possible with ADS1115
  double  energyKwh   = 0.0;
  double  lastSaved   = 0.0;
  int64_t lastIntUs   = 0;
};

struct TelemetryRecord {
  uint8_t  circuitId;
  float    currentA;
  float    powerW;
  double   energyKwh;
  float    voltageV;
  uint32_t timestamp;
};

// ============================================================================
// 4. GLOBALS
// ============================================================================
static Adafruit_ADS1115  g_ads;
static bool              g_useAds1115     = false;

static CircuitState      g_circuits[NUM_CIRCUITS];
static TelemetryRecord   g_ringBuf[RING_BUFFER_SIZE];
static size_t            g_ringHead       = 0;
static size_t            g_ringTail       = 0;
static size_t            g_ringCount      = 0;

static SemaphoreHandle_t g_mutex          = nullptr;
static Preferences       g_prefs;
static WiFiClient        g_wifiClient;
static PubSubClient      g_mqtt(g_wifiClient);

static String TOPIC_STATUS;
static String TOPIC_CFG_SET;
static String TOPIC_CFG_ACK;

// ============================================================================
// 5. RING BUFFER HELPERS (Under g_mutex)
// ============================================================================
static void ringPushLocked(const TelemetryRecord& rec) {
  if (g_ringCount == RING_BUFFER_SIZE) {
    g_ringTail = (g_ringTail + 1) % RING_BUFFER_SIZE;
    g_ringCount--;
  }
  g_ringBuf[g_ringHead] = rec;
  g_ringHead = (g_ringHead + 1) % RING_BUFFER_SIZE;
  g_ringCount++;
}

static bool ringPopLocked(TelemetryRecord& out) {
  if (g_ringCount == 0) return false;
  out = g_ringBuf[g_ringTail];
  g_ringTail = (g_ringTail + 1) % RING_BUFFER_SIZE;
  g_ringCount--;
  return true;
}

// ============================================================================
// 6. NVS PERSISTENCE (4 CIRCUITS, WEAR-PROTECTED)
// ============================================================================
static void loadAllFromNvs() {
  g_prefs.begin("energy_4ch", true);
  float defaultFactor = g_useAds1115 ? DEFAULT_ADS_FACTOR : DEFAULT_ESP_FACTOR;
  float defaultDead   = g_useAds1115 ? 0.03f : 0.06f;

  for (uint8_t i = 0; i < NUM_CIRCUITS; i++) {
    char kFac[12], kVol[12], kPf[12], kDb[12], kKwh[12];
    snprintf(kFac, sizeof(kFac), "c%u_fac", i + 1);
    snprintf(kVol, sizeof(kVol), "c%u_vol", i + 1);
    snprintf(kPf,  sizeof(kPf),  "c%u_pf",  i + 1);
    snprintf(kDb,  sizeof(kDb),  "c%u_db",  i + 1);
    snprintf(kKwh, sizeof(kKwh), "c%u_kwh", i + 1);

    g_circuits[i].id          = i + 1;
    g_circuits[i].calFactor   = g_prefs.getFloat(kFac, defaultFactor);
    g_circuits[i].voltageV    = g_prefs.getFloat(kVol, 230.0f);
    g_circuits[i].powerFactor = g_prefs.getFloat(kPf,  0.95f);
    g_circuits[i].deadbandA   = g_prefs.getFloat(kDb,  defaultDead);
    g_circuits[i].energyKwh   = g_prefs.getDouble(kKwh, 0.0);
    if (isnan(g_circuits[i].energyKwh) || g_circuits[i].energyKwh < 0.0) {
      g_circuits[i].energyKwh = 0.0;
    }
    g_circuits[i].lastSaved = g_circuits[i].energyKwh;
    g_circuits[i].lastIntUs = esp_timer_get_time();

    Serial.printf("[NVS] Circuit %u: factor=%.5f V=%.1f PF=%.2f kWh=%.4f\n",
                  i + 1, g_circuits[i].calFactor, g_circuits[i].voltageV,
                  g_circuits[i].powerFactor, g_circuits[i].energyKwh);
  }
  g_prefs.end();
}

static void saveCircuitConfigToNvs(uint8_t idx, const CircuitState& c) {
  char kFac[12], kVol[12], kPf[12], kDb[12];
  snprintf(kFac, sizeof(kFac), "c%u_fac", idx + 1);
  snprintf(kVol, sizeof(kVol), "c%u_vol", idx + 1);
  snprintf(kPf,  sizeof(kPf),  "c%u_pf",  idx + 1);
  snprintf(kDb,  sizeof(kDb),  "c%u_db",  idx + 1);

  g_prefs.begin("energy_4ch", false);
  g_prefs.putFloat(kFac, c.calFactor);
  g_prefs.putFloat(kVol, c.voltageV);
  g_prefs.putFloat(kPf,  c.powerFactor);
  g_prefs.putFloat(kDb,  c.deadbandA);
  g_prefs.end();
}

static void saveAllEnergyToNvs(bool force = false) {
  double snapshot[NUM_CIRCUITS];
  double lastSaved[NUM_CIRCUITS];
  if (xSemaphoreTake(g_mutex, pdMS_TO_TICKS(50)) == pdTRUE) {
    for (uint8_t i = 0; i < NUM_CIRCUITS; i++) {
      snapshot[i]  = g_circuits[i].energyKwh;
      lastSaved[i] = g_circuits[i].lastSaved;
    }
    xSemaphoreGive(g_mutex);
  } else {
    return;
  }

  bool anyWrite = false;
  for (uint8_t i = 0; i < NUM_CIRCUITS; i++) {
    if (force || (snapshot[i] - lastSaved[i]) >= 0.0001) {
      if (!anyWrite) {
        g_prefs.begin("energy_4ch", false);
        anyWrite = true;
      }
      char kKwh[12];
      snprintf(kKwh, sizeof(kKwh), "c%u_kwh", i + 1);
      g_prefs.putDouble(kKwh, snapshot[i]);
      if (xSemaphoreTake(g_mutex, pdMS_TO_TICKS(20)) == pdTRUE) {
        g_circuits[i].lastSaved = snapshot[i];
        xSemaphoreGive(g_mutex);
      }
    }
  }
  if (anyWrite) {
    g_prefs.end();
    Serial.println(F("[NVS] Persisted updated kWh counters."));
  }
}

static void onCleanShutdown() { saveAllEnergyToNvs(true); }

static uint32_t getTimestamp() {
  time_t now = 0;
  time(&now);
  return (now > 1700000000) ? static_cast<uint32_t>(now) : (millis() / 1000);
}

// ============================================================================
// 7. CHANNEL RMS MEASUREMENT (ADS1115 PRIMARY / ESP32 ADC1 FALLBACK)
// ============================================================================
static float sampleAds1115ChannelRms(uint8_t ch) {
  static int16_t buf[MAX_ADS_SAMPLES];
  static const uint16_t MUX_MAP[4] = {
    ADS1X15_REG_CONFIG_MUX_SINGLE_0,
    ADS1X15_REG_CONFIG_MUX_SINGLE_1,
    ADS1X15_REG_CONFIG_MUX_SINGLE_2,
    ADS1X15_REG_CONFIG_MUX_SINGLE_3
  };

  // Start continuous conversion at 860 SPS on selected channel
  g_ads.startADCReading(MUX_MAP[ch], /*continuous=*/true);
  delayMicroseconds(1200); // Discard 1st conversion after mux switch

  int64_t startUs = esp_timer_get_time();
  int64_t nextUs  = startUs;
  int32_t sum     = 0;
  uint16_t count  = 0;

  // Collect ~172 samples over exactly 200 ms (10 full 50 Hz cycles)
  while ((esp_timer_get_time() - startUs) < WINDOW_US && count < MAX_ADS_SAMPLES) {
    while (esp_timer_get_time() < nextUs) {}
    nextUs += 1163; // 1 / 860 s = 1162.8 us

    int16_t raw = g_ads.getLastConversionResults();
    buf[count++] = raw;
    sum += raw;
  }

  if (count == 0) return 0.0f;
  double mean = static_cast<double>(sum) / static_cast<double>(count);
  double sumSq = 0.0;
  for (uint16_t i = 0; i < count; i++) {
    double diff = static_cast<double>(buf[i]) - mean;
    sumSq += diff * diff;
  }
  return static_cast<float>(sqrt(sumSq / static_cast<double>(count)));
}

static float sampleEsp32Adc1RmsMv(uint8_t pin) {
  static uint16_t buf[ESP_ADC_SAMPLES];
  uint32_t sum = 0;
  int64_t nextUs = esp_timer_get_time();

  for (uint16_t i = 0; i < ESP_ADC_SAMPLES; i++) {
    while (esp_timer_get_time() < nextUs) {}
    nextUs += 500; // 2 kHz
    uint16_t mv = static_cast<uint16_t>(analogReadMilliVolts(pin));
    buf[i] = mv;
    sum += mv;
  }

  double mean = static_cast<double>(sum) / static_cast<double>(ESP_ADC_SAMPLES);
  double sumSq = 0.0;
  for (uint16_t i = 0; i < ESP_ADC_SAMPLES; i++) {
    double diff = static_cast<double>(buf[i]) - mean;
    sumSq += diff * diff;
  }
  return static_cast<float>(sqrt(sumSq / static_cast<double>(ESP_ADC_SAMPLES)));
}

// ============================================================================
// 8. CORE 1 TASK: SEQUENTIAL 4-CIRCUIT SAMPLING (~820 ms / 1000 ms LOOP)
// ============================================================================
static void samplingTask(void* pvParameters) {
  esp_task_wdt_add(nullptr);
  TickType_t lastWake = xTaskGetTickCount();

  for (;;) {
    for (uint8_t i = 0; i < NUM_CIRCUITS; i++) {
      float rmsSignal = g_useAds1115
                          ? sampleAds1115ChannelRms(i)
                          : sampleEsp32Adc1RmsMv(FALLBACK_ADC1_PINS[i]);

      int64_t nowUs = esp_timer_get_time();
      TelemetryRecord rec{};

      if (xSemaphoreTake(g_mutex, pdMS_TO_TICKS(50)) == pdTRUE) {
        CircuitState& c = g_circuits[i];
        double dtSec = static_cast<double>(nowUs - c.lastIntUs) / 1000000.0;
        c.lastIntUs = nowUs;

        float iRms = c.calFactor * rmsSignal;
        if (iRms < c.deadbandA) iRms = 0.0f;

        float pRealW = iRms * c.voltageV * c.powerFactor;
        if (dtSec > 0.0 && dtSec < 10.0) {
          c.energyKwh += (static_cast<double>(pRealW) * dtSec) / 3600000.0;
        }

        rec.circuitId = c.id;
        rec.currentA  = iRms;
        rec.powerW    = pRealW;
        rec.energyKwh = c.energyKwh;
        rec.voltageV  = c.voltageV;
        rec.timestamp = getTimestamp();

        ringPushLocked(rec);
        xSemaphoreGive(g_mutex);
      }
      esp_task_wdt_reset();
    }

    // 4 x 200 ms = ~820 ms -> maintains exact 1000 ms (1 Hz) cadence
    vTaskDelayUntil(&lastWake, pdMS_TO_TICKS(SCAN_PERIOD_MS));
  }
}

// ============================================================================
// 9. MQTT CONFIG & PUBLISHING (CORE 0)
// ============================================================================
static void onMqttMessage(char* topic, byte* payload, unsigned int length) {
  if (TOPIC_CFG_SET != topic) return;

  JsonDocument doc;
  if (deserializeJson(doc, payload, length) != DeserializationError::Ok) {
    g_mqtt.publish(TOPIC_CFG_ACK.c_str(), "{\"status\":\"error\",\"reason\":\"invalid_json\"}");
    return;
  }

  uint8_t cid = doc["circuit"] | 1;
  if (cid < 1 || cid > NUM_CIRCUITS) {
    g_mqtt.publish(TOPIC_CFG_ACK.c_str(), "{\"status\":\"error\",\"reason\":\"invalid_circuit\"}");
    return;
  }
  uint8_t idx = cid - 1;

  CircuitState next{};
  if (xSemaphoreTake(g_mutex, pdMS_TO_TICKS(50)) == pdTRUE) {
    next = g_circuits[idx];
    xSemaphoreGive(g_mutex);
  } else {
    return;
  }

  if (doc["factor"].is<float>())   next.calFactor   = doc["factor"].as<float>();
  if (doc["pf"].is<float>())       next.powerFactor = doc["pf"].as<float>();
  if (doc["voltage"].is<float>())  next.voltageV    = doc["voltage"].as<float>();
  if (doc["deadband"].is<float>()) next.deadbandA   = doc["deadband"].as<float>();

  if (next.calFactor <= 0.0001f || next.calFactor >= 1.0f ||
      next.powerFactor <= 0.1f  || next.powerFactor > 1.0f ||
      next.voltageV < 100.0f    || next.voltageV > 280.0f) {
    g_mqtt.publish(TOPIC_CFG_ACK.c_str(), "{\"status\":\"error\",\"reason\":\"out_of_bounds\"}");
    return;
  }

  saveCircuitConfigToNvs(idx, next);
  if (xSemaphoreTake(g_mutex, pdMS_TO_TICKS(50)) == pdTRUE) {
    g_circuits[idx].calFactor   = next.calFactor;
    g_circuits[idx].powerFactor = next.powerFactor;
    g_circuits[idx].voltageV    = next.voltageV;
    g_circuits[idx].deadbandA   = next.deadbandA;
    xSemaphoreGive(g_mutex);
  }

  char ack[128];
  snprintf(ack, sizeof(ack), "{\"status\":\"updated\",\"circuit\":%u,\"factor\":%.5f}",
           cid, next.calFactor);
  g_mqtt.publish(TOPIC_CFG_ACK.c_str(), ack, false);
}

static bool publishRecord(const TelemetryRecord& rec) {
  char topic[48];
  snprintf(topic, sizeof(topic), "home/energy/circuit%u/telemetry", rec.circuitId);

  JsonDocument doc;
  doc["circuit"]    = rec.circuitId;
  doc["current_a"]  = roundf(rec.currentA * 100.0f) / 100.0f;
  doc["power_w"]    = roundf(rec.powerW * 10.0f) / 10.0f;
  doc["energy_kwh"] = round(rec.energyKwh * 10000.0) / 10000.0;
  doc["voltage_v"]  = rec.voltageV;
  doc["timestamp"]  = rec.timestamp;

  char payload[200];
  serializeJson(doc, payload, sizeof(payload));
  return g_mqtt.publish(topic, payload, false);
}

static void commsTask(void* pvParameters) {
  esp_task_wdt_add(nullptr);

  uint32_t wifiBackoff = 2000, lastWifiTry = 0;
  uint32_t mqttBackoff = 2000, lastMqttTry = 0;
  uint32_t lastNvsSave = millis(), lastDrainSec = millis();
  uint8_t  drained = 0;
  bool     ntpReady = false;

  WiFi.mode(WIFI_STA);
  WiFi.setAutoReconnect(false);
  WiFi.begin(WIFI_SSID, WIFI_PASS);

  g_mqtt.setServer(MQTT_BROKER, MQTT_PORT);
  g_mqtt.setBufferSize(512);
  g_mqtt.setCallback(onMqttMessage);

  for (;;) {
    uint32_t nowMs = millis();

    if (WiFi.status() != WL_CONNECTED) {
      if (nowMs - lastWifiTry >= wifiBackoff) {
        lastWifiTry = nowMs;
        WiFi.disconnect();
        WiFi.begin(WIFI_SSID, WIFI_PASS);
        wifiBackoff = min<uint32_t>(wifiBackoff * 2, 60000);
      }
    } else {
      wifiBackoff = 2000;
      if (!ntpReady) {
        configTime(0, 0, NTP_SERVER);
        ntpReady = true;
      }

      if (!g_mqtt.connected()) {
        if (nowMs - lastMqttTry >= mqttBackoff) {
          lastMqttTry = nowMs;
          String cid = String("esp32-energy-4ch-") + NODE_ID;
          bool ok = (strlen(MQTT_USER) > 0)
                      ? g_mqtt.connect(cid.c_str(), MQTT_USER, MQTT_PASS,
                                       TOPIC_STATUS.c_str(), 1, true, "offline")
                      : g_mqtt.connect(cid.c_str(),
                                       TOPIC_STATUS.c_str(), 1, true, "offline");
          if (ok) {
            mqttBackoff = 2000;
            g_mqtt.publish(TOPIC_STATUS.c_str(), "online", true);
            g_mqtt.subscribe(TOPIC_CFG_SET.c_str(), 1);
            Serial.println(F("[MQTT] Connected (4-ch mode)."));
          } else {
            mqttBackoff = min<uint32_t>(mqttBackoff * 2, 60000);
          }
        }
      } else {
        g_mqtt.loop();

        if (nowMs - lastDrainSec >= 1000) {
          lastDrainSec = nowMs;
          drained = 0;
        }
        while (drained < DRAIN_MAX_PER_SEC) {
          TelemetryRecord rec{};
          bool hasItem = false;
          if (xSemaphoreTake(g_mutex, pdMS_TO_TICKS(20)) == pdTRUE) {
            hasItem = ringPopLocked(rec);
            xSemaphoreGive(g_mutex);
          }
          if (!hasItem) break;

          if (publishRecord(rec)) {
            drained++;
            Serial.printf("[C%u] I=%.2fA | P=%.1fW | E=%.4fkWh | ts=%lu\n",
                          rec.circuitId, rec.currentA, rec.powerW,
                          rec.energyKwh, static_cast<unsigned long>(rec.timestamp));
          } else {
            if (xSemaphoreTake(g_mutex, pdMS_TO_TICKS(20)) == pdTRUE) {
              ringPushLocked(rec);
              xSemaphoreGive(g_mutex);
            }
            break;
          }
        }
      }
    }

    if (nowMs - lastNvsSave >= NVS_SAVE_PERIOD_MS) {
      lastNvsSave = nowMs;
      saveAllEnergyToNvs(false);
    }

    esp_task_wdt_reset();
    vTaskDelay(pdMS_TO_TICKS(20));
  }
}

// ============================================================================
// 10. SETUP & LOOP
// ============================================================================
void setup() {
  Serial.begin(115200);
  delay(300);
  Serial.println(F("\n=== Step 7/10: 4-Circuit Energy Monitor (ADS1115 + ADC1 Fallback) ==="));

  TOPIC_STATUS  = String("home/energy/device/") + NODE_ID + "/status";
  TOPIC_CFG_SET = String("home/energy/device/") + NODE_ID + "/config/set";
  TOPIC_CFG_ACK = String("home/energy/device/") + NODE_ID + "/config/ack";

  // Auto-detect ADS1115 on I2C (400 kHz Fast Mode)
  Wire.begin(I2C_SDA_PIN, I2C_SCL_PIN);
  Wire.setClock(400000);
  if (g_ads.begin(ADS1115_ADDR, &Wire)) {
    g_useAds1115 = true;
    g_ads.setGain(GAIN_ONE);               // +/-4.096V (0.125 mV/LSB) - safe for 0-3.3V
    g_ads.setDataRate(RATE_ADS1115_860SPS); // Max speed: ~172 samples / 200 ms
    Serial.println(F("[ADC] ADS1115 detected at 0x48 (16-bit, GAIN_ONE, 860 SPS)."));
  } else {
    g_useAds1115 = false;
    analogReadResolution(12);
    for (uint8_t i = 0; i < NUM_CIRCUITS; i++) {
      analogSetPinAttenuation(FALLBACK_ADC1_PINS[i], ADC_11db);
    }
    Serial.println(F("[ADC] ADS1115 not found -> Falling back to ESP32 ADC1 (GPIO34,35,32,33)."));
  }

  g_mutex = xSemaphoreCreateMutex();
  loadAllFromNvs();
  esp_register_shutdown_handler(onCleanShutdown);

#if ESP_IDF_VERSION_MAJOR >= 5
  esp_task_wdt_config_t wdtCfg = {
    .timeout_ms = WDT_TIMEOUT_S * 1000, .idle_core_mask = 0, .trigger_panic = true
  };
  esp_task_wdt_reconfigure(&wdtCfg);
#else
  esp_task_wdt_init(WDT_TIMEOUT_S, true);
#endif

  xTaskCreatePinnedToCore(samplingTask, "ADC_4Ch_Sample", 4096, nullptr, 3, nullptr, 1);
  xTaskCreatePinnedToCore(commsTask,    "WiFi_MQTT_Comms", 6144, nullptr, 1, nullptr, 0);
}

void loop() {
  vTaskDelay(pdMS_TO_TICKS(1000));
}
