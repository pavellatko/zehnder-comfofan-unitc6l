#pragma once

#include <Arduino.h>
#include <RadioLib.h>
#include <Preferences.h>
#include "nrf905_codec.h"

namespace zehnder {

// Well-known Zehnder RF protocol constants
static constexpr uint32_t NETWORK_LINK_ID  = 0xA55A5AA5;
static constexpr uint8_t  DEFAULT_TTL      = 0xFA;
static constexpr float    DEFAULT_FREQ_MHZ = 868.4f;

// Device types
enum DeviceType : uint8_t {
    TYPE_BROADCAST      = 0x00,
    TYPE_MAIN_UNIT      = 0x01,
    TYPE_REMOTE_CONTROL = 0x03,
    TYPE_CO2_SENSOR     = 0x0B,
    TYPE_TIMER_REMOTE   = 0x16,
    TYPE_CO2_RF_SENSOR  = 0x18,
};

// Command opcodes (eelcohn/ZehnderComfoair & esphome-zehnder spec)
enum Command : uint8_t {
    CMD_SET_VOLTAGE          = 0x01,  // 1 param: voltage % (0..100)
    CMD_SET_SPEED            = 0x02,  // 1 param: speed preset (0..4)
    CMD_SET_TIMER            = 0x03,  // 2 params: speed, minutes
    CMD_NETWORK_JOIN_REQUEST = 0x04,  // 4 params: network_id bytes
    CMD_NETWORK_JOIN_OPEN    = 0x06,  // 4 params: main unit available for linking (network_id)
    CMD_ACK                  = 0x07,  // status / acknowledgement
    CMD_NETWORK_JOIN_ACK     = 0x0B,  // 0 params: linking successful
    CMD_RFZ_LINK_AVAILABLE   = 0x0C,  // 4 params: RFZ remote available for linking
    CMD_QUERY_SETTINGS       = 0x10,
};

// Fan speeds
enum FanSpeed : uint8_t {
    SPEED_AUTO   = 0x00,
    SPEED_LOW    = 0x01,
    SPEED_MEDIUM = 0x02,
    SPEED_HIGH   = 0x03,
    SPEED_MAX    = 0x04,
};

struct __attribute__((packed)) Frame {
    uint8_t rx_type;
    uint8_t rx_id;
    uint8_t tx_type;
    uint8_t tx_id;
    uint8_t ttl;
    uint8_t command;
    uint8_t param_count;
    uint8_t params[9];
};
static_assert(sizeof(Frame) == nrf905::PAYLOAD_LEN, "Zehnder Frame must be 16 bytes");

struct Config {
    bool     paired       = false;
    uint32_t network_id   = NETWORK_LINK_ID;
    uint8_t  main_unit_id = 0x01;
    uint8_t  device_id    = 0x2A;  // Virtual RFZ remote ID
    float    freq_mhz     = DEFAULT_FREQ_MHZ;
    bool     invert_manch = false;
};

using FrameCallback = void (*)(const Frame& frame, float rssi);

class ZehnderRF {
public:
    explicit ZehnderRF(SX1262& radio);

    bool begin();
    void loop();

    // Control commands
    bool setSpeed(FanSpeed speed);
    bool setTimer(FanSpeed speed, uint8_t minutes);
    bool setVoltage(uint8_t percent);
    bool queryStatus();

    // Pairing workflow
    void startPairing(uint32_t timeout_ms = 60000);
    void stopPairing();
    bool isPairing() const { return pairing_; }
    uint8_t pairingSecondsLeft() const;

    // Configuration & diagnostics
    const Config& config() const { return cfg_; }
    bool setFrequency(float freq_mhz);
    void setManualNetwork(uint32_t network_id, uint8_t main_unit_id);
    void setInvertManchester(bool invert);
    void clearPairing();
    void setFrameCallback(FrameCallback cb) { on_frame_ = cb; }

    float lastRssi() const { return last_rssi_; }
    uint32_t rxPacketCount() const { return rx_count_; }
    uint32_t rxErrorCount() const { return rx_err_count_; }
    FanSpeed lastSpeed() const { return last_speed_; }
    uint8_t actualVoltagePct() const { return actual_voltage_pct_; }
    bool actualTimerActive() const { return actual_timer_active_; }
    bool hasStatusFeedback() const { return has_status_; }

    static const char* speedName(FanSpeed s);
    static uint8_t speedToVoltagePct(FanSpeed s);
    static FanSpeed voltagePctToSpeed(uint8_t pct);
    static void printFrame(const Frame& f, float rssi);

private:
    void loadConfig();
    void saveConfig();
    bool configureRadioForAddress(uint32_t addr);
    bool startReceive();
    bool sendFrame(uint32_t addr, const Frame& frame, uint8_t repeats = 5);
    void handleReceivedFrame(const Frame& frame, float rssi);
    static void IRAM_ATTR onDio1Rise();

    SX1262& radio_;
    Preferences prefs_;
    Config cfg_;
    FrameCallback on_frame_ = nullptr;

    bool pairing_ = false;
    uint32_t pairing_deadline_ms_ = 0;
    uint32_t last_pair_probe_ms_ = 0;

    float last_rssi_ = 0.0f;
    uint32_t rx_count_ = 0;
    uint32_t rx_err_count_ = 0;
    FanSpeed last_speed_ = SPEED_AUTO;
    uint8_t actual_voltage_pct_ = 0;
    bool actual_timer_active_ = false;
    bool has_status_ = false;

    static volatile bool irq_flag_;
};

}  // namespace zehnder
