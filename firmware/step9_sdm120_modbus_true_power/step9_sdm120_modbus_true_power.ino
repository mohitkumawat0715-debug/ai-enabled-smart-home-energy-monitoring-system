/**
 * Step 9/10 — Upgrade Path B: ESP32 + Eastron SDM120-Modbus (RS-485 DIN Rail Meter)
 *
 * SAFETY: SDM120 DIN-rail series wiring in the DB box MUST be performed ONLY by a licensed electrician.
 *
 * Protocol: Modbus RTU over RS-485 (MAX3485 3.3V transceiver -> ESP32 UART2 GPIO16/17 + DE/RE GPIO4)
 *           Function Code 0x04 (Read Input Registers), IEEE-754 32-bit Big-Endian floats.
 *           Factory default SDM120 serial settings: 2400 baud, 8N1, Slave ID 1.
 *
 * Libraries required:
 *   - ModbusMaster (4-20ma/ModbusMaster)
 *   - PubSubClient, ArduinoJson v7, WiFi
 */

#include <Arduino.h>
#include <WiFi.h>
#include <PubSubClient.h>
#include <ArduinoJson.h>
#include <ModbusMaster.h>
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

// --- RS-485 / SDM120 Config ---
constexpr uint8_t  RS485_RX_PIN    = 16;
constexpr uint8_t  RS485_TX_PIN    = 17;
constexpr uint8_t  RS485_DE_RE_PIN = 4;    // High = TX, Low = RX
constexpr uint8_t  SDM120_SLAVE_ID = 1;
constexpr uint32_t SDM120_BAUD     = 2400; // Factory default (change to 9600 if configured)

// Eastron SDM120-Modbus Input Register Addresses (Function Code 0x04)
constexpr uint16_t REG_VOLTAGE     = 0x0000; // V
constexpr uint16_t REG_CURRENT     = 0x0006; // A
constexpr uint16_t REG_POWER       = 0x000C; // Active Power (W)
constexpr uint16_t REG_PF          = 0x001E; // Power Factor
constexpr uint16_t REG_FREQUENCY   = 0x0046; // Hz
constexpr uint16_t REG_ENERGY_KWH  = 0x0156; // Total Active Energy (kWh)

ModbusMaster node;
WiFiClient   wifiClient;
PubSubClient mqtt(wifiClient);

static void preTransmission()  { digitalWrite(RS485_DE_RE_PIN, HIGH); }
static void postTransmission() { digitalWrite(RS485_DE_RE_PIN, LOW);  }

static bool readSdmFloat(uint16_t regAddr, float& outVal) {
  // SDM120 live measurements are Input Registers (FC 0x04), 2 registers = 32-bit float
  uint8_t res = node.readInputRegisters(regAddr, 2);
  if (res != node.ku8MBSuccess) {
    return false;
  }
  uint32_t combined = (static_cast<uint32_t>(node.getResponseBuffer(0)) << 16) |
                       static_cast<uint32_t>(node.getResponseBuffer(1));
  memcpy(&outVal, &combined, sizeof(float));
  return !isnan(outVal);
}

static uint32_t getEpoch() {
  time_t now = 0;
  time(&now);
  return (now > 1700000000) ? static_cast<uint32_t>(now) : (millis() / 1000);
}

static void ensureConnected() {
  if (WiFi.status() != WL_CONNECTED || mqtt.connected()) return;
  static uint32_t lastTry = 0;
  if (millis() - lastTry < 5000) return;
  lastTry = millis();

  String statusTopic = String("home/energy/device/") + NODE_ID + "/status";
  if (mqtt.connect("esp32-sdm120-node1", MQTT_USER, MQTT_PASS,
                   statusTopic.c_str(), 1, true, "offline")) {
    mqtt.publish(statusTopic.c_str(), "online", true);
    Serial.println(F("[MQTT] Connected (SDM120 Modbus)."));
  }
}

void setup() {
  Serial.begin(115200);
  pinMode(RS485_DE_RE_PIN, OUTPUT);
  digitalWrite(RS485_DE_RE_PIN, LOW);

  Serial2.begin(SDM120_BAUD, SERIAL_8N1, RS485_RX_PIN, RS485_TX_PIN);
  node.begin(SDM120_SLAVE_ID, Serial2);
  node.preTransmission(preTransmission);
  node.postTransmission(postTransmission);

  WiFi.mode(WIFI_STA);
  WiFi.begin(WIFI_SSID, WIFI_PASS);
  configTime(0, 0, "pool.ntp.org");

  mqtt.setServer(MQTT_BROKER, MQTT_PORT);
  mqtt.setBufferSize(512);
}

void loop() {
  ensureConnected();
  mqtt.loop();

  static uint32_t lastPollMs = 0;
  if (millis() - lastPollMs < 2000) return; // Poll every 2 s (safe for 2400 baud RS-485)
  lastPollMs = millis();

  float v = 0, i = 0, p = 0, pf = 0, hz = 0, kwh = 0;
  bool ok = readSdmFloat(REG_VOLTAGE,    v)  &&
            readSdmFloat(REG_CURRENT,    i)  &&
            readSdmFloat(REG_POWER,      p)  &&
            readSdmFloat(REG_PF,         pf) &&
            readSdmFloat(REG_FREQUENCY,  hz) &&
            readSdmFloat(REG_ENERGY_KWH, kwh);

  if (!ok) {
    Serial.println(F("[MODBUS] SDM120 read failed — check A/B polarity, baud (2400), and Slave ID."));
    return;
  }

  // Same backward-compatible JSON format for Grafana + Home Assistant
  JsonDocument doc;
  doc["circuit"]      = 1;
  doc["mode"]         = "modbus";
  doc["current_a"]    = roundf(i * 100.0f) / 100.0f;
  doc["power_w"]      = roundf(p * 10.0f) / 10.0f;
  doc["energy_kwh"]   = roundf(kwh * 1000.0f) / 1000.0f;
  doc["voltage_v"]    = roundf(v * 10.0f) / 10.0f;
  doc["power_factor"] = roundf(pf * 100.0f) / 100.0f;
  doc["frequency_hz"] = roundf(hz * 10.0f) / 10.0f;
  doc["timestamp"]    = getEpoch();

  char payload[256];
  serializeJson(doc, payload, sizeof(payload));

  if (mqtt.connected()) {
    mqtt.publish("home/energy/circuit1/telemetry", payload, false);
  }
  Serial.println(payload);
}
