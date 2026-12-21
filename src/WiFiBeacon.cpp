#include "WiFiBeacon.h"

#include <Arduino.h>
#include <WiFi.h>
#include <esp_system.h>
#include <esp_timer.h>
#include <esp_wifi.h>
#include <freertos/FreeRTOS.h>
#ifdef WIFI_CAFE_DEBUG
#include <freertos/semphr.h>
#endif
#include <stdio.h>
#include <string.h>

#include "OrderManager.h"

namespace {

constexpr size_t kMaxSsidLen = 32;
constexpr size_t kMaxBeaconFrameLen = 96;
constexpr size_t kFixedHeaderLen = 36;
constexpr uint16_t kBeaconIntervalTu = 100;
constexpr uint16_t kCapEssOpen = 0x0001;
constexpr uint8_t kMaxTxAttempts = 3;
constexpr uint32_t kNoMemBackoffMs = 4;
constexpr uint32_t kBeaconCycleTargetMs = 20;
constexpr uint32_t kIdleDelayMs = 50;
#ifdef WIFI_CAFE_DEBUG
constexpr uint32_t kPausedDelayMs = 100;
#endif
constexpr int8_t kMaxTxPowerQuarterDbm = 82;
constexpr uint16_t kHiddenApBeaconIntervalMs = 1000;
constexpr uint32_t kBeaconTaskStackBytes = 4096;
constexpr UBaseType_t kBeaconTaskPriority = 2;
constexpr BaseType_t kBeaconTaskCore = 0;

constexpr uint8_t kBroadcastAddress[6] = {
    0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF
};

constexpr uint8_t kRates24Ghz[] = {
    0x01, 0x08,
    0x82, 0x84, 0x8B, 0x96, 0x0C, 0x12, 0x18, 0x24
};

constexpr uint8_t kExtendedRates24Ghz[] = {
    0x32, 0x04,
    0x30, 0x48, 0x60, 0x6C
};

struct CachedSlot {
    int id = 0;
    uint8_t mac[6] = {};
    char ssid[kMaxSsidLen + 1] = {};
    uint8_t ssidLen = 0;
    uint16_t seqNum = 0;
};

TaskHandle_t beaconTaskHandle = nullptr;
#ifdef WIFI_CAFE_DEBUG
SemaphoreHandle_t statsMutex = nullptr;
BeaconDebugStats debugStats;
volatile bool beaconPaused = false;
#endif

uint8_t txFrame[kMaxBeaconFrameLen];
Order beaconSnapshot[OrderManager::MAX_ORDERS];
CachedSlot cachedSlots[OrderManager::MAX_ORDERS];
CachedSlot nextCachedSlots[OrderManager::MAX_ORDERS];

#ifdef WIFI_CAFE_DEBUG
void ensureStatsMutex() {
    if (statsMutex == nullptr) {
        statsMutex = xSemaphoreCreateMutex();
    }
}
#endif

void writeLE16(uint8_t* dst, uint16_t val) {
    dst[0] = static_cast<uint8_t>(val & 0xFF);
    dst[1] = static_cast<uint8_t>(val >> 8);
}

void writeLE64(uint8_t* dst, uint64_t val) {
    for (size_t i = 0; i < 8; ++i) {
        dst[i] = static_cast<uint8_t>((val >> (i * 8)) & 0xFF);
    }
}

bool appendBytes(uint8_t* frame, size_t capacity, size_t& offset, const uint8_t* data, size_t len) {
    if (offset + len > capacity) return false;
    memcpy(frame + offset, data, len);
    offset += len;
    return true;
}

size_t truncateUtf8Bytes(const char* src, size_t maxBytes, char* dst) {
    size_t len = strnlen(src, maxBytes + 1);
    if (len > maxBytes) {
        size_t cut = maxBytes;
        while (cut > 0 && (static_cast<uint8_t>(src[cut]) & 0xC0) == 0x80) {
            --cut;
        }
        len = cut;
    }
    memcpy(dst, src, len);
    dst[len] = '\0';
    return len;
}

size_t buildBeaconFrame(
    uint8_t* frame,
    size_t capacity,
    const uint8_t bssid[6],
    const char* ssid,
    uint8_t ssidLen,
    uint8_t channel,
    uint16_t seqNum,
    uint64_t timestampUs
) {
    if (capacity < kFixedHeaderLen || ssidLen > kMaxSsidLen || channel == 0) {
        return 0;
    }

    memset(frame, 0, capacity);
    frame[0] = 0x80;
    memcpy(frame + 4, kBroadcastAddress, 6);
    memcpy(frame + 10, bssid, 6);
    memcpy(frame + 16, bssid, 6);
    writeLE16(frame + 22, static_cast<uint16_t>((seqNum & 0x0FFF) << 4));
    writeLE64(frame + 24, timestampUs);
    writeLE16(frame + 32, kBeaconIntervalTu);
    writeLE16(frame + 34, kCapEssOpen);

    size_t offset = kFixedHeaderLen;
    const uint8_t ssidHeader[2] = {0x00, ssidLen};
    const uint8_t dsParam[3] = {0x03, 0x01, channel};

    if (!appendBytes(frame, capacity, offset, ssidHeader, sizeof(ssidHeader)) ||
        !appendBytes(frame, capacity, offset, reinterpret_cast<const uint8_t*>(ssid), ssidLen) ||
        !appendBytes(frame, capacity, offset, kRates24Ghz, sizeof(kRates24Ghz)) ||
        !appendBytes(frame, capacity, offset, dsParam, sizeof(dsParam)) ||
        !appendBytes(frame, capacity, offset, kExtendedRates24Ghz, sizeof(kExtendedRates24Ghz))) {
        return 0;
    }

    return offset;
}

uint16_t findOrInitSeq(const CachedSlot* prevSlots, size_t prevCount, int id) {
    for (size_t i = 0; i < prevCount; ++i) {
        if (prevSlots[i].id == id) {
            return prevSlots[i].seqNum;
        }
    }
    return static_cast<uint16_t>(esp_random() & 0x0FFF);
}

size_t rebuildSlotsCache(
    const Order* snapshot,
    size_t snapCount,
    const CachedSlot* prevSlots,
    size_t prevCount,
    CachedSlot* outSlots
) {
    for (size_t i = 0; i < snapCount; ++i) {
        const Order& order = snapshot[i];
        CachedSlot& slot = outSlots[i];
        slot.id = order.id;
        memcpy(slot.mac, order.mac, 6);
        slot.seqNum = findOrInitSeq(prevSlots, prevCount, order.id);

        if (order.isAnnouncement) {
            slot.ssidLen = static_cast<uint8_t>(truncateUtf8Bytes(order.name, kMaxSsidLen, slot.ssid));
        } else {
            char suffix[8];
            int suffixLenInt = snprintf(suffix, sizeof(suffix), ": %u%%", static_cast<unsigned>(order.progress));
            size_t suffixLen = (suffixLenInt > 0) ? static_cast<size_t>(suffixLenInt) : 0;
            size_t maxNameBytes = (kMaxSsidLen > suffixLen) ? (kMaxSsidLen - suffixLen) : 0;
            size_t nameLen = truncateUtf8Bytes(order.name, maxNameBytes, slot.ssid);
            memcpy(slot.ssid + nameLen, suffix, suffixLen);
            slot.ssid[nameLen + suffixLen] = '\0';
            slot.ssidLen = static_cast<uint8_t>(nameLen + suffixLen);
        }
    }
    return snapCount;
}

uint32_t getAdaptivePacingMs(size_t slotCount) {
    if (slotCount <= 10) return 3;
    if (slotCount <= 25) return 2;
    return 1;
}

void beaconTask(void*) {
    size_t slotCount = 0;
    uint32_t cachedVersion = 0;

    for (;;) {
#ifdef WIFI_CAFE_DEBUG
        if (beaconPaused) {
            vTaskDelay(pdMS_TO_TICKS(kPausedDelayMs));
            continue;
        }
#endif

        const uint32_t cycleStart = millis();

        if (orderManager.getVersion() != cachedVersion) {
            uint32_t newVersion = 0;
            size_t snapCount = orderManager.copySnapshot(beaconSnapshot, OrderManager::MAX_ORDERS, &newVersion);
            size_t newSlotCount = rebuildSlotsCache(beaconSnapshot, snapCount, cachedSlots, slotCount, nextCachedSlots);
            if (newSlotCount > 0) {
                memcpy(cachedSlots, nextCachedSlots, newSlotCount * sizeof(CachedSlot));
            }
            slotCount = newSlotCount;
            cachedVersion = newVersion;
        }

        if (slotCount == 0) {
#ifdef WIFI_CAFE_DEBUG
            if (statsMutex != nullptr && xSemaphoreTake(statsMutex, 0) == pdTRUE) {
                debugStats.activeSlots = 0;
                xSemaphoreGive(statsMutex);
            }
#endif
            vTaskDelay(pdMS_TO_TICKS(kIdleDelayMs));
            continue;
        }

        uint8_t primaryChan = 1;
        wifi_second_chan_t secondChan = WIFI_SECOND_CHAN_NONE;
        esp_wifi_get_channel(&primaryChan, &secondChan);
        if (primaryChan == 0) primaryChan = 1;

        const uint32_t pacingMs = getAdaptivePacingMs(slotCount);

        for (size_t i = 0; i < slotCount; ++i) {
#ifdef WIFI_CAFE_DEBUG
            if (beaconPaused) break;
#endif

            CachedSlot& slot = cachedSlots[i];
            const uint64_t timestampUs = static_cast<uint64_t>(esp_timer_get_time());
            const size_t frameLen = buildBeaconFrame(
                txFrame,
                sizeof(txFrame),
                slot.mac,
                slot.ssid,
                slot.ssidLen,
                primaryChan,
                slot.seqNum,
                timestampUs
            );
            if (frameLen == 0) continue;

            esp_err_t result = ESP_ERR_NO_MEM;
#ifdef WIFI_CAFE_DEBUG
            uint32_t localNoMem = 0;
#endif
            for (uint8_t attempt = 0; attempt < kMaxTxAttempts; ++attempt) {
                result = esp_wifi_80211_tx(WIFI_IF_AP, txFrame, frameLen, false);
                if (result == ESP_ERR_NO_MEM) {
#ifdef WIFI_CAFE_DEBUG
                    ++localNoMem;
#endif
                    vTaskDelay(pdMS_TO_TICKS(kNoMemBackoffMs));
                } else {
                    vTaskDelay(pdMS_TO_TICKS(pacingMs));
                    break;
                }
            }

#ifdef WIFI_CAFE_DEBUG
            if (statsMutex != nullptr && xSemaphoreTake(statsMutex, 0) == pdTRUE) {
                debugStats.txNoMem += localNoMem;
                if (result == ESP_OK) {
                    ++debugStats.txOk;
                } else if (result != ESP_ERR_NO_MEM) {
                    ++debugStats.txOtherErr;
                }
                debugStats.lastErr = static_cast<int32_t>(result);
                if (i == 0) {
                    debugStats.lastFrameLen = static_cast<uint16_t>(frameLen);
                    memcpy(debugStats.lastFrame, txFrame, frameLen);
                }
                xSemaphoreGive(statsMutex);
            }
#endif

            if (result == ESP_OK) {
                slot.seqNum = static_cast<uint16_t>((slot.seqNum + 1) & 0x0FFF);
            }
        }

        const uint32_t elapsed = millis() - cycleStart;
#ifdef WIFI_CAFE_DEBUG
        if (statsMutex != nullptr && xSemaphoreTake(statsMutex, 0) == pdTRUE) {
            debugStats.lastCycleMs = elapsed;
            debugStats.lastPacingMs = pacingMs;
            debugStats.activeSlots = static_cast<uint8_t>(slotCount);
            xSemaphoreGive(statsMutex);
        }
#endif

        if (elapsed < kBeaconCycleTargetMs) {
            vTaskDelay(pdMS_TO_TICKS(kBeaconCycleTargetMs - elapsed));
        }
    }
}

}

