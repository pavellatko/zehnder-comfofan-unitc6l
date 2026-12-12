#pragma once

#include <Arduino.h>

namespace webota {

class WebOtaServer {
public:
    static constexpr uint32_t TIMEOUT_MS = 300000UL;  // 5 minutes auto-exit

    // Start on-demand Wi-Fi Web OTA mode (stops Zigbee radio, starts STA or SoftAP).
    // Blocks until firmware is flashed, user cancels with button, or timeout expires,
    // then reboots cleanly back into pure Zigbee mode.
    void runBlocking();

    // Save optional home Wi-Fi credentials in NVS (used next time Web OTA starts)
    static void saveWifiCredentials(const String& ssid, const String& pass);
    static void clearWifiCredentials();
};

}  // namespace webota
