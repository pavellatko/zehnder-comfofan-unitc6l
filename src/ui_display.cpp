#include "ui_display.h"
#include <M5Unified.h>

namespace ui {

static constexpr int C6L_PIN_RGB_LED = 2;

void UiDisplay::begin() {
    M5.Speaker.setVolume(128);
    rgbLedWrite(C6L_PIN_RGB_LED, 0, 0, 12);
    last_activity_ms_ = millis();
    sleeping_ = false;
}

void UiDisplay::wake() {
    last_activity_ms_ = millis();
    if (sleeping_) {
        M5.Display.wakeup();
        sleeping_ = false;
        last_draw_ms_ = 0;  // Force immediate redraw on next render()
    }
}

void UiDisplay::notifyBeep(uint16_t freq_hz, uint32_t dur_ms) {
    M5.Speaker.tone(freq_hz, dur_ms);
}

static uint8_t speedToBars(zehnder::FanSpeed s, bool boost) {
    if (boost) return 4;
    switch (s) {
        case zehnder::SPEED_AUTO:   return 1;
        case zehnder::SPEED_LOW:    return 1;
        case zehnder::SPEED_MEDIUM: return 2;
        case zehnder::SPEED_HIGH:   return 3;
        case zehnder::SPEED_MAX:    return 4;
        default:                    return 0;
    }
}

void UiDisplay::render(const State& s, bool force) {
    uint32_t now = millis();

    // Keep screen awake during pairing, OTA, or active button-hold overlays
    if (s.rf_pairing || s.ota_running || s.hold_msg != nullptr) {
        wake();
    } else if (!sleeping_ && (now - last_activity_ms_ >= SLEEP_TIMEOUT_MS)) {
        M5.Display.fillScreen(BLACK);
        M5.Display.sleep();
        sleeping_ = true;
        return;
    }

    if (sleeping_) {
        return;
    }

    if (!force && (now - last_draw_ms_ < 250)) {
        return;
    }
    last_draw_ms_ = now;
    blink_phase_ = ((now / 500) % 2) == 0;

    auto& d = M5.Display;
    d.startWrite();
    d.fillScreen(BLACK);
    d.setTextWrap(false);

    // --- Top status bar (y = 0..10) ---
    d.setTextSize(1);
    if (s.zb_connected) {
        d.fillRect(0, 0, 15, 9, WHITE);
        d.setTextColor(BLACK, WHITE);
        d.setCursor(2, 1);
        d.print("ZB");
    } else {
        d.setTextColor(WHITE, BLACK);
        d.setCursor(1, 1);
        d.print(blink_phase_ ? "ZB?" : "ZB ");
    }

    // RF badge on right
    if (!s.rf_ok) {
        d.setTextColor(WHITE, BLACK);
        d.setCursor(38, 1);
        d.print("ERR");
    } else if (s.rf_pairing) {
        d.fillRect(46, 0, 18, 9, WHITE);
        d.setTextColor(BLACK, WHITE);
        d.setCursor(48, 1);
        d.print("PR");
    } else if (s.rf_paired) {
        d.fillRect(46, 0, 18, 9, WHITE);
        d.setTextColor(BLACK, WHITE);
        d.setCursor(48, 1);
        d.print("RF");
    } else {
        d.setTextColor(WHITE, BLACK);
        d.setCursor(48, 1);
        d.print("--");
    }

    // Brief activity dot between ZB and RF when packet sent/received
    if (s.last_rf_ms > 0 && (now - s.last_rf_ms < 800)) {
        d.fillCircle(32, 4, 2, WHITE);
    }

    d.drawFastHLine(0, 10, 64, WHITE);

    // --- Hold or OTA overlay ---
    if (s.hold_msg != nullptr) {
        d.setTextColor(WHITE, BLACK);
        d.setTextSize(1);
        d.setCursor(2, 22);
        d.print(s.hold_msg);
        d.endWrite();
        return;
    }
    if (s.ota_running) {
        d.setTextColor(WHITE, BLACK);
        d.setTextSize(2);
        d.setCursor(10, 16);
        d.print("OTA");
        d.setTextSize(1);
        d.setCursor(4, 36);
        d.print("Updating..");
        d.endWrite();
        return;
    }

    // --- Center area (y = 13..36) ---
    d.setTextColor(WHITE, BLACK);
    if (!s.rf_ok) {
        d.setTextSize(1);
        d.setCursor(4, 18);
        d.print("SX1262 ERR");
    } else if (s.rf_pairing) {
        d.setTextSize(1);
        d.setCursor(6, 15);
        d.print("PAIRING");
        d.setCursor(14, 26);
        d.printf("%2us left", s.pair_sec_left);
    } else if (!s.rf_paired) {
        d.setTextSize(1);
        d.setCursor(6, 16);
        d.print("NO FAN");
        d.setCursor(2, 27);
        d.print("Hold 2s");
    } else {
        // Big mode text
        d.setTextSize(2);
        const char* label = s.boost_active ? "BST" : zehnder::ZehnderRF::speedName(s.speed);
        int16_t x = (strlen(label) <= 3) ? 14 : 8;
        d.setCursor(x, 13);
        d.print(label);

        // 4-segment speed bar (y = 31..35)
        uint8_t bars = speedToBars(s.speed, s.boost_active);
        for (uint8_t i = 0; i < 4; ++i) {
            int16_t bx = 4 + i * 15;
            if (i < bars) {
                d.fillRect(bx, 31, 12, 5, WHITE);
            } else {
                d.drawRect(bx, 31, 12, 5, WHITE);
            }
        }
    }

    // --- Bottom info line (y = 39..47) ---
    d.setTextSize(1);
    d.setTextColor(WHITE, BLACK);
    d.setCursor(0, 39);
    if (s.rf_pairing) {
        d.print("Reboot Fan");
    } else if (s.boost_active) {
        d.printf("Bst%2um %2u%%", s.boost_min_left, s.voltage_pct);
    } else if (s.rf_paired) {
        if (s.has_status) {
            d.printf("Fan: %3u%%", s.voltage_pct);
        } else {
            d.print("1xSpd 2xB");
        }
    } else {
        d.print("to Pair RF");
    }

    d.endWrite();
}

void UiDisplay::updateLed(const State& s) {
    uint32_t now = millis();
    if (now - last_led_ms_ < 150) {
        return;
    }
    last_led_ms_ = now;
    bool blink = ((now / 350) % 2) == 0;

    if (!s.rf_ok) {
        rgbLedWrite(C6L_PIN_RGB_LED, blink ? 30 : 0, 0, 0);
        return;
    }
    if (s.rf_pairing) {
        rgbLedWrite(C6L_PIN_RGB_LED, blink ? 22 : 2, 0, blink ? 28 : 4);
        return;
    }
    if (!s.zb_connected && !s.rf_paired) {
        rgbLedWrite(C6L_PIN_RGB_LED, 0, 0, blink ? 20 : 2);
        return;
    }
    if (s.boost_active) {
        rgbLedWrite(C6L_PIN_RGB_LED, 28, 6, 0);
        return;
    }

    switch (s.speed) {
        case zehnder::SPEED_AUTO:   rgbLedWrite(C6L_PIN_RGB_LED, 0, 14, 20); break;
        case zehnder::SPEED_LOW:    rgbLedWrite(C6L_PIN_RGB_LED, 0, 20, 4);  break;
        case zehnder::SPEED_MEDIUM: rgbLedWrite(C6L_PIN_RGB_LED, 22, 16, 0); break;
        case zehnder::SPEED_HIGH:   rgbLedWrite(C6L_PIN_RGB_LED, 26, 5, 0);  break;
        case zehnder::SPEED_MAX:    rgbLedWrite(C6L_PIN_RGB_LED, 32, 0, 0);  break;
        default:                    rgbLedWrite(C6L_PIN_RGB_LED, 4, 4, 4);   break;
    }
}

}  // namespace ui
