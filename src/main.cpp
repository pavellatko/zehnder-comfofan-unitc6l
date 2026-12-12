#include <Arduino.h>
#include <SPI.h>
#include <M5Unified.h>
#include <RadioLib.h>
#include "zehnder_rf.h"
#include "zigbee_bridge.h"
#include "ui_display.h"
#include "web_ota.h"

// M5Stack Unit C6L shared SPI2 & peripheral pinout
static constexpr int PIN_SPI_SCK  = 20;
static constexpr int PIN_SPI_MOSI = 21;
static constexpr int PIN_SPI_MISO = 22;
static constexpr int PIN_OLED_CS  = 6;
static constexpr int PIN_SX_CS    = 23;
static constexpr int PIN_SX_DIO1  = 7;
static constexpr int PIN_SX_BUSY  = 19;

// PI4IOE5V6408 IO Expander pins on Unit C6L
static constexpr uint8_t IOE_SX_LNA_EN = 5;
static constexpr uint8_t IOE_SX_ANT_SW = 6;
static constexpr uint8_t IOE_SX_NRST   = 7;

static constexpr uint8_t  DEFAULT_BOOST_MIN = 15;
static constexpr uint32_t PAIR_TIMEOUT_MS   = 60000;

SX1262 radio = new Module(PIN_SX_CS, PIN_SX_DIO1, RADIOLIB_NC, PIN_SX_BUSY, SPI);
zehnder::ZehnderRF zrf(radio);
zb::ZigbeeBridge zigbeeBridge;
ui::UiDisplay displayUi;
webota::WebOtaServer webOta;

static bool radioOk = false;
static uint32_t lastRfActivityMs = 0;
static bool boostActive = false;
static uint32_t boostEndMs = 0;
static bool holdActionTriggered = false;
static String cliBuf;

// Debounce rapid slider drags from Apple Home / Home Assistant
static bool     zbPctDebouncing  = false;
static uint8_t  zbPctTarget      = 0;
static uint32_t zbPctLastEventMs = 0;
static uint32_t lastZbSliderTxMs = 0;
static constexpr uint32_t ZB_SLIDER_DEBOUNCE_MS = 250;
static constexpr uint32_t ZB_SLIDER_GUARD_MS    = 1500;

static ui::State buildUiState(const char* hold_msg = nullptr) {
    ui::State st{};
    st.zb_connected  = zigbeeBridge.isConnected();
    st.ota_running   = zigbeeBridge.isOtaRunning();
    st.rf_ok         = radioOk;
    st.rf_paired     = zrf.config().paired;
    st.rf_pairing    = zrf.isPairing();
    st.pair_sec_left = zrf.pairingSecondsLeft();
    st.speed         = zrf.lastSpeed();
    st.has_status    = zrf.hasStatusFeedback();
    st.voltage_pct   = zrf.actualVoltagePct();
    st.boost_active  = boostActive;
    if (boostActive) {
        int32_t rem_ms = static_cast<int32_t>(boostEndMs - millis());
        st.boost_min_left = (rem_ms > 0) ? static_cast<uint8_t>((rem_ms + 59999) / 60000) : 0;
    }
    st.rx_count   = zrf.rxPacketCount();
    st.last_rssi  = zrf.lastRssi();
    st.last_rf_ms = lastRfActivityMs;
    st.hold_msg   = hold_msg;
    return st;
}

static void triggerSpeed(zehnder::FanSpeed speed, bool report_to_zb = true) {
    displayUi.wake();
    if (boostActive) {
        boostActive = false;
        zigbeeBridge.reportBoostState(false);
    }
    if (zrf.setSpeed(speed)) {
        lastRfActivityMs = millis();
        if (report_to_zb) {
            zigbeeBridge.reportFanSpeed(speed);
        }
    }
    displayUi.render(buildUiState(), true);
}

