/**
 * Step 4/10: Smart Home Energy Monitor — Production ESP32 Firmware (Sampling, RMS, Power/kWh, MQTT)
 *
 * Architecture (Dual-Core FreeRTOS):
 *   - Core 1 (High Priority): ADC1 sampling (400 samples @ 2 kHz = 200 ms = 10 cycles @ 50 Hz),
 *                             dynamic mean subtraction, RMS, Power, kWh integration, Ring Buffer push.
 *   - Core 0 (Normal Priority): Non-blocking WiFi + NTP + MQTT (LWT, exponential backoff),
 *                               1 Hz live publishing, throttled offline buffer drain,
 *                               MQTT runtime config updates, 60 s NVS kWh persistence.
 *
 * Libraries required (Arduino IDE / PlatformIO):
 *   - WiFi, Preferences, time.h, esp_task_wdt.h (built-in ESP32 Arduino Core 2.x / 3.x)
 *   - PubSubClient (knolleary/PubSubClient)
 *   - ArduinoJson (bblanchon/ArduinoJson v7.x)
 *
 * Note: Easily expandable to 4 circuits by changing NUM_CIRCUITS to 4 and adding GPIO35, 32, 33.
 */

#include <Arduino.h>
#include <WiFi.h>
#include <Preferences.h>
#include <PubSubClient.h>
#include <ArduinoJson.h>
#include <esp_task_wdt.h>
#include <esp_idf_version.h>
#include <time.h>
#include <math.h>

// ============================================================================
// 1. USER CONFIGURATION (Edit before flashing)
// ============================================================================
static const char* WIFI_SSID         = "YOUR_WIFI_SSID";
static const char* WIFI_PASS         = "YOUR_WIFI_PASSWORD";
static const char* MQTT_BROKER       = "192.168.1.100";
static const uint16_t MQTT_PORT      = 1883;
static const char* MQTT_USER         = ""; // Leave empty if anonymous Mosquitto
static const char* MQTT_PASS         = "";
static const char* NODE_ID           = "node1";
static const char* NTP_SERVER        = "pool.ntp.org";

// ============================================================================
// 2. HARDWARE & SAMPLING CONSTANTS
// ============================================================================
constexpr uint8_t  CT_ADC_PIN         = 34;     // ADC1_CH6 (input-only, WiFi-safe)
constexpr uint16_t SAMPLE_RATE_HZ     = 2000;   // 40 samples per 20 ms (50 Hz) cycle
constexpr uint16_t SAMPLE_INTERVAL_US = 1000000 / SAMPLE_RATE_HZ; // 500 us
constexpr uint16_t NUM_SAMPLES        = 400;    // 200 ms = 10 full 50 Hz cycles
constexpr uint32_t PUBLISH_PERIOD_MS  = 1000;   // 1 Hz sampling & publish cadence
constexpr uint32_t NVS_SAVE_PERIOD_MS = 60000;  // Persist kWh every 60 s only
constexpr uint32_t WDT_TIMEOUT_S      = 15;     // Hardware watchdog timeout
constexpr size_t   RING_BUFFER_SIZE   = 500;    // ~8.3 min offline @ 1 Hz
constexpr uint8_t  DRAIN_MAX_PER_SEC  = 5;      // Throttled offline drain rate

// ============================================================================
// 3. DATA STRUCTURES
// ============================================================================
struct CircuitConfig {
  uint8_t id          = 1;
  char    name[24]    = "circuit1";
  float   calFactor   = 0.0500f;  // A per mV_rms (50A:50mA + 20 Ohm => 0.0500 A/mV)
  float   voltageV    = 230.0f;   // Nominal RMS voltage (V)
  float   powerFactor = 0.95f;    // Estimated PF (configurable via MQTT)
  float   deadbandA   = 0.06f;    // Noise-floor deadband (A)
};

struct TelemetryRecord {
  uint8_t  circuitId;
  float    currentA;
  float    powerW;
  double   energyKwh;
  float    voltageV;
  uint32_t timestamp;             // Unix epoch (or uptime seconds if NTP not yet synced)
};

// ============================================================================
// 4. GLOBALS & THREAD-SAFE PRIMITIVES
// ============================================================================
static CircuitConfig   g_cfg;
static double          g_energyKwh        = 0.0;
static double          g_lastSavedKwh     = 0.0;
static uint32_t        g_droppedRecords   = 0;

