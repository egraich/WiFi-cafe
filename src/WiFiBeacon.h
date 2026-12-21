#pragma once
#include <stdint.h>

#ifdef WIFI_CAFE_DEBUG
struct BeaconDebugStats {
    uint32_t txOk = 0;
    uint32_t txNoMem = 0;
    uint32_t txOtherErr = 0;
    int32_t lastErr = 0;
    uint32_t lastCycleMs = 0;
    uint32_t lastPacingMs = 0;
    uint16_t lastFrameLen = 0;
    uint8_t activeSlots = 0;
    uint32_t taskStackFreeBytes = 0;
    uint8_t lastFrame[96] = {};
};
#endif

void setupWiFiBeacons();
void syncWiFiBeaconRadio();
#ifdef WIFI_CAFE_DEBUG
void pauseWiFiBeacons();
BeaconDebugStats getBeaconDebugStats();
#endif