static void triggerBoost(uint8_t minutes, bool report_to_zb = true) {
    displayUi.wake();
    if (zrf.setTimer(zehnder::SPEED_HIGH, minutes)) {
        lastRfActivityMs = millis();
        boostActive = true;
        boostEndMs = millis() + static_cast<uint32_t>(minutes) * 60000UL;
        if (report_to_zb) {
            zigbeeBridge.reportBoostState(true);
            zigbeeBridge.reportFanSpeed(zehnder::SPEED_HIGH);
        }
    }
    displayUi.render(buildUiState(), true);
}

static void triggerVoltage(uint8_t percent, bool report_to_zb = true) {
    displayUi.wake();
    if (boostActive) {
        boostActive = false;
        zigbeeBridge.reportBoostState(false);
    }
    if (zrf.setVoltage(percent)) {
        lastRfActivityMs = millis();
        if (report_to_zb) {
            zigbeeBridge.reportFanSpeed(zehnder::ZehnderRF::voltagePctToSpeed(percent));
            zigbeeBridge.reportActualPercent(percent, true);
        }
    }
    displayUi.render(buildUiState(), true);
}

static void startRfPairing() {
    zrf.startPairing(PAIR_TIMEOUT_MS);
    displayUi.notifyBeep(1800, 40);
    displayUi.render(buildUiState(), true);
}

static void onZehnderFrame(const zehnder::Frame& frame, float rssi) {
    (void)rssi;
    lastRfActivityMs = millis();
    if (frame.command == zehnder::CMD_NETWORK_JOIN_OPEN ||
        frame.command == zehnder::CMD_NETWORK_JOIN_REQUEST) {
        displayUi.notifyBeep(2400, 80);
    }
    if (frame.command == zehnder::CMD_ACK ||
        frame.command == zehnder::CMD_SET_SPEED ||
        frame.command == zehnder::CMD_SET_TIMER ||
        frame.command == zehnder::CMD_SET_VOLTAGE) {
        zigbeeBridge.reportFanSpeed(zrf.lastSpeed());
        if (zrf.hasStatusFeedback()) {
            // Do not overwrite AnalogOutput (slider) with a stale ACK while user is dragging
            bool sliderBusy = zbPctDebouncing || (millis() - lastZbSliderTxMs < ZB_SLIDER_GUARD_MS);
            zigbeeBridge.reportActualPercent(zrf.actualVoltagePct(), !sliderBusy);
        }
    }
    displayUi.render(buildUiState(), true);
}

static void initRadioHardware() {
    auto& ioe = M5.getIOExpander(0);
    ioe.setDirection(IOE_SX_LNA_EN, true);
    ioe.setHighImpedance(IOE_SX_LNA_EN, false);
    ioe.setDirection(IOE_SX_ANT_SW, true);
    ioe.setHighImpedance(IOE_SX_ANT_SW, false);
    ioe.setDirection(IOE_SX_NRST, true);
    ioe.setHighImpedance(IOE_SX_NRST, false);

    ioe.digitalWrite(IOE_SX_NRST, false);
    delay(50);
    ioe.digitalWrite(IOE_SX_NRST, true);
    delay(50);

    ioe.digitalWrite(IOE_SX_ANT_SW, true);
    ioe.digitalWrite(IOE_SX_LNA_EN, true);

    // Pass SS = -1 so Arduino SPI never drives CS automatically on the shared OLED+SX1262 bus
    SPI.begin(PIN_SPI_SCK, PIN_SPI_MISO, PIN_SPI_MOSI, -1);
}