// Circular RAM ring buffer for offline resilience
static TelemetryRecord g_ringBuf[RING_BUFFER_SIZE];
static size_t          g_ringHead         = 0;
static size_t          g_ringTail         = 0;
static size_t          g_ringCount        = 0;

static SemaphoreHandle_t g_stateMutex     = nullptr;
static TaskHandle_t      g_samplingTask   = nullptr;
static TaskHandle_t      g_commsTask      = nullptr;

static Preferences       g_prefs;
static WiFiClient        g_wifiClient;
static PubSubClient      g_mqtt(g_wifiClient);

// MQTT Topics
static String TOPIC_TELEMETRY;
static String TOPIC_POWER;
static String TOPIC_CURRENT;
static String TOPIC_ENERGY;
static String TOPIC_STATUS;
static String TOPIC_CFG_SET;
static String TOPIC_CFG_ACK;

// ============================================================================
// 5. RING BUFFER HELPERS (Call under g_stateMutex)
// ============================================================================
static void ringPushLocked(const TelemetryRecord& rec) {
  if (g_ringCount == RING_BUFFER_SIZE) {
    // Buffer full: overwrite oldest record
    g_ringTail = (g_ringTail + 1) % RING_BUFFER_SIZE;
    g_ringCount--;
    g_droppedRecords++;
  }
  g_ringBuf[g_ringHead] = rec;
  g_ringHead = (g_ringHead + 1) % RING_BUFFER_SIZE;
  g_ringCount++;
}

static bool ringPopLocked(TelemetryRecord& outRec) {
  if (g_ringCount == 0) return false;
  outRec = g_ringBuf[g_ringTail];
  g_ringTail = (g_ringTail + 1) % RING_BUFFER_SIZE;
  g_ringCount--;
  return true;
}

// ============================================================================
// 6. NVS PERSISTENCE (Wear-Protected)
// ============================================================================
static void loadStateFromNvs() {
  g_prefs.begin("energy_mon", true);
  g_cfg.calFactor   = g_prefs.getFloat("c1_factor",   0.0500f);
  g_cfg.voltageV    = g_prefs.getFloat("c1_voltage",  230.0f);
  g_cfg.powerFactor = g_prefs.getFloat("c1_pf",       0.95f);
  g_cfg.deadbandA   = g_prefs.getFloat("c1_deadband", 0.06f);
  String nameStr    = g_prefs.getString("c1_name",    "circuit1");
  strlcpy(g_cfg.name, nameStr.c_str(), sizeof(g_cfg.name));

  g_energyKwh    = g_prefs.getDouble("c1_kwh", 0.0);
  if (isnan(g_energyKwh) || g_energyKwh < 0.0) g_energyKwh = 0.0;
  g_lastSavedKwh = g_energyKwh;
  g_prefs.end();

  Serial.printf("[NVS] Restored: name=%s factor=%.4f V=%.1f PF=%.2f deadband=%.2fA kWh=%.4f\n",
                g_cfg.name, g_cfg.calFactor, g_cfg.voltageV,
                g_cfg.powerFactor, g_cfg.deadbandA, g_energyKwh);
}

static bool saveConfigToNvs(const CircuitConfig& next) {
  bool changed = (fabsf(next.calFactor   - g_cfg.calFactor)   > 1e-6f) ||
                 (fabsf(next.voltageV    - g_cfg.voltageV)    > 1e-3f) ||
                 (fabsf(next.powerFactor - g_cfg.powerFactor) > 1e-4f) ||
                 (fabsf(next.deadbandA   - g_cfg.deadbandA)   > 1e-4f) ||
                 (strcmp(next.name, g_cfg.name) != 0);
  if (!changed) return false;

  g_prefs.begin("energy_mon", false);
  g_prefs.putFloat("c1_factor",   next.calFactor);
  g_prefs.putFloat("c1_voltage",  next.voltageV);
  g_prefs.putFloat("c1_pf",       next.powerFactor);
  g_prefs.putFloat("c1_deadband", next.deadbandA);
  g_prefs.putString("c1_name",    next.name);
  g_prefs.end();
  return true;
}

