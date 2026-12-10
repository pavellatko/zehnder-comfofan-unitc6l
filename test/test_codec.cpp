#include "nrf905_codec.h"
#include <cassert>
#include <cstddef>
#include <cstdio>
#include <cstring>

namespace {

struct __attribute__((packed)) TestZehnderFrame {
    uint8_t rx_type;
    uint8_t rx_id;
    uint8_t tx_type;
    uint8_t tx_id;
    uint8_t ttl;
    uint8_t command;
    uint8_t param_count;
    uint8_t params[9];
};

static_assert(sizeof(TestZehnderFrame) == 16, "Frame size must be 16 bytes");
static_assert(offsetof(TestZehnderFrame, rx_type) == 0, "rx_type offset");
static_assert(offsetof(TestZehnderFrame, rx_id) == 1, "rx_id offset");
static_assert(offsetof(TestZehnderFrame, tx_type) == 2, "tx_type offset");
static_assert(offsetof(TestZehnderFrame, tx_id) == 3, "tx_id offset");
static_assert(offsetof(TestZehnderFrame, ttl) == 4, "ttl offset");
static_assert(offsetof(TestZehnderFrame, command) == 5, "command offset");
static_assert(offsetof(TestZehnderFrame, param_count) == 6, "param_count offset");
static_assert(offsetof(TestZehnderFrame, params) == 7, "params offset");

}  // namespace

int main() {
    // 1. Verify CRC-16-CCITT against standard test vector "123456789" -> 0x29B1
    const uint8_t tv[] = {'1', '2', '3', '4', '5', '6', '7', '8', '9'};
    uint16_t crc = nrf905::crc16_ccitt(tv, sizeof(tv), 0xFFFF);
    assert(crc == 0x29B1);
    printf("[PASS] CRC-16-CCITT(\"123456789\") == 0x%04X\n", crc);

    // 2. Verify Manchester encoding of 0xA5 (1010 0101):
    //    0 -> 10, 1 -> 01  =>  01 10 01 10 10 01 10 01 = 0x66, 0x99
    const uint8_t sample = 0xA5;
    uint8_t manch[2] = {};
    nrf905::manchester_encode(&sample, 1, manch, false);
    assert(manch[0] == 0x66 && manch[1] == 0x99);
    uint8_t decoded = 0;
    assert(nrf905::manchester_decode(manch, &decoded, 1, false));
    assert(decoded == 0xA5);
    printf("[PASS] Manchester encode/decode 0xA5 -> 0x%02X%02X -> 0x%02X\n",
           manch[0], manch[1], decoded);

    // 3. Verify inverted Manchester polarity (0xA5 -> ~0x6699 = 0x9966)
    uint8_t inv_manch[2] = {};
    nrf905::manchester_encode(&sample, 1, inv_manch, true);
    assert(inv_manch[0] == 0x99 && inv_manch[1] == 0x66);
    assert(nrf905::manchester_decode(inv_manch, &decoded, 1, true));
    assert(decoded == 0xA5);
    assert(!nrf905::manchester_decode(inv_manch, &decoded, 1, false) || decoded != 0xA5);
    printf("[PASS] Inverted Manchester encode/decode 0xA5 -> 0x%02X%02X\n",
           inv_manch[0], inv_manch[1]);

    // 4. Verify Manchester violation detection (0x00 contains 00 pairs)
    const uint8_t bad[2] = {0x00, 0xFF};
    assert(!nrf905::manchester_decode(bad, &decoded, 1, false));
    printf("[PASS] Manchester violation rejected\n");

    // 5. Verify sync word for Zehnder LINK address 0xA55A5AA5
    uint8_t sync[nrf905::MANCHESTER_ADDR_LEN] = {};
    nrf905::encode_sync_word(0xA55A5AA5, sync, false);
    assert(sync[0] == 0x66 && sync[1] == 0x99);
    assert(sync[2] == 0x99 && sync[3] == 0x66);
    assert(sync[4] == 0x99 && sync[5] == 0x66);
    assert(sync[6] == 0x66 && sync[7] == 0x99);
    printf("[PASS] SyncWord(0xA55A5AA5) == 6699996699666699\n");

    // 6. Verify Zehnder pairing handshake frames (0x0C -> 0x06 -> 0x04 -> 0x0B)
    TestZehnderFrame probe{};
    probe.rx_type     = 0x01;
    probe.rx_id       = 0x00;
    probe.tx_type     = 0x03;
    probe.tx_id       = 0x2A;
    probe.ttl         = 0xFA;
    probe.command     = 0x0C;  // CMD_RFZ_LINK_AVAILABLE
    probe.param_count = 4;
    nrf905::address_to_bytes(0xA55A5AA5, probe.params);

    uint8_t wire[nrf905::MANCHESTER_PACKET_LEN] = {};
    nrf905::pack_frame(0xA55A5AA5, reinterpret_cast<const uint8_t*>(&probe), wire, false);

    TestZehnderFrame rx_probe{};
    assert(nrf905::unpack_frame(0xA55A5AA5, wire, reinterpret_cast<uint8_t*>(&rx_probe), false));
    assert(rx_probe.command == 0x0C && rx_probe.param_count == 4);
    assert(rx_probe.params[0] == 0xA5 && rx_probe.params[1] == 0x5A &&
           rx_probe.params[2] == 0x5A && rx_probe.params[3] == 0xA5);
    printf("[PASS] Zehnder 0x0C RFZ link probe frame verified\n");

    // 7. Verify full nRF905 Zehnder SetSpeed frame round-trip (pack -> unpack)
    const uint32_t net = 0x2DF28A42;
    const uint8_t payload[nrf905::PAYLOAD_LEN] = {
        0x01, 0x01, 0x03, 0x2A, 0xFA, 0x02, 0x01, 0x03,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00
    };
    nrf905::pack_frame(net, payload, wire, false);

    uint8_t out[nrf905::PAYLOAD_LEN] = {};
    assert(nrf905::unpack_frame(net, wire, out, false));
    assert(std::memcmp(payload, out, nrf905::PAYLOAD_LEN) == 0);
    printf("[PASS] Full 36-byte nRF905 frame round-trip\n");

    // 8. Verify wrong network address fails CRC check
    assert(!nrf905::unpack_frame(0xDEADBEEF, wire, out, false));
    printf("[PASS] Wrong network address rejected by CRC-16\n");

    // 9. Verify single flipped symbol fails decode or CRC
    wire[5] ^= 0x03;  // flip two adjacent chips (valid Manchester flip -> wrong bit -> bad CRC)
    assert(!nrf905::unpack_frame(net, wire, out, false));
    printf("[PASS] Corrupted payload rejected by CRC-16\n");

    printf("ALL 9 CODEC & FRAME TESTS PASSED!\n");
    return 0;
}
