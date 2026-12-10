#pragma once

#include <cstddef>
#include <cstdint>

namespace nrf905 {

static constexpr size_t ADDR_LEN = 4;
static constexpr size_t PAYLOAD_LEN = 16;
static constexpr size_t CRC_LEN = 2;
static constexpr size_t RAW_PACKET_LEN = PAYLOAD_LEN + CRC_LEN;          // 18 bytes
static constexpr size_t MANCHESTER_ADDR_LEN = ADDR_LEN * 2;              // 8 bytes (fits SX1262 syncWord)
static constexpr size_t MANCHESTER_PACKET_LEN = RAW_PACKET_LEN * 2;      // 36 bytes on-air after syncWord

/// CRC-16-CCITT (poly 0x1021, init 0xFFFF, no reflection, no final XOR)
uint16_t crc16_ccitt(const uint8_t* data, size_t len, uint16_t init = 0xFFFF);

/// Encode raw bytes into Manchester chips (MSB-first).
/// Normal nRF905 polarity (inverted=false): bit 0 -> 10, bit 1 -> 01.
/// Inverted polarity (inverted=true):       bit 0 -> 01, bit 1 -> 10.
/// `out` must have at least `len * 2` bytes.
void manchester_encode(const uint8_t* in, size_t len, uint8_t* out, bool inverted = false);

/// Decode Manchester chips back to raw bytes (MSB-first).
/// `in` must have `out_len * 2` bytes.
/// Returns true if every chip pair was a valid Manchester symbol (01 or 10).
bool manchester_decode(const uint8_t* in, uint8_t* out, size_t out_len, bool inverted = false);

/// Convert a 4-byte nRF905 address (big-endian uint32_t, e.g. 0xA55A5AA5) into
/// a 4-byte array in on-air order and its 8-byte Manchester-encoded SX1262 sync word.
void address_to_bytes(uint32_t addr, uint8_t out_bytes[ADDR_LEN]);
void encode_sync_word(uint32_t addr, uint8_t out_sync[MANCHESTER_ADDR_LEN], bool inverted = false);

/// Pack 16-byte payload + 2-byte CRC-16 (computed over addr + payload) into 36 Manchester bytes.
void pack_frame(uint32_t addr,
                const uint8_t payload[PAYLOAD_LEN],
                uint8_t out_manchester[MANCHESTER_PACKET_LEN],
                bool inverted = false);

/// Unpack 36 Manchester bytes into 16-byte payload and verify CRC-16 (over addr + payload).
/// Returns true only if both Manchester decoding and CRC-16 check pass.
bool unpack_frame(uint32_t addr,
                  const uint8_t in_manchester[MANCHESTER_PACKET_LEN],
                  uint8_t out_payload[PAYLOAD_LEN],
                  bool inverted = false);

}  // namespace nrf905