static void saveEnergyToNvsIfChanged(bool force = false) {
  double currentKwh = 0.0;
  if (xSemaphoreTake(g_stateMutex, pdMS_TO_TICKS(50)) == pdTRUE) {
    currentKwh = g_energyKwh;
    xSemaphoreGive(g_stateMutex);
  } else {
    return;
  }

  // Flash wear protection: write only if kWh increased by >= 0.0001 kWh (or clean shutdown)
  if (!force && (currentKwh - g_lastSavedKwh) < 0.0001) {
    return;
  }

  g_prefs.begin("energy_mon", false);
  g_prefs.putDouble("c1_kwh", currentKwh);
  g_prefs.end();
  g_lastSavedKwh = currentKwh;

  Serial.printf("[NVS] Persisted cumulative energy: %.4f kWh\n", currentKwh);
}

static void onCleanShutdown() {
  saveEnergyToNvsIfChanged(true);
}

// ============================================================================
// 7. TIMESTAMP HELPER
// ============================================================================
static uint32_t getCurrentTimestamp() {
  time_t now = 0;
  time(&now);
  if (now > 1700000000) {
    return static_cast<uint32_t>(now);
  }
  return millis() / 1000; // Fallback before NTP sync
}

// ============================================================================
// 8. CORE 1 TASK: HIGH-PRIORITY ADC SAMPLING, RMS & ENERGY INTEGRATION
// ============================================================================
static void samplingTask(void* pvParameters) {
  esp_task_wdt_add(nullptr);

  static uint16_t sampleMv[NUM_SAMPLES];
  TickType_t lastWakeTick = xTaskGetTickCount();
  int64_t lastIntegrateUs = esp_timer_get_time();

  for (;;) {
    // 1) Deterministic 2 kHz sampling for 200 ms (10 full 50 Hz cycles)
    uint32_t sumMv = 0;
    int64_t nextSampleUs = esp_timer_get_time();

    for (uint16_t i = 0; i < NUM_SAMPLES; i++) {
      while (esp_timer_get_time() < nextSampleUs) {
        // Busy-wait sub-millisecond for jitter-free 500 us pacing
      }
      nextSampleUs += SAMPLE_INTERVAL_US;

      uint16_t mv = static_cast<uint16_t>(analogReadMilliVolts(CT_ADC_PIN));
      sampleMv[i] = mv;
      sumMv += mv;
    }

    // 2) Dynamic mean subtraction (eliminates DC bias & LDO drift)
    float meanMv = static_cast<float>(sumMv) / static_cast<float>(NUM_SAMPLES);
    double sumSq = 0.0;
    for (uint16_t i = 0; i < NUM_SAMPLES; i++) {
      double diff = static_cast<double>(sampleMv[i]) - static_cast<double>(meanMv);
      sumSq += diff * diff;
    }
    float vRmsMv = static_cast<float>(sqrt(sumSq / static_cast<double>(NUM_SAMPLES)));

    // 3) Read active config snapshot & compute Irms, Power, and delta kWh
    int64_t nowUs = esp_timer_get_time();
    double deltaSec = static_cast<double>(nowUs - lastIntegrateUs) / 1000000.0;
    lastIntegrateUs = nowUs;

    TelemetryRecord rec{};
    if (xSemaphoreTake(g_stateMutex, pdMS_TO_TICKS(50)) == pdTRUE) {
      float iRmsA = g_cfg.calFactor * vRmsMv;
      if (iRmsA < g_cfg.deadbandA) {
        iRmsA = 0.0f;
      }

      float apparentW = iRmsA * g_cfg.voltageV;
      float realPowerW = apparentW * g_cfg.powerFactor;

      // Energy: kWh += (P_real * delta_time_seconds) / 3,600,000
      if (deltaSec > 0.0 && deltaSec < 10.0) {
        g_energyKwh += (static_cast<double>(realPowerW) * deltaSec) / 3600000.0;
      }

      rec.circuitId = g_cfg.id;
      rec.currentA  = iRmsA;
      rec.powerW    = realPowerW;
      rec.energyKwh = g_energyKwh;
      rec.voltageV  = g_cfg.voltageV;
      rec.timestamp = getCurrentTimestamp();

      // Always push to ring buffer; Core 0 drains immediately when online
      ringPushLocked(rec);
      xSemaphoreGive(g_stateMutex);
    }

    esp_task_wdt_reset();

    // Maintain exact 1000 ms cadence without delay()
    vTaskDelayUntil(&lastWakeTick, pdMS_TO_TICKS(PUBLISH_PERIOD_MS));
  }
}