static void printHelp() {
    Serial.println("\n--- Zehnder ComfoFan S (Unit C6L + Zigbee Router) ---");
    Serial.println("  status              - show RF, pairing & Zigbee status");
    Serial.println("  pair                - enter 60s RF pairing mode (0xA55A5AA5)");
    Serial.println("  speed <0..4>        - 0=AUTO 1=LOW 2=MED 3=HIGH 4=MAX");
    Serial.println("  timer <min>         - HIGH boost for <min> minutes");
    Serial.println("  volt <0..100>       - set voltage percent");
    Serial.println("  freq <mhz>          - tune frequency (e.g. 868.40)");
    Serial.println("  invert <0|1>        - Manchester polarity (0=normal, 1=inverted)");
    Serial.println("  setnet <hex> <id>   - manually set network_id & main_unit_id");
    Serial.println("  reset               - clear saved RF pairing");
    Serial.println("  zbreset             - factory reset Zigbee & reboot");
    Serial.println("  webota              - start Wi-Fi Web OTA mode (5 min timeout)");
    Serial.println("  wifi <ssid> <pass>  - save home Wi-Fi for Web OTA");
    Serial.println("  wificlear           - clear saved Wi-Fi (use SoftAP ComfoFan-OTA)");
    Serial.println("  help                - show this help");
    Serial.println("Button: 1x=Speed | 2x=Boost 15m | 3x=Web OTA | Hold 2s=Pair RF | Hold 6s=ZB Reset");
}

static void handleCliCommand(const String& line) {
    String cmd = line;
    cmd.trim();
    if (cmd.isEmpty()) return;

    if (cmd == "help") {
        printHelp();
    } else if (cmd == "status") {
        const auto& c = zrf.config();
        Serial.printf("Zigbee Router: %s\n", zigbeeBridge.isConnected() ? "CONNECTED" : "SEARCHING");
        Serial.printf("RF Paired: %s | Net: 0x%08lX | MainID: 0x%02X | DevID: 0x%02X\n",
                      c.paired ? "YES" : "NO",
                      static_cast<unsigned long>(c.network_id),
                      c.main_unit_id,
                      c.device_id);
        Serial.printf("Freq: %.3f MHz | Invert: %s | Speed: %s (%u%%) | Boost: %s | RX: %lu (err %lu) | RSSI: %.1f dBm\n",
                      c.freq_mhz,
                      c.invert_manch ? "YES" : "NO",
                      zehnder::ZehnderRF::speedName(zrf.lastSpeed()),
                      zrf.actualVoltagePct(),
                      boostActive ? "ON" : "OFF",
                      static_cast<unsigned long>(zrf.rxPacketCount()),
                      static_cast<unsigned long>(zrf.rxErrorCount()),
                      zrf.lastRssi());
    } else if (cmd == "webota") {
        webota::WebOtaServer::requestAndReboot();
    } else if (cmd.startsWith("wifi ")) {
        int sp = cmd.indexOf(' ', 5);
        if (sp > 5) {
            webota::WebOtaServer::saveWifiCredentials(cmd.substring(5, sp), cmd.substring(sp + 1));
        } else {
            Serial.println("Usage: wifi <ssid> <password>");
        }
    } else if (cmd == "wificlear") {
        webota::WebOtaServer::clearWifiCredentials();
    } else if (cmd == "ota") {
        zigbeeBridge.requestOtaCheck();
    } else if (cmd == "query") {
        zrf.queryStatus();
    } else if (cmd == "pair") {
        startRfPairing();
    } else if (cmd.startsWith("speed ")) {
        int spd = cmd.substring(6).toInt();
        if (spd >= 0 && spd <= 4) {
            triggerSpeed(static_cast<zehnder::FanSpeed>(spd));
        } else {
            Serial.println("Usage: speed <0..4>");
        }
    } else if (cmd.startsWith("timer ")) {
        int mins = cmd.substring(6).toInt();
        if (mins > 0 && mins <= 120) {
            triggerBoost(static_cast<uint8_t>(mins));
        } else {
            Serial.println("Usage: timer <1..120>");
        }
    } else if (cmd.startsWith("volt ")) {
        int pct = cmd.substring(5).toInt();
        if (pct >= 0 && pct <= 100) {
            if (zrf.setVoltage(static_cast<uint8_t>(pct))) {
                lastRfActivityMs = millis();
            }
        } else {
            Serial.println("Usage: volt <0..100>");
        }
    } else if (cmd.startsWith("freq ")) {
        float f = cmd.substring(5).toFloat();
        if (f >= 860.0f && f <= 875.0f) {
            zrf.setFrequency(f);
        } else {
            Serial.println("Usage: freq <860.0..875.0>");
        }
    } else if (cmd.startsWith("invert ")) {
        int inv = cmd.substring(7).toInt();
        zrf.setInvertManchester(inv != 0);
    } else if (cmd.startsWith("setnet ")) {
        unsigned long net = 0;
        unsigned int main_id = 1;
        if (sscanf(cmd.c_str() + 7, "%lx %x", &net, &main_id) >= 1) {
            zrf.setManualNetwork(static_cast<uint32_t>(net), static_cast<uint8_t>(main_id));
            displayUi.render(buildUiState(), true);
        } else {
            Serial.println("Usage: setnet <hex8> [main_id_hex]");
        }
    } else if (cmd == "reset") {
        zrf.clearPairing();
        boostActive = false;
        displayUi.render(buildUiState(), true);
    } else if (cmd == "zbreset") {
        displayUi.render(buildUiState("ZB RESET!"), true);
        delay(300);
        zigbeeBridge.factoryReset();
    } else {
        Serial.printf("Unknown command: '%s' (type 'help')\n", cmd.c_str());
    }
}

