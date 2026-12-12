#pragma once

#include <Arduino.h>

namespace webota {

class WebOtaServer {
public:
    static constexpr uint32_t TIMEOUT_MS = 300000UL;  // 5 minutes auto-exit

    // Set a one-shot NVS flag and reboot cleanly so Wi-Fi starts without 802.15.4/Zigbee initialized.
    static void requestAndReboot();

    // Check & consume the one-shot NVS flag at the very start of setup() (before Zigbee init).
    static bool consumeBootFlag();

    // Run Wi-Fi Web OTA server on a clean 2.4 GHz radio, then reboot back to pure Zigbee.
    void runBlocking();

    // Save optional home Wi-Fi credentials in NVS (used next time Web OTA starts)
    static void saveWifiCredentials(const String& ssid, const String& pass);
    static void clearWifiCredentials();
};

}  // namespace webota