// ============================================================================
// 9. MQTT CALLBACK: RUNTIME CONFIG UPDATES
// ============================================================================
static void onMqttMessage(char* topic, byte* payload, unsigned int length) {
  if (TOPIC_CFG_SET != topic) return;

  JsonDocument doc;
  if (deserializeJson(doc, payload, length) != DeserializationError::Ok) {
    g_mqtt.publish(TOPIC_CFG_ACK.c_str(), "{\"status\":\"error\",\"reason\":\"invalid_json\"}");
    return;
  }

  CircuitConfig next{};
  if (xSemaphoreTake(g_stateMutex, pdMS_TO_TICKS(50)) == pdTRUE) {
    next = g_cfg;
    xSemaphoreGive(g_stateMutex);
  } else {
    return;
  }

  if (doc["factor"].is<float>())      next.calFactor   = doc["factor"].as<float>();
  if (doc["pf"].is<float>())          next.powerFactor = doc["pf"].as<float>();
  if (doc["voltage"].is<float>())     next.voltageV    = doc["voltage"].as<float>();
  if (doc["deadband"].is<float>())    next.deadbandA   = doc["deadband"].as<float>();
  if (doc["name"].is<const char*>())  strlcpy(next.name, doc["name"], sizeof(next.name));

  // Bounds validation
  if (next.calFactor <= 0.001f || next.calFactor >= 1.0f ||
      next.powerFactor <= 0.1f || next.powerFactor > 1.0f ||
      next.voltageV < 100.0f   || next.voltageV > 280.0f ||
      next.deadbandA < 0.0f    || next.deadbandA > 2.0f) {
    g_mqtt.publish(TOPIC_CFG_ACK.c_str(), "{\"status\":\"error\",\"reason\":\"out_of_bounds\"}");
    return;
  }

  bool saved = saveConfigToNvs(next);
  if (xSemaphoreTake(g_stateMutex, pdMS_TO_TICKS(50)) == pdTRUE) {
    g_cfg = next;
    xSemaphoreGive(g_stateMutex);
  }

  JsonDocument ack;
  ack["status"]   = saved ? "updated" : "unchanged";
  ack["factor"]   = next.calFactor;
  ack["pf"]       = next.powerFactor;
  ack["voltage"]  = next.voltageV;
  ack["name"]     = next.name;
  String ackStr;
  serializeJson(ack, ackStr);
  g_mqtt.publish(TOPIC_CFG_ACK.c_str(), ackStr.c_str(), false);

  Serial.printf("[CFG] MQTT config %s: %s\n", saved ? "saved" : "unchanged", ackStr.c_str());
}

// ============================================================================
// 10. PUBLISH HELPER
// ============================================================================
static bool publishRecord(const TelemetryRecord& rec, bool publishScalars) {
  JsonDocument doc;
  doc["circuit"]    = rec.circuitId;
  doc["current_a"]  = roundf(rec.currentA * 100.0f) / 100.0f;
  doc["power_w"]    = roundf(rec.powerW * 10.0f) / 10.0f;
  doc["energy_kwh"] = round(rec.energyKwh * 10000.0) / 10000.0;
  doc["voltage_v"]  = rec.voltageV;
  doc["timestamp"]  = rec.timestamp;

  char jsonBuf[200];
  serializeJson(doc, jsonBuf, sizeof(jsonBuf));

  // Live data always retained = false
  bool ok = g_mqtt.publish(TOPIC_TELEMETRY.c_str(), jsonBuf, false);

  if (ok && publishScalars) {
    char valBuf[24];
    snprintf(valBuf, sizeof(valBuf), "%.1f", rec.powerW);
    g_mqtt.publish(TOPIC_POWER.c_str(), valBuf, false);

    snprintf(valBuf, sizeof(valBuf), "%.2f", rec.currentA);
    g_mqtt.publish(TOPIC_CURRENT.c_str(), valBuf, false);

    snprintf(valBuf, sizeof(valBuf), "%.4f", rec.energyKwh);
    g_mqtt.publish(TOPIC_ENERGY.c_str(), valBuf, false);
  }

  return ok;
}

