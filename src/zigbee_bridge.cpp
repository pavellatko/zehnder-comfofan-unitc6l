#include "zigbee_bridge.h"
#include "Zigbee.h"
#include <cmath>
#include <cstring>

namespace zb {

static constexpr uint8_t EP_FAN_CONTROL  = 1;
static constexpr uint8_t EP_BOOST_SWITCH = 2;
static constexpr uint8_t EP_FAN_PERCENT  = 3;
static constexpr uint8_t EP_WEB_OTA      = 4;

// Helper: send a ZCL attribute report directly to the Zigbee coordinator (0x0000, EP 1)
// so Home Assistant ZHA / Z2M receives instant push updates without needing explicit bindings.
static bool reportAttrToCoordinator(uint8_t src_ep, uint16_t cluster_id, uint16_t attr_id) {
    if (!Zigbee.stackRunning() || Zigbee.paused() || !Zigbee.connected()) {
        return false;
    }
    ezb_zcl_report_attr_cmd_t report_cmd{};
    ezb_address_set_short(&report_cmd.cmd_ctrl.dst_addr, 0x0000);
    report_cmd.cmd_ctrl.dst_ep       = 1;
    report_cmd.cmd_ctrl.src_ep       = src_ep;
    report_cmd.cmd_ctrl.cluster_id   = cluster_id;
    report_cmd.cmd_ctrl.manuf_code   = EZB_ZCL_STD_MANUF_CODE;
    report_cmd.cmd_ctrl.fc.direction = EZB_ZCL_CMD_DIRECTION_TO_CLI;
    report_cmd.payload.attr_id       = attr_id;

    if (!esp_zigbee_lock_acquire(portMAX_DELAY)) {
        return false;
    }
    ezb_err_t ret = ezb_zcl_report_attr_cmd_req(&report_cmd);
    esp_zigbee_lock_release();
    return ret == EZB_ERR_NONE;
}

// Subclass ZigbeeFanControl to expose bidirectional ZCL FanMode attribute reporting
class ZehnderZigbeeFan : public ZigbeeFanControl {
public:
    explicit ZehnderZigbeeFan(uint8_t endpoint) : ZigbeeFanControl(endpoint) {}