void setup() {
    // Deselect both SPI devices before M5.begin() probes/initializes the shared SPI2 bus
    pinMode(PIN_SX_CS, OUTPUT);
    digitalWrite(PIN_SX_CS, HIGH);
    pinMode(PIN_OLED_CS, OUTPUT);
    digitalWrite(PIN_OLED_CS, HIGH);

    Serial.begin(115200);
    delay(400);

    auto cfg = M5.config();
    cfg.internal_spk = true;
    M5.begin(cfg);
    displayUi.begin();

    // If Web OTA was requested, run it BEFORE Zigbee/802.15.4 ever touches the 2.4 GHz radio
    if (webota::WebOtaServer::consumeBootFlag()) {
        webOta.runBlocking();
    }

    Serial.println("\n=== Zehnder ComfoFan S Controller (Unit C6L) ===");
    Serial.println("Stage 4: Zehnder RF (SX1262) + Zigbee Router + OLED UI");

    initRadioHardware();
    zrf.setFrameCallback(onZehnderFrame);
    radioOk = zrf.begin();

    displayUi.render(buildUiState("ZB Init..."), true);
    zigbeeBridge.begin();

    displayUi.render(buildUiState(), true);
    printHelp();
}

void loop() {
    M5.update();
    zrf.loop();
    zigbeeBridge.loop();

    // 1. Handle asynchronous Zigbee commands safely on main task
    zehnder::FanSpeed zbSpeed;
    if (zigbeeBridge.takePendingSpeed(zbSpeed)) {
        triggerSpeed(zbSpeed, false);
        zigbeeBridge.reportActualPercent(zehnder::ZehnderRF::speedToVoltagePct(zbSpeed), true);
    }
    bool zbBoost;
    if (zigbeeBridge.takePendingBoost(zbBoost)) {
        if (zbBoost) {
            triggerBoost(DEFAULT_BOOST_MIN, false);
        } else {
            triggerSpeed(zehnder::SPEED_AUTO, true);
        }
    }
    uint8_t zbPct;
    if (zigbeeBridge.takePendingPercent(zbPct)) {
        zbPctTarget = zbPct;
        zbPctLastEventMs = millis();
        zbPctDebouncing = true;
    }
    if (zbPctDebouncing && (millis() - zbPctLastEventMs >= ZB_SLIDER_DEBOUNCE_MS)) {
        zbPctDebouncing = false;
        lastZbSliderTxMs = millis();
        triggerVoltage(zbPctTarget, false);
        zigbeeBridge.reportFanSpeed(zehnder::ZehnderRF::voltagePctToSpeed(zbPctTarget));
    }

    if (zigbeeBridge.takePendingWebOta()) {
        displayUi.notifyBeep(2200, 60);
        webota::WebOtaServer::requestAndReboot();
    }

    // 2. Track local boost countdown expiry (signed diff avoids millis() wrap issues)
    if (boostActive && static_cast<int32_t>(millis() - boostEndMs) >= 0) {
        boostActive = false;
        zigbeeBridge.reportBoostState(false);
        zigbeeBridge.reportFanSpeed(zehnder::SPEED_AUTO);
        displayUi.render(buildUiState(), true);
    }

    // 3. Button gestures:
    //    - 1x click: cycle speed (AUTO -> LOW -> MED -> HIGH -> AUTO)
    //    - 2x click: Boost 15 min
    //    - Hold 2..5s (release): RF Pair
    //    - Hold >=6s: Zigbee Factory Reset
    const char* holdOverlay = nullptr;
    if (M5.BtnA.isPressed()) {
        uint32_t held = M5.BtnA.pressedFor(6000) ? 6000 : (M5.BtnA.pressedFor(2000) ? 2000 : 0);
        if (held >= 6000) {
            holdOverlay = "ZB RESET!";
            if (!holdActionTriggered) {
                holdActionTriggered = true;
                displayUi.notifyBeep(1000, 150);
                displayUi.render(buildUiState(holdOverlay), true);
                delay(400);
                zigbeeBridge.factoryReset();
            }
        } else if (held >= 2000) {
            holdOverlay = zrf.isPairing() ? "STOP PAIR" : "REL=PAIR";
        }
    } else {
        if (M5.BtnA.wasReleasedAfterHold()) {
            if (!holdActionTriggered) {
                if (zrf.isPairing()) {
                    zrf.stopPairing();
                } else {
                    startRfPairing();
                }
            }
            holdActionTriggered = false;
        } else if (M5.BtnA.wasDecideClickCount() && M5.BtnA.getClickCount() >= 3) {
            displayUi.notifyBeep(2200, 60);
            webota::WebOtaServer::requestAndReboot();
        } else if (M5.BtnA.wasDoubleClicked()) {
            if (displayUi.isSleeping()) {
                displayUi.wake();
                displayUi.render(buildUiState(), true);
            } else if (zrf.config().paired) {
                displayUi.wake();
                displayUi.notifyBeep(2400, 30);
                triggerBoost(DEFAULT_BOOST_MIN);
            } else {
                displayUi.wake();
                Serial.println("[BTN] Not paired yet. Hold 2s to pair RF.");
            }
        } else if (M5.BtnA.wasSingleClicked()) {
            if (displayUi.isSleeping()) {
                displayUi.wake();
                displayUi.render(buildUiState(), true);
            } else if (zrf.isPairing()) {
                zrf.stopPairing();
            } else if (zrf.config().paired) {
                displayUi.wake();
                displayUi.notifyBeep(1800, 20);
                uint8_t next = (static_cast<uint8_t>(zrf.lastSpeed()) + 1) % 4;
                triggerSpeed(static_cast<zehnder::FanSpeed>(next));
            } else {
                displayUi.wake();
                Serial.println("[BTN] Not paired yet. Hold 2s to pair RF.");
            }
        }
    }

    // 4. Refresh OLED and RGB LED
    ui::State st = buildUiState(holdOverlay);
    displayUi.render(st, holdOverlay != nullptr);
    displayUi.updateLed(st);

    // 5. Serial CLI
    while (Serial.available()) {
        char c = static_cast<char>(Serial.read());
        if (c == '\r' || c == '\n') {
            if (!cliBuf.isEmpty()) {
                handleCliCommand(cliBuf);
                cliBuf = "";
            }
        } else {
            cliBuf += c;
        }
    }

    delay(5);
}