// ============================================================================
// 11. CORE 0 TASK: WIFI, NTP, MQTT RECONNECT, BUFFER DRAIN & NVS TIMER
// ============================================================================
static void commsTask(void* pvParameters) {
  esp_task_wdt_add(nullptr);

  uint32_t wifiBackoffMs   = 2000;
  uint32_t lastWifiTryMs   = 0;
  uint32_t mqttBackoffMs   = 2000;
  uint32_t lastMqttTryMs   = 0;
  uint32_t lastNvsSaveMs   = millis();
  uint32_t lastDrainWindow = millis();
  uint8_t  drainedThisSec  = 0;
  bool     ntpConfigured   = false;

  WiFi.mode(WIFI_STA);
  WiFi.setAutoReconnect(false); // Managed explicitly with exponential backoff
  WiFi.begin(WIFI_SSID, WIFI_PASS);

  g_mqtt.setServer(MQTT_BROKER, MQTT_PORT);
  g_mqtt.setBufferSize(512);
  g_mqtt.setKeepAlive(30);
  g_mqtt.setCallback(onMqttMessage);

  for (;;) {
    uint32_t nowMs = millis();

    // 1) Non-blocking WiFi state machine with exponential backoff (2s -> 60s)
    if (WiFi.status() != WL_CONNECTED) {
      if (nowMs - lastWifiTryMs >= wifiBackoffMs) {
        lastWifiTryMs = nowMs;
        Serial.printf("[WiFi] Reconnecting (backoff %lus)...\n", wifiBackoffMs / 1000);
        WiFi.disconnect();
        WiFi.begin(WIFI_SSID, WIFI_PASS);
        wifiBackoffMs = min<uint32_t>(wifiBackoffMs * 2, 60000);
      }
    } else {
      if (wifiBackoffMs != 2000) {
        Serial.printf("[WiFi] Connected! IP: %s, RSSI: %d dBm\n",
                      WiFi.localIP().toString().c_str(), WiFi.RSSI());
        wifiBackoffMs = 2000;
      }
      if (!ntpConfigured) {
        configTime(0, 0, NTP_SERVER); // UTC epoch timestamps
        ntpConfigured = true;
      }

      // 2) Non-blocking MQTT reconnect with LWT & exponential backoff
      if (!g_mqtt.connected()) {
        if (nowMs - lastMqttTryMs >= mqttBackoffMs) {
          lastMqttTryMs = nowMs;
          String clientId = String("esp32-energy-") + NODE_ID;
          bool connected = false;
          if (strlen(MQTT_USER) > 0) {
            connected = g_mqtt.connect(clientId.c_str(), MQTT_USER, MQTT_PASS,
                                       TOPIC_STATUS.c_str(), 1, true, "offline");
          } else {
            connected = g_mqtt.connect(clientId.c_str(),
                                       TOPIC_STATUS.c_str(), 1, true, "offline");
          }

          if (connected) {
            mqttBackoffMs = 2000;
            g_mqtt.publish(TOPIC_STATUS.c_str(), "online", true); // Retained status
            g_mqtt.subscribe(TOPIC_CFG_SET.c_str(), 1);
            Serial.println(F("[MQTT] Connected, published online (LWT armed), subscribed config/set"));
          } else {
            Serial.printf("[MQTT] Connect failed (rc=%d), retry in %lus\n",
                          g_mqtt.state(), mqttBackoffMs / 1000);
            mqttBackoffMs = min<uint32_t>(mqttBackoffMs * 2, 60000);
          }
        }
      } else {
        g_mqtt.loop();

        // 3) Drain ring buffer (throttled to <= DRAIN_MAX_PER_SEC per second)
        if (nowMs - lastDrainWindow >= 1000) {
          lastDrainWindow = nowMs;
          drainedThisSec  = 0;
        }

        while (drainedThisSec < DRAIN_MAX_PER_SEC) {
          TelemetryRecord rec{};
          size_t remaining = 0;
          bool hasItem = false;

          if (xSemaphoreTake(g_stateMutex, pdMS_TO_TICKS(20)) == pdTRUE) {
            hasItem   = ringPopLocked(rec);
            remaining = g_ringCount;
            xSemaphoreGive(g_stateMutex);
          }
          if (!hasItem) break;

          // Publish scalars only for live (latest) record; JSON telemetry for all records
          bool isLive = (remaining == 0);
          if (publishRecord(rec, isLive)) {
            drainedThisSec++;
            Serial.printf("[PUB%s] I=%.2fA | P=%.1fW | E=%.4fkWh | V=%.0fV | ts=%lu | buf=%u\n",
                          isLive ? "" : "-BUF", rec.currentA, rec.powerW,
                          rec.energyKwh, rec.voltageV,
                          static_cast<unsigned long>(rec.timestamp),
                          static_cast<unsigned>(remaining));
          } else {
            // Re-queue failed record on disconnect
            if (xSemaphoreTake(g_stateMutex, pdMS_TO_TICKS(20)) == pdTRUE) {
              ringPushLocked(rec);
              xSemaphoreGive(g_stateMutex);
            }
            break;
          }
        }
      }
    }

    // 4) Periodic NVS kWh persistence every 60 seconds (never in tight loop)
    if (nowMs - lastNvsSaveMs >= NVS_SAVE_PERIOD_MS) {
      lastNvsSaveMs = nowMs;
      saveEnergyToNvsIfChanged(false);
    }

    // 5) Optional Serial clean-shutdown command ("SAVE" or "REBOOT")
    if (Serial.available()) {
      String cmd = Serial.readStringUntil('\n');
      cmd.trim();
      if (cmd.equalsIgnoreCase("SAVE")) {
        saveEnergyToNvsIfChanged(true);
      } else if (cmd.equalsIgnoreCase("REBOOT")) {
        saveEnergyToNvsIfChanged(true);
        ESP.restart();
      }
    }

    esp_task_wdt_reset();
    vTaskDelay(pdMS_TO_TICKS(25));
  }
}

