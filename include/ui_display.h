#pragma once

#include <Arduino.h>
#include "zehnder_rf.h"

namespace ui {

struct State {
    bool zb_connected      = false;
    bool ota_running       = false;
    bool rf_ok             = false;
    bool rf_paired         = false;
    bool rf_pairing        = false;
    uint8_t pair_sec_left  = 0;
    zehnder::FanSpeed speed = zehnder::SPEED_AUTO;
    bool has_status        = false;
    uint8_t voltage_pct    = 0;
    bool boost_active      = false;
    uint8_t boost_min_left = 0;
    uint32_t rx_count      = 0;
    float last_rssi        = 0.0f;
    uint32_t last_rf_ms    = 0;
    const char* hold_msg   = nullptr;  // Temporary overlay while button is held
};

class UiDisplay {
public:
    static constexpr uint32_t SLEEP_TIMEOUT_MS = 120000UL;  // 2 minutes

    void begin();
    void render(const State& s, bool force = false);
    void updateLed(const State& s);
    void notifyBeep(uint16_t freq_hz = 2000, uint32_t dur_ms = 40);

    void wake();
    bool isSleeping() const { return sleeping_; }

private:
    uint32_t last_draw_ms_     = 0;
    uint32_t last_led_ms_      = 0;
    uint32_t last_activity_ms_ = 0;
    bool blink_phase_          = false;
    bool sleeping_             = false;
};

}  // namespace ui
