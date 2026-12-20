#include "OrderManager.h"

#include <Preferences.h>
#include <esp_system.h>
#include <string.h>

OrderManager orderManager;

namespace {

constexpr const char* kNvsNamespace = "wifica";
constexpr const char* kNvsKeyState = "state";
constexpr uint32_t kNvsMagic = 0x57464331;
constexpr uint16_t kNvsSchemaVer = 2;
constexpr uint8_t kMaxProgress = 100;

struct PersistedState {
    uint32_t magic;
    uint16_t schemaVer;
    uint16_t count;
    int globalOrderIdCounter;
    Order entries[OrderManager::MAX_ORDERS];
};

PersistedState persistedWorkBuf;

void persistStateToNvs(const PersistedState& state) {
    Preferences prefs;
    if (prefs.begin(kNvsNamespace, false)) {
        prefs.putBytes(kNvsKeyState, &state, sizeof(state));
        prefs.end();
    }
}

void packPersistedState(
    const Order* entries,
    size_t count,
    int globalOrderIdCounter,
    PersistedState& outState
) {
    memset(&outState, 0, sizeof(outState));
    outState.magic = kNvsMagic;
    outState.schemaVer = kNvsSchemaVer;
    outState.count = static_cast<uint16_t>(count);
    outState.globalOrderIdCounter = globalOrderIdCounter;
    if (count > 0) {
        memcpy(outState.entries, entries, count * sizeof(Order));
    }
}

void copyTrimmedBounded(const char* src, char* dst, size_t maxBytes) {
    if (src == nullptr) {
        dst[0] = '\0';
        return;
    }

    while (*src == ' ' || *src == '\t' || *src == '\r' || *src == '\n') {
        ++src;
    }

    size_t len = strnlen(src, maxBytes);
    while (len > 0) {
        char c = src[len - 1];
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
            --len;
        } else {
            break;
        }
    }

    memcpy(dst, src, len);
    dst[len] = '\0';
}

void generateLocalUnicastMac(uint8_t mac[6]) {
    uint32_t r0 = esp_random();
    uint32_t r1 = esp_random();
    mac[0] = (static_cast<uint8_t>(r0 & 0xFF) & 0xFC) | 0x02;
    mac[1] = static_cast<uint8_t>((r0 >> 8) & 0xFF);
    mac[2] = static_cast<uint8_t>((r0 >> 16) & 0xFF);
    mac[3] = static_cast<uint8_t>((r0 >> 24) & 0xFF);
    mac[4] = static_cast<uint8_t>(r1 & 0xFF);
    mac[5] = static_cast<uint8_t>((r1 >> 8) & 0xFF);
}

}

void OrderManager::ensureMutex() {
    if (mutex == nullptr) {
        mutex = xSemaphoreCreateMutex();
    }
}

void OrderManager::removeAtLocked(size_t index) {
    for (size_t j = index + 1; j < count; ++j) {
        entries[j - 1] = entries[j];
    }
    --count;
    ++version;
    packPersistedState(entries, count, globalOrderIdCounter, persistedWorkBuf);
}

size_t OrderManager::loadFromStorage() {
    ensureMutex();

    memset(&persistedWorkBuf, 0, sizeof(persistedWorkBuf));

    Preferences prefs;
    if (!prefs.begin(kNvsNamespace, true)) {
        return 0;
    }

    size_t storedLen = prefs.getBytesLength(kNvsKeyState);
    if (storedLen != sizeof(PersistedState)) {
        prefs.end();
        return 0;
    }

    size_t readLen = prefs.getBytes(kNvsKeyState, &persistedWorkBuf, sizeof(persistedWorkBuf));
    prefs.end();

    if (readLen != sizeof(PersistedState) ||
        persistedWorkBuf.magic != kNvsMagic ||
        persistedWorkBuf.schemaVer != kNvsSchemaVer ||
        persistedWorkBuf.count > MAX_ORDERS) {
        return 0;
    }

    for (size_t i = 0; i < persistedWorkBuf.count; ++i) {
        persistedWorkBuf.entries[i].name[MAX_NAME_BYTES] = '\0';
        if (persistedWorkBuf.entries[i].progress > kMaxProgress) {
            persistedWorkBuf.entries[i].progress = kMaxProgress;
        }
    }

    size_t restored = 0;
    if (xSemaphoreTake(mutex, portMAX_DELAY) == pdTRUE) {
        count = persistedWorkBuf.count;
        globalOrderIdCounter = (persistedWorkBuf.globalOrderIdCounter > 0)
            ? persistedWorkBuf.globalOrderIdCounter
            : 1;
        if (count > 0) {
            memcpy(entries, persistedWorkBuf.entries, count * sizeof(Order));
        }
        ++version;
        restored = count;
        xSemaphoreGive(mutex);
    }
    return restored;
}