// ============================================================================
// 12. SETUP & LOOP
// ============================================================================
void setup() {
  Serial.begin(115200);
  delay(300);

  Serial.println(F("\n=== Step 4/10: ESP32 Smart Energy Monitor (Dual-Core + MQTT) ==="));

  // Build MQTT topic strings
  TOPIC_TELEMETRY = "home/energy/circuit1/telemetry";
  TOPIC_POWER     = "home/energy/circuit1/power";
  TOPIC_CURRENT   = "home/energy/circuit1/current";
  TOPIC_ENERGY    = "home/energy/circuit1/energy";
  TOPIC_STATUS    = String("home/energy/device/") + NODE_ID + "/status";
  TOPIC_CFG_SET   = String("home/energy/device/") + NODE_ID + "/config/set";
  TOPIC_CFG_ACK   = String("home/energy/device/") + NODE_ID + "/config/ack";

  // Configure ADC1 (12-bit, 11 dB attenuation)
  analogReadResolution(12);
  analogSetPinAttenuation(CT_ADC_PIN, ADC_11db);

  // Initialize mutex, restore NVS state, register clean shutdown handler
  g_stateMutex = xSemaphoreCreateMutex();
  loadStateFromNvs();
  esp_register_shutdown_handler(onCleanShutdown);

  // Enable Task Watchdog Timer (compatible with Arduino-ESP32 2.x and 3.x)
#if ESP_IDF_VERSION_MAJOR >= 5
  esp_task_wdt_config_t wdtCfg = {
    .timeout_ms     = WDT_TIMEOUT_S * 1000,
    .idle_core_mask = 0,
    .trigger_panic  = true
  };
  esp_task_wdt_reconfigure(&wdtCfg);
#else
  esp_task_wdt_init(WDT_TIMEOUT_S, true);
#endif

  // Launch Core 1 high-priority ADC Sampling task
  xTaskCreatePinnedToCore(samplingTask, "ADC_Sampling", 4096, nullptr, 3, &g_samplingTask, 1);

  // Launch Core 0 WiFi / MQTT / NVS Comms task
  xTaskCreatePinnedToCore(commsTask, "WiFi_MQTT_Comms", 6144, nullptr, 1, &g_commsTask, 0);
}

void loop() {
  // Arduino loopTask idle — all work handled by pinned FreeRTOS tasks
  vTaskDelay(pdMS_TO_TICKS(1000));
}