void syncWiFiBeaconRadio() {
    esp_wifi_set_ps(WIFI_PS_NONE);
    esp_wifi_set_max_tx_power(kMaxTxPowerQuarterDbm);

    wifi_config_t apCfg = {};
    if (esp_wifi_get_config(WIFI_IF_AP, &apCfg) == ESP_OK) {
        if (apCfg.ap.beacon_interval != kHiddenApBeaconIntervalMs || apCfg.ap.ssid_hidden != 1) {
            apCfg.ap.ssid_hidden = 1;
            apCfg.ap.beacon_interval = kHiddenApBeaconIntervalMs;
            esp_wifi_set_config(WIFI_IF_AP, &apCfg);
        }
    }
}

#ifdef WIFI_CAFE_DEBUG
void pauseWiFiBeacons() {
    beaconPaused = true;
}

BeaconDebugStats getBeaconDebugStats() {
    ensureStatsMutex();
    BeaconDebugStats copy;
    if (xSemaphoreTake(statsMutex, portMAX_DELAY) == pdTRUE) {
        copy = debugStats;
        xSemaphoreGive(statsMutex);
    }
    if (beaconTaskHandle != nullptr) {
        copy.taskStackFreeBytes = static_cast<uint32_t>(
            uxTaskGetStackHighWaterMark(beaconTaskHandle) * sizeof(StackType_t)
        );
    }
    return copy;
}
#endif

void setupWiFiBeacons() {
#ifdef WIFI_CAFE_DEBUG
    ensureStatsMutex();
#endif
    uint8_t currentChan = WiFi.channel();
    if (currentChan == 0) currentChan = 1;
    WiFi.softAP("HiddenCafe", "12345678", currentChan, 1);

    syncWiFiBeaconRadio();

    if (beaconTaskHandle == nullptr) {
        xTaskCreatePinnedToCore(
            beaconTask,
            "WiFiBeaconTask",
            kBeaconTaskStackBytes,
            nullptr,
            kBeaconTaskPriority,
            &beaconTaskHandle,
            kBeaconTaskCore
        );
    }
}
