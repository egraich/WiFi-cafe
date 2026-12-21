#include <Arduino.h>
#include <WiFi.h>
#ifdef WIFI_CAFE_DEBUG
#include <string.h>
#endif

#include "OrderManager.h"
#include "TelegramBot.h"
#include "WiFiBeacon.h"
#include "config.h"

namespace {

#ifdef WIFI_CAFE_DEBUG
constexpr uint32_t kSerialBaud = 115200;
#endif
constexpr unsigned long kLedBlinkIntervalMs = 200;
constexpr unsigned long kWifiRetryIntervalMs = 10000;

unsigned long lastBlinkTime = 0;
unsigned long lastWifiRetry = 0;
bool ledState = LOW;
bool wasConnected = false;
bool startupSent = false;

}

void setup() {
#ifdef WIFI_CAFE_DEBUG
    Serial.begin(kSerialBaud);
#endif
    pinMode(LED_BUILTIN, OUTPUT);
    digitalWrite(LED_BUILTIN, LOW);

#ifdef WIFI_CAFE_DEBUG
    if (strcmp(WIFI_SSID, "YOUR_WIFI_SSID") == 0) {
        Serial.println("[WARN] src/config.h still has placeholder WIFI_SSID! Fill in your credentials.");
    }
#endif

    WiFi.mode(WIFI_AP_STA);
    WiFi.begin(WIFI_SSID, WIFI_PASS);

#ifdef WIFI_CAFE_DEBUG
    size_t restored = orderManager.loadFromStorage();
    Serial.printf("[NVS] Restored %u saved entries\n", static_cast<unsigned>(restored));
#else
    orderManager.loadFromStorage();
#endif

    setupTelegramBot();
    setupWiFiBeacons();
}

void loop() {
    if (WiFi.status() != WL_CONNECTED) {
        if (millis() - lastBlinkTime >= kLedBlinkIntervalMs) {
            lastBlinkTime = millis();
            ledState = !ledState;
            digitalWrite(LED_BUILTIN, ledState);
        }

        wasConnected = false;

        if (millis() - lastWifiRetry >= kWifiRetryIntervalMs) {
            lastWifiRetry = millis();
            WiFi.reconnect();
        }
        return;
    }

    if (!wasConnected) {
        digitalWrite(LED_BUILTIN, LOW);
        wasConnected = true;
        lastWifiRetry = millis();
        syncWiFiBeaconRadio();
#ifdef WIFI_CAFE_DEBUG
        Serial.printf("[WiFi] Connected! IP=%s ch=%d\n", WiFi.localIP().toString().c_str(), WiFi.channel());
#endif
        if (!startupSent) {
            startupSent = true;
            sendStartupNotification();
        }
    }

    tickTelegramBot();
}
