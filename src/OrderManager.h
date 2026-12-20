#pragma once
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <stddef.h>
#include <stdint.h>

struct Order {
    int id = 0;
    char name[33] = {};
    uint8_t progress = 0;
    int32_t messageID = 0;
    uint8_t mac[6] = {};
    bool isAnnouncement = false;
};

enum class AdjustResult : uint8_t {
    Updated,
    AtLimit,
    NotFound
};

class OrderManager {
public:
    static constexpr size_t MAX_ORDERS = 40;
    static constexpr size_t MAX_NAME_BYTES = 32;

    size_t loadFromStorage();
    bool addOrder(const char* name, int32_t messageID, bool isAnnouncement, Order& outOrder);
    bool setOrderMessageID(int id, int32_t messageID);
    AdjustResult adjustProgressByMessageID(int32_t messageID, int delta, Order& outOrder);
    bool removeOrder(int32_t messageID);
    bool removeOrderById(int id, int32_t* outMessageID = nullptr);
    size_t clearAll(int32_t* outMessageIDs, size_t maxOut);
    size_t getCount();
    uint32_t getVersion() const { return version; }
    size_t copySnapshot(Order* dst, size_t maxDst, uint32_t* outVersion = nullptr);

private:
    Order entries[MAX_ORDERS];
    size_t count = 0;
    int globalOrderIdCounter = 1;
    volatile uint32_t version = 1;
    SemaphoreHandle_t mutex = nullptr;

    void ensureMutex();
    void removeAtLocked(size_t index);
};

extern OrderManager orderManager;
