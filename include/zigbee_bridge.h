#pragma once

#include <Arduino.h>
#include "zehnder_rf.h"

// Zigbee OTA identifiers (bump OTA_UPGRADE_RUNNING_FILE_VERSION for each new OTA build)
#define OTA_UPGRADE_MANUFACTURER            0x1001
#define OTA_UPGRADE_IMAGE_TYPE              0x1042
#define OTA_UPGRADE_RUNNING_FILE_VERSION    0x01000201
#define OTA_UPGRADE_DOWNLOADED_FILE_VERSION 0xFFFFFFFF
#define OTA_UPGRADE_HW_VERSION              0x0100

namespace zb {

class ZigbeeBridge {
public:
    bool begin();
    void loop();

    bool isConnected() const;
    bool isOtaRunning() const { return ota_running_; }
    void requestOtaCheck();
    void factoryReset();

    // Poll pending commands issued asynchronously from Zigbee stack callbacks.
    // Call from main loop() so SPI / SX1262 is only accessed from one task.
    bool takePendingSpeed(zehnder::FanSpeed& out_speed);
    bool takePendingBoost(bool& out_enable);
    bool takePendingPercent(uint8_t& out_percent);
    bool takePendingWebOta();

    // Report local/RF state changes back to Zigbee coordinator
    void reportFanSpeed(zehnder::FanSpeed speed);
    void reportBoostState(bool active);
    void reportActualPercent(uint8_t percent, bool sync_output = true);

    static void onFanModeChange(int mode);
    static void onBoostChange(bool active);
    static void onPercentChange(float value);
    static void onWebOtaChange(bool active);
    static void onOtaState(bool active);
    static void onOtaComplete(bool success);

private:
    bool ota_requested_ = false;
    static volatile bool ota_running_;
    static volatile bool has_pending_speed_;
    static volatile uint8_t pending_speed_;
    static volatile bool has_pending_boost_;
    static volatile bool pending_boost_;
    static volatile bool has_pending_percent_;
    static volatile uint8_t pending_percent_;
    static volatile bool has_pending_web_ota_;
};

}  // namespace zb
