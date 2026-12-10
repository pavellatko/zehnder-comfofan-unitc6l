#include "zehnder_rf.h"
#include <cstring>

namespace zehnder {

volatile bool ZehnderRF::irq_flag_ = false;

void IRAM_ATTR ZehnderRF::onDio1Rise() {
    irq_flag_ = true;
}

ZehnderRF::ZehnderRF(SX1262& radio) : radio_(radio) {}

void ZehnderRF::loadConfig() {
    prefs_.begin("zehnder", true);
    cfg_.paired       = prefs_.getBool("paired", false);
    cfg_.network_id   = prefs_.getUInt("net_id", NETWORK_LINK_ID);
    cfg_.main_unit_id = prefs_.getUChar("main_id", 0x01);
    cfg_.device_id    = prefs_.getUChar("dev_id", 0x2A);
    cfg_.freq_mhz     = prefs_.getFloat("freq", DEFAULT_FREQ_MHZ);
    cfg_.invert_manch = prefs_.getBool("inv_m", false);
    prefs_.end();
}

void ZehnderRF::saveConfig() {
    prefs_.begin("zehnder", false);
    prefs_.putBool("paired", cfg_.paired);
    prefs_.putUInt("net_id", cfg_.network_id);
    prefs_.putUChar("main_id", cfg_.main_unit_id);
    prefs_.putUChar("dev_id", cfg_.device_id);
    prefs_.putFloat("freq", cfg_.freq_mhz);
    prefs_.putBool("inv_m", cfg_.invert_manch);
    prefs_.end();
}

bool ZehnderRF::begin() {
    loadConfig();

    Serial.printf("[RF] Init SX1262 GFSK: %.3f MHz, 100 kbps, dev ±50 kHz, paired=%s, net=0x%08lX\n",
                  cfg_.freq_mhz,
                  cfg_.paired ? "YES" : "NO",
                  static_cast<unsigned long>(cfg_.network_id));

    // Note: preambleLength MUST be < 16 (we use 12 bits) so RadioLib sets SX1262 RX
    // preambleDetLength to 8 bits — matching nRF905's 10-bit hardware preamble from ComfoFan S!
    int state = radio_.beginFSK(
        cfg_.freq_mhz,
        100.0f,   // 100 kbps on-air chip rate (50 kbps Manchester user data)
        50.0f,    // ±50 kHz frequency deviation
        234.3f,   // RX bandwidth kHz
        14,       // TX power dBm (EU868 25 mW compliant; 5 repeats handle reliability)
        12,       // 12-bit TX preamble -> 8-bit RX preamble detector (compatible with 10-bit nRF905!)
        3.0f,     // TCXO voltage on Unit C6L
        true      // LDO regulator
    );
    if (state != RADIOLIB_ERR_NONE) {
        Serial.printf("[RF] beginFSK failed: %d\n", state);
        return false;
    }

    radio_.setDataShaping(RADIOLIB_SHAPING_0_5);
    radio_.setCRC(0);
    radio_.setEncoding(RADIOLIB_ENCODING_NRZ);
    radio_.setRxBoostedGainMode(true);
    radio_.fixedPacketLengthMode(nrf905::MANCHESTER_PACKET_LEN);
    radio_.setPacketReceivedAction(onDio1Rise);

    uint32_t listen_addr = cfg_.paired ? cfg_.network_id : NETWORK_LINK_ID;
    if (!configureRadioForAddress(listen_addr)) {
        return false;
    }

    return startReceive();
}

bool ZehnderRF::configureRadioForAddress(uint32_t addr) {
    uint8_t sync[nrf905::MANCHESTER_ADDR_LEN];
    nrf905::encode_sync_word(addr, sync, cfg_.invert_manch);

    int state = radio_.setSyncWord(sync, nrf905::MANCHESTER_ADDR_LEN);
    if (state != RADIOLIB_ERR_NONE) {
        Serial.printf("[RF] setSyncWord failed: %d\n", state);
        return false;
    }
    return true;
}

bool ZehnderRF::startReceive() {
    irq_flag_ = false;
    int state = radio_.startReceive();
    if (state != RADIOLIB_ERR_NONE) {
        Serial.printf("[RF] startReceive failed: %d\n", state);
        return false;
    }
    return true;
}

bool ZehnderRF::sendFrame(uint32_t addr, const Frame& frame, uint8_t repeats) {
    if (!configureRadioForAddress(addr)) {
        return false;
    }

    uint8_t wire[nrf905::MANCHESTER_PACKET_LEN];
    nrf905::pack_frame(addr, reinterpret_cast<const uint8_t*>(&frame), wire, cfg_.invert_manch);

    radio_.clearPacketReceivedAction();
    bool ok = true;
    for (uint8_t i = 0; i < repeats; ++i) {
        int state = radio_.transmit(wire, nrf905::MANCHESTER_PACKET_LEN);
        if (state != RADIOLIB_ERR_NONE) {
            Serial.printf("[RF] TX failed (try %u): %d\n", i + 1, state);
            ok = false;
        }
        if (i + 1 < repeats) {
            delay(15);
        }
    }

    // Restore RX mode on active address
    uint32_t listen_addr = pairing_ ? NETWORK_LINK_ID : (cfg_.paired ? cfg_.network_id : NETWORK_LINK_ID);
    configureRadioForAddress(listen_addr);
    radio_.setPacketReceivedAction(onDio1Rise);
    startReceive();
    return ok;
}

uint8_t ZehnderRF::speedToVoltagePct(FanSpeed s) {
    switch (s) {
        case SPEED_AUTO:   return 0;
        case SPEED_LOW:    return 30;
        case SPEED_MEDIUM: return 60;
        case SPEED_HIGH:   return 90;
        case SPEED_MAX:    return 100;
        default:           return 0;
    }
}

FanSpeed ZehnderRF::voltagePctToSpeed(uint8_t pct) {
    if (pct == 0)  return SPEED_AUTO;
    if (pct <= 40) return SPEED_LOW;
    if (pct <= 75) return SPEED_MEDIUM;
    if (pct <= 95) return SPEED_HIGH;
    return SPEED_MAX;
}

bool ZehnderRF::setSpeed(FanSpeed speed) {
    if (!cfg_.paired) {
        Serial.println("[RF] Not paired yet! Run 'pair' first.");
        return false;
    }

    // ComfoFan S responds reliably to CMD_SET_VOLTAGE (0x01) with live 0x07 status ACK
    uint8_t pct = speedToVoltagePct(speed);
    Serial.printf("[RF] TX SetSpeed -> %s (%u%%)\n", speedName(speed), pct);
    if (setVoltage(pct)) {
        last_speed_ = speed;
        return true;
    }
    return false;
}

bool ZehnderRF::queryStatus() {
    if (!cfg_.paired) {
        return false;
    }
    Frame f{};
    f.rx_type     = TYPE_MAIN_UNIT;
    f.rx_id       = cfg_.main_unit_id;
    f.tx_type     = TYPE_REMOTE_CONTROL;
    f.tx_id       = cfg_.device_id;
    f.ttl         = DEFAULT_TTL;
    f.command     = CMD_QUERY_SETTINGS;
    f.param_count = 0;
    return sendFrame(cfg_.network_id, f, 1);
}

bool ZehnderRF::setTimer(FanSpeed speed, uint8_t minutes) {
    if (!cfg_.paired) {
        Serial.println("[RF] Not paired yet! Run 'pair' first.");
        return false;
    }

    Frame f{};
    f.rx_type     = TYPE_MAIN_UNIT;
    f.rx_id       = cfg_.main_unit_id;
    f.tx_type     = TYPE_REMOTE_CONTROL;
    f.tx_id       = cfg_.device_id;
    f.ttl         = DEFAULT_TTL;
    f.command     = CMD_SET_TIMER;
    f.param_count = 2;
    f.params[0]   = static_cast<uint8_t>(speed);
    f.params[1]   = minutes;

    Serial.printf("[RF] TX SetTimer -> %s for %u min\n", speedName(speed), minutes);
    if (sendFrame(cfg_.network_id, f)) {
        last_speed_ = speed;
        return true;
    }
    return false;
}

bool ZehnderRF::setVoltage(uint8_t percent) {
    if (!cfg_.paired) {
        Serial.println("[RF] Not paired yet! Run 'pair' first.");
        return false;
    }
    if (percent > 100) percent = 100;

    Frame f{};
    f.rx_type     = TYPE_MAIN_UNIT;
    f.rx_id       = cfg_.main_unit_id;
    f.tx_type     = TYPE_REMOTE_CONTROL;
    f.tx_id       = cfg_.device_id;
    f.ttl         = DEFAULT_TTL;
    f.command     = CMD_SET_VOLTAGE;
    f.param_count = 1;
    f.params[0]   = percent;

    Serial.printf("[RF] TX SetVoltage -> %u%%\n", percent);
    return sendFrame(cfg_.network_id, f);
}

void ZehnderRF::startPairing(uint32_t timeout_ms) {
    pairing_ = true;
    pairing_deadline_ms_ = millis() + timeout_ms;
    last_pair_probe_ms_ = 0;  // Send first 0x0C link probe immediately in loop()

    Serial.printf("[RF] Entering PAIRING mode on 0x%08lX for %lu s...\n",
                  static_cast<unsigned long>(NETWORK_LINK_ID),
                  static_cast<unsigned long>(timeout_ms / 1000));
    Serial.println("[RF] Power-cycle ComfoFan S (within 10 min window) to pair.");

    configureRadioForAddress(NETWORK_LINK_ID);
    startReceive();
}

void ZehnderRF::stopPairing() {
    if (!pairing_) return;
    pairing_ = false;
    uint32_t addr = cfg_.paired ? cfg_.network_id : NETWORK_LINK_ID;
    configureRadioForAddress(addr);
    startReceive();
    Serial.println("[RF] Exited pairing mode.");
}

uint8_t ZehnderRF::pairingSecondsLeft() const {
    if (!pairing_) return 0;
    int32_t rem = static_cast<int32_t>(pairing_deadline_ms_ - millis());
    return (rem > 0) ? static_cast<uint8_t>((rem + 999) / 1000) : 0;
}

bool ZehnderRF::setFrequency(float freq_mhz) {
    cfg_.freq_mhz = freq_mhz;
    int state = radio_.setFrequency(freq_mhz);
    if (state != RADIOLIB_ERR_NONE) {
        Serial.printf("[RF] setFrequency(%.3f) failed: %d\n", freq_mhz, state);
        return false;
    }
    saveConfig();
    startReceive();
    Serial.printf("[RF] Frequency set to %.3f MHz\n", freq_mhz);
    return true;
}

void ZehnderRF::setManualNetwork(uint32_t network_id, uint8_t main_unit_id) {
    cfg_.network_id = network_id;
    cfg_.main_unit_id = main_unit_id;
    cfg_.paired = true;
    pairing_ = false;
    saveConfig();
    configureRadioForAddress(cfg_.network_id);
    startReceive();
    Serial.printf("[RF] Manual network saved: net=0x%08lX main_id=0x%02X\n",
                  static_cast<unsigned long>(cfg_.network_id), cfg_.main_unit_id);
}

void ZehnderRF::setInvertManchester(bool invert) {
    cfg_.invert_manch = invert;
    saveConfig();
    uint32_t addr = pairing_ ? NETWORK_LINK_ID : (cfg_.paired ? cfg_.network_id : NETWORK_LINK_ID);
    configureRadioForAddress(addr);
    startReceive();
    Serial.printf("[RF] Manchester polarity: %s\n", invert ? "INVERTED" : "NORMAL");
}

void ZehnderRF::clearPairing() {
    cfg_.paired = false;
    cfg_.network_id = NETWORK_LINK_ID;
    cfg_.main_unit_id = 0x01;
    pairing_ = false;
    last_speed_ = SPEED_AUTO;
    saveConfig();
    configureRadioForAddress(NETWORK_LINK_ID);
    startReceive();
    Serial.println("[RF] Pairing cleared.");
}

void ZehnderRF::handleReceivedFrame(const Frame& frame, float rssi) {
    rx_count_++;
    last_rssi_ = rssi;
    printFrame(frame, rssi);

    // Handle pairing response from ComfoFan S (0x06 Main unit available for linking, or 0x04 network address)
    // Note: params[0..3] in 0x06 is little-endian (nRF905 register order), so reverse into on-air network_id!
    if (pairing_ &&
        (frame.command == CMD_NETWORK_JOIN_OPEN || frame.command == CMD_NETWORK_JOIN_REQUEST) &&
        frame.param_count >= 4) {
        uint32_t discovered_net =
            (static_cast<uint32_t>(frame.params[3]) << 24) |
            (static_cast<uint32_t>(frame.params[2]) << 16) |
            (static_cast<uint32_t>(frame.params[1]) << 8)  |
            static_cast<uint32_t>(frame.params[0]);

        if (discovered_net != 0 && discovered_net != NETWORK_LINK_ID) {
            Serial.printf("[RF] PAIR: Found ComfoFan main_id=0x%02X net=0x%08lX! Completing handshake...\n",
                          frame.tx_id, static_cast<unsigned long>(discovered_net));

            cfg_.network_id   = discovered_net;
            cfg_.main_unit_id = (frame.tx_id != 0) ? frame.tx_id : 0x01;

            // Step 1: Reply with CMD_NETWORK_JOIN_REQUEST (0x04) carrying the 4-byte network_id on link address
            Frame req{};
            req.rx_type     = TYPE_MAIN_UNIT;
            req.rx_id       = cfg_.main_unit_id;
            req.tx_type     = TYPE_REMOTE_CONTROL;
            req.tx_id       = cfg_.device_id;
            req.ttl         = DEFAULT_TTL;
            req.command     = CMD_NETWORK_JOIN_REQUEST;
            req.param_count = 4;
            req.params[0]   = frame.params[0];
            req.params[1]   = frame.params[1];
            req.params[2]   = frame.params[2];
            req.params[3]   = frame.params[3];

            sendFrame(NETWORK_LINK_ID, req, 2);
            delay(40);

            // Step 2: Switch to the new network_id and send CMD_NETWORK_JOIN_ACK (0x0B, 0 params)
            Frame ack{};
            ack.rx_type     = TYPE_MAIN_UNIT;
            ack.rx_id       = cfg_.main_unit_id;
            ack.tx_type     = TYPE_REMOTE_CONTROL;
            ack.tx_id       = cfg_.device_id;
            ack.ttl         = DEFAULT_TTL;
            ack.command     = CMD_NETWORK_JOIN_ACK;
            ack.param_count = 0;

            cfg_.paired = true;
            pairing_ = false;
            saveConfig();
            sendFrame(cfg_.network_id, ack, 3);
            Serial.println("[RF] PAIR: Complete and saved to NVS!");
        }
    }

    // Parse live status feedback from ComfoFan S (CMD 0x07: [speed_preset, voltage_pct, timer_active, flags])
    if (frame.command == CMD_ACK && frame.tx_type == TYPE_MAIN_UNIT && frame.param_count >= 3) {
        actual_voltage_pct_  = frame.params[1];
        actual_timer_active_ = (frame.params[2] != 0);
        has_status_          = true;
        last_speed_          = voltagePctToSpeed(actual_voltage_pct_);
    }

    // Track speed updates from other remotes or native CO2 sensors
    if ((frame.command == CMD_SET_SPEED || frame.command == CMD_SET_TIMER) && frame.param_count >= 1) {
        if (frame.params[0] <= SPEED_MAX) {
            last_speed_ = static_cast<FanSpeed>(frame.params[0]);
        }
    }
    if (frame.command == CMD_SET_VOLTAGE && frame.param_count >= 1 && frame.params[0] <= 100) {
        actual_voltage_pct_ = frame.params[0];
        last_speed_ = voltagePctToSpeed(actual_voltage_pct_);
    }

    if (on_frame_) {
        on_frame_(frame, rssi);
    }
}

void ZehnderRF::loop() {
    if (pairing_ && static_cast<int32_t>(millis() - pairing_deadline_ms_) >= 0) {
        Serial.println("[RF] Pairing timed out.");
        stopPairing();
    }

    // While pairing, announce "RFZ remote available for linking" (0x0C, 4 params = link ID) every 2.5s
    if (pairing_ && (last_pair_probe_ms_ == 0 || (millis() - last_pair_probe_ms_ >= 2500))) {
        last_pair_probe_ms_ = millis();
        Frame probe{};
        probe.rx_type     = TYPE_MAIN_UNIT;
        probe.rx_id       = 0x00;
        probe.tx_type     = TYPE_REMOTE_CONTROL;
        probe.tx_id       = cfg_.device_id;
        probe.ttl         = DEFAULT_TTL;
        probe.command     = CMD_RFZ_LINK_AVAILABLE;
        probe.param_count = 4;
        nrf905::address_to_bytes(NETWORK_LINK_ID, probe.params);
        sendFrame(NETWORK_LINK_ID, probe, 1);
    }

    if (!irq_flag_) {
        return;
    }
    irq_flag_ = false;

    uint8_t wire[nrf905::MANCHESTER_PACKET_LEN];
    int state = radio_.readData(wire, nrf905::MANCHESTER_PACKET_LEN);
    float rssi = radio_.getRSSI();

    if (state == RADIOLIB_ERR_NONE) {
        uint32_t active_addr = pairing_ ? NETWORK_LINK_ID : (cfg_.paired ? cfg_.network_id : NETWORK_LINK_ID);
        Frame frame{};
        if (nrf905::unpack_frame(active_addr, wire, reinterpret_cast<uint8_t*>(&frame), cfg_.invert_manch)) {
            handleReceivedFrame(frame, rssi);
        } else {
            rx_err_count_++;
            uint8_t raw[nrf905::RAW_PACKET_LEN];
            bool manch_ok = nrf905::manchester_decode(wire, raw, nrf905::RAW_PACKET_LEN, cfg_.invert_manch);
            if (manch_ok) {
                uint8_t ab[4], ab_rev[4];
                nrf905::address_to_bytes(active_addr, ab);
                ab_rev[0] = ab[3]; ab_rev[1] = ab[2]; ab_rev[2] = ab[1]; ab_rev[3] = ab[0];
                uint16_t rx_crc  = (static_cast<uint16_t>(raw[16]) << 8) | raw[17];
                uint16_t crc_ap  = nrf905::crc16_ccitt(raw, 16, nrf905::crc16_ccitt(ab, 4, 0xFFFF));
                uint16_t crc_rap = nrf905::crc16_ccitt(raw, 16, nrf905::crc16_ccitt(ab_rev, 4, 0xFFFF));
                uint16_t crc_p   = nrf905::crc16_ccitt(raw, 16, 0xFFFF);
                Serial.printf("[RF] CRC mismatch (RSSI=%.1f) rx=%04X exp(a+p)=%04X exp(ra+p)=%04X exp(p)=%04X | data=",
                              rssi, rx_crc, crc_ap, crc_rap, crc_p);
                for (size_t i = 0; i < 16; ++i) Serial.printf("%02X ", raw[i]);
                Serial.println();
            } else {
                Serial.printf("[RF] Manch err (RSSI=%.1f) wire=", rssi);
                for (size_t i = 0; i < 16; ++i) Serial.printf("%02X ", wire[i]);
                Serial.println();
            }
        }
    }

    startReceive();
}

const char* ZehnderRF::speedName(FanSpeed s) {
    switch (s) {
        case SPEED_AUTO:   return "AUTO";
        case SPEED_LOW:    return "LOW";
        case SPEED_MEDIUM: return "MED";
        case SPEED_HIGH:   return "HIGH";
        case SPEED_MAX:    return "MAX";
        default:           return "?";
    }
}

void ZehnderRF::printFrame(const Frame& f, float rssi) {
    Serial.printf("[RF] RX RSSI=%.1f dBm | rx=%02X:%02X tx=%02X:%02X ttl=%02X cmd=%02X len=%u params=",
                  rssi, f.rx_type, f.rx_id, f.tx_type, f.tx_id, f.ttl, f.command, f.param_count);
    for (uint8_t i = 0; i < 9 && i < f.param_count; ++i) {
        Serial.printf("%02X ", f.params[i]);
    }
    Serial.println();
}

}  // namespace zehnder
