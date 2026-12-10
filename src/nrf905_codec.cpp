#include "nrf905_codec.h"

namespace nrf905 {

uint16_t crc16_ccitt(const uint8_t* data, size_t len, uint16_t init) {
    uint16_t crc = init;
    for (size_t i = 0; i < len; ++i) {
        crc ^= static_cast<uint16_t>(data[i]) << 8;
        for (int b = 0; b < 8; ++b) {
            if (crc & 0x8000) {
                crc = static_cast<uint16_t>((crc << 1) ^ 0x1021);
            } else {
                crc = static_cast<uint16_t>(crc << 1);
            }
        }
    }
    return crc;
}

void manchester_encode(const uint8_t* in, size_t len, uint8_t* out, bool inverted) {
    for (size_t i = 0; i < len; ++i) {
        uint8_t byte = in[i];
        uint16_t encoded = 0;
        for (int bit = 7; bit >= 0; --bit) {
            bool one = ((byte >> bit) & 0x01) != 0;
            uint16_t sym;
            if (!inverted) {
                // nRF905 standard: 0 -> 10 (0b10), 1 -> 01 (0b01)
                sym = one ? 0b01 : 0b10;
            } else {
                // Inverted: 0 -> 01, 1 -> 10
                sym = one ? 0b10 : 0b01;
            }
            encoded = static_cast<uint16_t>((encoded << 2) | sym);
        }
        out[i * 2]     = static_cast<uint8_t>((encoded >> 8) & 0xFF);
        out[i * 2 + 1] = static_cast<uint8_t>(encoded & 0xFF);
    }
}

bool manchester_decode(const uint8_t* in, uint8_t* out, size_t out_len, bool inverted) {
    for (size_t i = 0; i < out_len; ++i) {
        uint16_t encoded = (static_cast<uint16_t>(in[i * 2]) << 8) | in[i * 2 + 1];
        uint8_t byte = 0;
        for (int bit = 7; bit >= 0; --bit) {
            uint8_t sym = static_cast<uint8_t>((encoded >> (bit * 2)) & 0b11);
            uint8_t decoded_bit;
            if (!inverted) {
                if (sym == 0b10) {
                    decoded_bit = 0;
                } else if (sym == 0b01) {
                    decoded_bit = 1;
                } else {
                    return false;  // Manchester violation (00 or 11)
                }
            } else {
                if (sym == 0b01) {
                    decoded_bit = 0;
                } else if (sym == 0b10) {
                    decoded_bit = 1;
                } else {
                    return false;
                }
            }
            byte = static_cast<uint8_t>((byte << 1) | decoded_bit);
        }
        out[i] = byte;
    }
    return true;
}

void address_to_bytes(uint32_t addr, uint8_t out_bytes[ADDR_LEN]) {
    out_bytes[0] = static_cast<uint8_t>((addr >> 24) & 0xFF);
    out_bytes[1] = static_cast<uint8_t>((addr >> 16) & 0xFF);
    out_bytes[2] = static_cast<uint8_t>((addr >> 8) & 0xFF);
    out_bytes[3] = static_cast<uint8_t>(addr & 0xFF);
}

void encode_sync_word(uint32_t addr, uint8_t out_sync[MANCHESTER_ADDR_LEN], bool inverted) {
    uint8_t addr_bytes[ADDR_LEN];
    address_to_bytes(addr, addr_bytes);
    manchester_encode(addr_bytes, ADDR_LEN, out_sync, inverted);
}

void pack_frame(uint32_t addr,
                const uint8_t payload[PAYLOAD_LEN],
                uint8_t out_manchester[MANCHESTER_PACKET_LEN],
                bool inverted) {
    uint8_t addr_bytes[ADDR_LEN];
    address_to_bytes(addr, addr_bytes);

    uint16_t crc = crc16_ccitt(addr_bytes, ADDR_LEN, 0xFFFF);
    crc = crc16_ccitt(payload, PAYLOAD_LEN, crc);

    uint8_t raw[RAW_PACKET_LEN];
    for (size_t i = 0; i < PAYLOAD_LEN; ++i) {
        raw[i] = payload[i];
    }
    raw[PAYLOAD_LEN]     = static_cast<uint8_t>((crc >> 8) & 0xFF);
    raw[PAYLOAD_LEN + 1] = static_cast<uint8_t>(crc & 0xFF);

    manchester_encode(raw, RAW_PACKET_LEN, out_manchester, inverted);
}

bool unpack_frame(uint32_t addr,
                  const uint8_t in_manchester[MANCHESTER_PACKET_LEN],
                  uint8_t out_payload[PAYLOAD_LEN],
                  bool inverted) {
    uint8_t raw[RAW_PACKET_LEN];
    if (!manchester_decode(in_manchester, raw, RAW_PACKET_LEN, inverted)) {
        return false;
    }

    uint8_t addr_bytes[ADDR_LEN];
    address_to_bytes(addr, addr_bytes);

    uint16_t expected_crc = crc16_ccitt(addr_bytes, ADDR_LEN, 0xFFFF);
    expected_crc = crc16_ccitt(raw, PAYLOAD_LEN, expected_crc);

    uint16_t rx_crc = (static_cast<uint16_t>(raw[PAYLOAD_LEN]) << 8) | raw[PAYLOAD_LEN + 1];
    if (rx_crc != expected_crc) {
        return false;
    }

    for (size_t i = 0; i < PAYLOAD_LEN; ++i) {
        out_payload[i] = raw[i];
    }
    return true;
}

}  // namespace nrf905