    bool setAndReportFanMode(ZigbeeFanMode mode) {
        uint8_t raw = static_cast<uint8_t>(mode);
        ezb_zcl_status_t ret = setClusterAttribute(
            EZB_ZCL_CLUSTER_ID_FAN_CONTROL,
            EZB_ZCL_CLUSTER_SERVER,
            EZB_ZCL_ATTR_FAN_CONTROL_FAN_MODE_ID,
            &raw,
            false
        );
        if (ret != EZB_ZCL_STATUS_SUCCESS) {
            return false;
        }
        return reportAttrToCoordinator(_endpoint, EZB_ZCL_CLUSTER_ID_FAN_CONTROL, EZB_ZCL_ATTR_FAN_CONTROL_FAN_MODE_ID);
    }
};

static ZehnderZigbeeFan* g_fan     = nullptr;
static ZigbeeBinary*     g_boost   = nullptr;
static ZigbeeAnalog*     g_percent = nullptr;
static ZigbeeBinary*     g_web_ota = nullptr;

static bool   g_suppress_boost_cb   = false;
static bool   g_suppress_percent_cb = false;
static int8_t g_last_reported_speed = -1;
static int8_t g_last_reported_pct   = -1;
static int8_t g_last_reported_boost = -1;

volatile bool    ZigbeeBridge::ota_running_         = false;
volatile bool    ZigbeeBridge::has_pending_speed_   = false;
volatile uint8_t ZigbeeBridge::pending_speed_       = zehnder::SPEED_AUTO;
volatile bool    ZigbeeBridge::has_pending_boost_   = false;
volatile bool    ZigbeeBridge::pending_boost_       = false;
volatile bool    ZigbeeBridge::has_pending_percent_ = false;
volatile uint8_t ZigbeeBridge::pending_percent_     = 0;
volatile bool    ZigbeeBridge::has_pending_web_ota_ = false;

static ZigbeeFanMode speedToZigbeeMode(zehnder::FanSpeed spd) {
    switch (spd) {
        case zehnder::SPEED_AUTO:   return FAN_MODE_AUTO;
        case zehnder::SPEED_LOW:    return FAN_MODE_LOW;
        case zehnder::SPEED_MEDIUM: return FAN_MODE_MEDIUM;
        case zehnder::SPEED_HIGH:
        case zehnder::SPEED_MAX:    return FAN_MODE_HIGH;
        default:                    return FAN_MODE_AUTO;
    }
}

static void onZbFanMode(ZigbeeFanMode mode) {
    zehnder::FanSpeed spd = zehnder::SPEED_AUTO;
    switch (mode) {
        case FAN_MODE_OFF:
        case FAN_MODE_AUTO:
        case FAN_MODE_SMART:
            spd = zehnder::SPEED_AUTO;
            break;
        case FAN_MODE_LOW:
            spd = zehnder::SPEED_LOW;
            break;
        case FAN_MODE_MEDIUM:
            spd = zehnder::SPEED_MEDIUM;
            break;
        case FAN_MODE_HIGH:
        case FAN_MODE_ON:
            spd = zehnder::SPEED_HIGH;
            break;
    }
    Serial.printf("[ZB] FanMode received: %u -> %s\n",
                  static_cast<unsigned>(mode),
                  zehnder::ZehnderRF::speedName(spd));
    ZigbeeBridge::onFanModeChange(static_cast<int>(spd));
}

void ZigbeeBridge::onFanModeChange(int mode) {
    pending_speed_ = static_cast<uint8_t>(mode);
    has_pending_speed_ = true;
}

void ZigbeeBridge::onBoostChange(bool active) {
    if (g_suppress_boost_cb) return;
    Serial.printf("[ZB] Boost 15m switch: %s\n", active ? "ON" : "OFF");
    pending_boost_ = active;
    has_pending_boost_ = true;
}

void ZigbeeBridge::onPercentChange(float value) {
    if (g_suppress_percent_cb) return;
    if (value < 0.0f) value = 0.0f;
    if (value > 100.0f) value = 100.0f;
    uint8_t pct = static_cast<uint8_t>(lroundf(value));
    Serial.printf("[ZB] Speed %% slider received: %u%%\n", pct);
    pending_percent_ = pct;
    has_pending_percent_ = true;
}

void ZigbeeBridge::onWebOtaChange(bool active) {
    if (active) {
        Serial.println("[ZB] Web OTA switch triggered!");
        has_pending_web_ota_ = true;
    }
}

void ZigbeeBridge::onOtaState(bool active) {
    ota_running_ = active;
    Serial.printf("[ZB-OTA] State: %s\n", active ? "DOWNLOADING..." : "IDLE");
}

void ZigbeeBridge::onOtaComplete(bool success) {
    ota_running_ = false;
    Serial.printf("[ZB-OTA] Transfer %s\n", success ? "SUCCESS (rebooting...)" : "ABORTED/FAILED");
}

bool ZigbeeBridge::begin() {
    Serial.printf("[ZB] Initializing Zigbee Router (FW v0x%08lX)...\n",
                  static_cast<unsigned long>(OTA_UPGRADE_RUNNING_FILE_VERSION));

    if (!Zigbee.role(ZIGBEE_ROUTER)) {
        Serial.println("[ZB] Zigbee.role(ZIGBEE_ROUTER) FAILED!");
        return false;
    }

    // EP 1: Standard Fan Control (Auto / Low / Medium / High) + Zigbee OTA Client
    g_fan = new ZehnderZigbeeFan(EP_FAN_CONTROL);
    g_fan->setManufacturerAndModel("ZehnderDIY", "ComfoFan-S-C6L");
    g_fan->setPowerSource(ZB_POWER_SOURCE_MAINS);
    g_fan->setFanModeSequence(FAN_MODE_SEQUENCE_LOW_MED_HIGH_AUTO);
    g_fan->onFanModeChange(onZbFanMode);
    g_fan->addOTAClient(
        OTA_UPGRADE_RUNNING_FILE_VERSION,
        OTA_UPGRADE_DOWNLOADED_FILE_VERSION,
        OTA_UPGRADE_HW_VERSION,
        OTA_UPGRADE_MANUFACTURER,
        OTA_UPGRADE_IMAGE_TYPE
    );
    g_fan->onOTAStateChange(onOtaState);
    g_fan->onOTAComplete(onOtaComplete);

    // EP 2: Boost 15 min timer switch
    g_boost = new ZigbeeBinary(EP_BOOST_SWITCH);
    g_boost->setManufacturerAndModel("ZehnderDIY", "ComfoFan-S-C6L");
    g_boost->setPowerSource(ZB_POWER_SOURCE_MAINS);
    g_boost->addBinaryOutput();
    g_boost->setBinaryOutputApplication(BINARY_OUTPUT_APPLICATION_TYPE_HVAC_FAN);
    g_boost->setBinaryOutputDescription("Boost 15m");
    g_boost->onBinaryOutputChange(onBoostChange);

    // EP 3: Live Fan Speed % sensor (Analog Input) + smooth 0..100% slider (Analog Output)
    // ZCL ApplicationType: Type 0x04 = Percentage (default 0x00 is Temperature °C!)
    static constexpr uint32_t ZCL_APP_TYPE_PERCENTAGE_OTHER = 0x0004FFFF;
    g_percent = new ZigbeeAnalog(EP_FAN_PERCENT);
    g_percent->setManufacturerAndModel("ZehnderDIY", "ComfoFan-S-C6L");
    g_percent->setPowerSource(ZB_POWER_SOURCE_MAINS);
    g_percent->addAnalogInput();
    g_percent->setAnalogInputApplication(ZCL_APP_TYPE_PERCENTAGE_OTHER);
    g_percent->setAnalogInputDescription("Fan Speed %");
    g_percent->setAnalogInputMinMax(0.0f, 100.0f);
    g_percent->setAnalogInputResolution(1.0f);
    g_percent->addAnalogOutput();
    g_percent->setAnalogOutputApplication(ZCL_APP_TYPE_PERCENTAGE_OTHER);
    g_percent->setAnalogOutputDescription("Set Speed %");
    g_percent->setAnalogOutputMinMax(0.0f, 100.0f);
    g_percent->setAnalogOutputResolution(1.0f);
    g_percent->onAnalogOutputChange(onPercentChange);

    // EP 4: On-demand Wi-Fi Web OTA trigger switch
    g_web_ota = new ZigbeeBinary(EP_WEB_OTA);
    g_web_ota->setManufacturerAndModel("ZehnderDIY", "ComfoFan-S-C6L");
    g_web_ota->setPowerSource(ZB_POWER_SOURCE_MAINS);
    g_web_ota->addBinaryOutput();
    g_web_ota->setBinaryOutputApplication(BINARY_OUTPUT_APPLICATION_TYPE_HVAC_OTHER);
    g_web_ota->setBinaryOutputDescription("Web OTA");
    g_web_ota->onBinaryOutputChange(onWebOtaChange);

    Zigbee.addEndpoint(g_fan);
    Zigbee.addEndpoint(g_boost);
    Zigbee.addEndpoint(g_percent);
    Zigbee.addEndpoint(g_web_ota);

    // Non-blocking startup: Zigbee stack joins in background while RF & UI run
    Zigbee.setTimeout(5000);
    if (!Zigbee.begin()) {
        Serial.println("[ZB] Zigbee.begin() timed out waiting for join (retrying in background).");
    } else {
        Serial.println("[ZB] Zigbee Router connected!");
    }
    return true;
}

bool ZigbeeBridge::isConnected() const {
    return Zigbee.connected();
}

void ZigbeeBridge::loop() {
    if (!ota_requested_ && Zigbee.connected() && g_fan) {
        ota_requested_ = true;
        Serial.println("[ZB-OTA] Connected — querying coordinator for OTA server...");
        g_fan->requestOTAUpdate();
    }
}

void ZigbeeBridge::requestOtaCheck() {
    if (g_fan && Zigbee.connected()) {
        Serial.println("[ZB-OTA] Requesting OTA update check...");
        g_fan->requestOTAUpdate();
    } else {
        Serial.println("[ZB-OTA] Not connected to Zigbee yet.");
    }
}

void ZigbeeBridge::factoryReset() {
    Serial.println("[ZB] Factory resetting Zigbee NVRAM and restarting...");
    Zigbee.factoryReset(true);
}

bool ZigbeeBridge::takePendingSpeed(zehnder::FanSpeed& out_speed) {
    if (!has_pending_speed_) return false;
    has_pending_speed_ = false;
    out_speed = static_cast<zehnder::FanSpeed>(pending_speed_);
    return true;
}

bool ZigbeeBridge::takePendingBoost(bool& out_enable) {
    if (!has_pending_boost_) return false;
    has_pending_boost_ = false;
    out_enable = pending_boost_;
    return true;
}

bool ZigbeeBridge::takePendingPercent(uint8_t& out_percent) {
    if (!has_pending_percent_) return false;
    has_pending_percent_ = false;
    out_percent = pending_percent_;
    return true;
}

bool ZigbeeBridge::takePendingWebOta() {
    if (!has_pending_web_ota_) return false;
    has_pending_web_ota_ = false;
    return true;
}

void ZigbeeBridge::reportFanSpeed(zehnder::FanSpeed speed) {
    if (!g_fan || !Zigbee.connected()) return;
    int8_t s = static_cast<int8_t>(speed);
    if (s == g_last_reported_speed) return;
    g_last_reported_speed = s;
    g_fan->setAndReportFanMode(speedToZigbeeMode(speed));
}

void ZigbeeBridge::reportBoostState(bool active) {
    if (!g_boost || !Zigbee.connected()) return;
    int8_t b = active ? 1 : 0;
    if (b == g_last_reported_boost) return;
    g_last_reported_boost = b;

    g_suppress_boost_cb = true;
    g_boost->setBinaryOutput(active);
    g_suppress_boost_cb = false;
    reportAttrToCoordinator(EP_BOOST_SWITCH, EZB_ZCL_CLUSTER_ID_BINARY_OUTPUT, EZB_ZCL_ATTR_BINARY_OUTPUT_PRESENT_VALUE_ID);
}

void ZigbeeBridge::reportActualPercent(uint8_t percent, bool sync_output) {
    if (!g_percent || !Zigbee.connected()) return;
    int8_t p = static_cast<int8_t>(percent);
    if (p == g_last_reported_pct) return;
    g_last_reported_pct = p;

    float val = static_cast<float>(percent);
    g_percent->setAnalogInput(val);
    reportAttrToCoordinator(EP_FAN_PERCENT, EZB_ZCL_CLUSTER_ID_ANALOG_INPUT, EZB_ZCL_ATTR_ANALOG_INPUT_PRESENT_VALUE_ID);

    if (sync_output) {
        g_suppress_percent_cb = true;
        g_percent->setAnalogOutput(val);
        g_suppress_percent_cb = false;
        reportAttrToCoordinator(EP_FAN_PERCENT, EZB_ZCL_CLUSTER_ID_ANALOG_OUTPUT, EZB_ZCL_ATTR_ANALOG_OUTPUT_PRESENT_VALUE_ID);
    }
}

}  // namespace zb
