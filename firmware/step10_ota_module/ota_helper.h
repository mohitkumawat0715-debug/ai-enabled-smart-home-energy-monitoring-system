/**
 * Step 10/10: Drop-In ArduinoOTA + Firmware Versioning + Dual-Partition Rollback Helper
 *
 * Include this header in Step 4 / Step 7 / Step 9 sketches.
 * Partition Scheme required in Arduino IDE: "Default 4MB with spiffs (1.2MB APP/1.5MB SPIFFS)"
 * (Dual OTA slots: app0 + app1 enable automatic rollback if new firmware crashes on boot.)
 */

#pragma once

#include <Arduino.h>
#include <ArduinoOTA.h>
#include <PubSubClient.h>
#include <esp_ota_ops.h>

// Semantic Version (MAJOR.MINOR.PATCH)
static const char* FW_VERSION       = "v1.0.0";
static const char* OTA_HOSTNAME     = "energy-node1";
static const char* OTA_PASSWORD     = "CHANGE_ME_STRONG_OTA_PASS"; // Mandatory!

static volatile bool g_otaInProgress = false;

/**
 * Call once in setup() AFTER WiFi connects.
 */
inline void initEnergyOta(const char* nodeId) {
  ArduinoOTA.setHostname(OTA_HOSTNAME);
  ArduinoOTA.setPassword(OTA_PASSWORD);
  ArduinoOTA.setPort(3232);

  ArduinoOTA.onStart([]() {
    g_otaInProgress = true;
    String type = (ArduinoOTA.getCommand() == U_FLASH) ? "firmware" : "filesystem";
    Serial.printf("[OTA] Update starting (%s)... Pausing ADC sampling.\n", type.c_str());
  });

  ArduinoOTA.onEnd([]() {
    Serial.println(F("\n[OTA] Update complete! Rebooting into new partition..."));
  });

  ArduinoOTA.onProgress([](unsigned int progress, unsigned int total) {
    static uint8_t lastPct = 255;
    uint8_t pct = static_cast<uint8_t>((progress * 100U) / total);
    if (pct != lastPct && (pct % 10 == 0)) {
      lastPct = pct;
      Serial.printf("[OTA] Progress: %u%%\n", pct);
    }
  });

  ArduinoOTA.onError([](ota_error_t error) {
    g_otaInProgress = false;
    Serial.printf("[OTA] Error[%u]: ", error);
    if (error == OTA_AUTH_ERROR)         Serial.println(F("Auth Failed"));
    else if (error == OTA_BEGIN_ERROR)   Serial.println(F("Begin Failed"));
    else if (error == OTA_CONNECT_ERROR) Serial.println(F("Connect Failed"));
    else if (error == OTA_RECEIVE_ERROR) Serial.println(F("Receive Failed"));
    else if (error == OTA_END_ERROR)     Serial.println(F("End Failed"));
  });

  ArduinoOTA.begin();
  Serial.printf("[OTA] Ready: %s.local (FW %s)\n", OTA_HOSTNAME, FW_VERSION);
  (void)nodeId;
}

/**
 * Call once right after MQTT connects cleanly:
 *   1) Publishes retained firmware version to home/energy/device/<nodeId>/firmware_version
 *   2) Marks the new OTA partition valid (cancels automatic rollback to previous firmware)
 */
inline void publishFirmwareVersionAndConfirmOta(PubSubClient& mqtt, const char* nodeId) {
  String verTopic = String("home/energy/device/") + nodeId + "/firmware_version";
  mqtt.publish(verTopic.c_str(), FW_VERSION, true); // Retained = true

  // Confirm new firmware is healthy so ESP32 bootloader will NOT roll back on next reboot
  esp_ota_mark_app_valid_cancel_rollback();
  Serial.printf("[OTA] Published %s = %s (partition confirmed valid)\n",
                verTopic.c_str(), FW_VERSION);
}

/**
 * Call frequently inside Core 0 commsTask / loop().
 */
inline void handleEnergyOta() {
  ArduinoOTA.handle();
}
