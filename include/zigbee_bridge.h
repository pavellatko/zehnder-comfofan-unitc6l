#pragma once

#include <Arduino.h>
#include "zehnder_rf.h"

namespace zb {

class ZigbeeBridge {
public:
    bool begin();

    bool isConnected() const;
    void factoryReset();

    // Poll pending commands issued asynchronously from Zigbee stack callbacks.
    // Call from main loop() so SPI / SX1262 is only accessed from one task.
    bool takePendingSpeed(zehnder::FanSpeed& out_speed);
    bool takePendingBoost(bool& out_enable);
    bool takePendingPercent(uint8_t& out_percent);

    // Report local/RF state changes back to Zigbee coordinator
    void reportFanSpeed(zehnder::FanSpeed speed);
    void reportBoostState(bool active);
    void reportActualPercent(uint8_t percent, bool sync_output = true);

    static void onFanModeChange(int mode);
    static void onBoostChange(bool active);
    static void onPercentChange(float value);

private:
    static volatile bool has_pending_speed_;
    static volatile uint8_t pending_speed_;
    static volatile bool has_pending_boost_;
    static volatile bool pending_boost_;
    static volatile bool has_pending_percent_;
    static volatile uint8_t pending_percent_;
};

}  // namespace zb