bool OrderManager::addOrder(const char* name, int32_t messageID, bool isAnnouncement, Order& outOrder) {
    ensureMutex();

    Order newOrder;
    copyTrimmedBounded(name, newOrder.name, MAX_NAME_BYTES);
    newOrder.progress = 0;
    newOrder.messageID = messageID;
    newOrder.isAnnouncement = isAnnouncement;
    generateLocalUnicastMac(newOrder.mac);

    bool added = false;
    if (xSemaphoreTake(mutex, portMAX_DELAY) == pdTRUE) {
        if (count < MAX_ORDERS) {
            newOrder.id = globalOrderIdCounter++;
            entries[count++] = newOrder;
            ++version;
            outOrder = newOrder;
            packPersistedState(entries, count, globalOrderIdCounter, persistedWorkBuf);
            added = true;
        }
        xSemaphoreGive(mutex);
    }

    if (added) {
        persistStateToNvs(persistedWorkBuf);
    }
    return added;
}

bool OrderManager::setOrderMessageID(int id, int32_t messageID) {
    ensureMutex();
    bool updated = false;

    if (xSemaphoreTake(mutex, portMAX_DELAY) == pdTRUE) {
        for (size_t i = 0; i < count; ++i) {
            if (entries[i].id == id) {
                entries[i].messageID = messageID;
                packPersistedState(entries, count, globalOrderIdCounter, persistedWorkBuf);
                updated = true;
                break;
            }
        }
        xSemaphoreGive(mutex);
    }

    if (updated) {
        persistStateToNvs(persistedWorkBuf);
    }
    return updated;
}

AdjustResult OrderManager::adjustProgressByMessageID(int32_t messageID, int delta, Order& outOrder) {
    ensureMutex();
    AdjustResult result = AdjustResult::NotFound;

    if (xSemaphoreTake(mutex, portMAX_DELAY) == pdTRUE) {
        for (size_t i = 0; i < count; ++i) {
            if (entries[i].messageID == messageID) {
                if (entries[i].isAnnouncement) {
                    result = AdjustResult::AtLimit;
                    break;
                }

                int next = static_cast<int>(entries[i].progress) + delta;
                if (next < 0) next = 0;
                if (next > kMaxProgress) next = kMaxProgress;

                if (next != static_cast<int>(entries[i].progress)) {
                    entries[i].progress = static_cast<uint8_t>(next);
                    ++version;
                    outOrder = entries[i];
                    packPersistedState(entries, count, globalOrderIdCounter, persistedWorkBuf);
                    result = AdjustResult::Updated;
                } else {
                    result = AdjustResult::AtLimit;
                }
                break;
            }
        }
        xSemaphoreGive(mutex);
    }

    if (result == AdjustResult::Updated) {
        persistStateToNvs(persistedWorkBuf);
    }
    return result;
}

bool OrderManager::removeOrder(int32_t messageID) {
    ensureMutex();
    bool removed = false;

    if (xSemaphoreTake(mutex, portMAX_DELAY) == pdTRUE) {
        for (size_t i = 0; i < count; ++i) {
            if (entries[i].messageID == messageID) {
                removeAtLocked(i);
                removed = true;
                break;
            }
        }
        xSemaphoreGive(mutex);
    }

    if (removed) {
        persistStateToNvs(persistedWorkBuf);
    }
    return removed;
}

bool OrderManager::removeOrderById(int id, int32_t* outMessageID) {
    ensureMutex();
    bool removed = false;
    int32_t msgId = 0;

    if (xSemaphoreTake(mutex, portMAX_DELAY) == pdTRUE) {
        for (size_t i = 0; i < count; ++i) {
            if (entries[i].id == id) {
                msgId = entries[i].messageID;
                removeAtLocked(i);
                removed = true;
                break;
            }
        }
        xSemaphoreGive(mutex);
    }

    if (outMessageID != nullptr) {
        *outMessageID = msgId;
    }
    if (removed) {
        persistStateToNvs(persistedWorkBuf);
    }
    return removed;
}

size_t OrderManager::clearAll(int32_t* outMessageIDs, size_t maxOut) {
    ensureMutex();
    size_t cleared = 0;

    if (xSemaphoreTake(mutex, portMAX_DELAY) == pdTRUE) {
        cleared = count;
        if (outMessageIDs != nullptr) {
            size_t copied = 0;
            for (size_t i = 0; i < count && copied < maxOut; ++i) {
                if (entries[i].messageID != 0) {
                    outMessageIDs[copied++] = entries[i].messageID;
                }
            }
            for (size_t i = copied; i < maxOut; ++i) {
                outMessageIDs[i] = 0;
            }
        }

        if (count > 0) {
            count = 0;
            ++version;
            packPersistedState(entries, count, globalOrderIdCounter, persistedWorkBuf);
        }
        xSemaphoreGive(mutex);
    }

    if (cleared > 0) {
        persistStateToNvs(persistedWorkBuf);
    }
    return cleared;
}

size_t OrderManager::getCount() {
    ensureMutex();
    size_t current = 0;
    if (xSemaphoreTake(mutex, portMAX_DELAY) == pdTRUE) {
        current = count;
        xSemaphoreGive(mutex);
    }
    return current;
}

size_t OrderManager::copySnapshot(Order* dst, size_t maxDst, uint32_t* outVersion) {
    ensureMutex();
    size_t copied = 0;
    if (xSemaphoreTake(mutex, portMAX_DELAY) == pdTRUE) {
        copied = (count < maxDst) ? count : maxDst;
        if (dst != nullptr && copied > 0) {
            memcpy(dst, entries, copied * sizeof(Order));
        }
        if (outVersion != nullptr) {
            *outVersion = version;
        }
        xSemaphoreGive(mutex);
    }
    return copied;
}
