#pragma once

#include <array>
#include <cmath>
#include <cstdint>

// STM32 wind packet, wire order: UID (little endian), six data bytes,
// STM32 CRC16 (little endian), two BCH parity bytes (MSB first).
namespace ism_wind {
constexpr uint16_t sensor_uid = 0x4328;
constexpr unsigned packet_size = 12;
using Packet = std::array<uint8_t, packet_size>;

struct Sample {
    float direction, knots, ax, ay;
};

constexpr uint16_t shift_bit(uint16_t state, uint16_t polynomial)
{
    return (state << 1) ^ ((state & 0x8000) ? polynomial : 0);
}

constexpr uint16_t add_byte(uint16_t state, uint8_t byte, uint16_t polynomial)
{
    state ^= uint16_t(byte) << 8;
    for (int i = 0; i < 8; ++i)
        state = shift_bit(state, polynomial);
    return state;
}

// Shortened binary BCH(255,239), GF(256) primitive 0x11d, t=2.
// Linearity lets us correct one or two flipped bits with 192 bytes of
// constant syndrome data. Index zero is the LSB of the last parity byte.
constexpr uint16_t bch_poly = 0x6f63;
constexpr auto single_bit_syndromes()
{
    std::array<uint16_t, packet_size * 8> table{};
    uint16_t state = bch_poly;
    for (auto &s : table) {
        s = state;
        state = shift_bit(state, bch_poly);
    }
    return table;
}
inline constexpr auto syndromes = single_bit_syndromes();

inline void flip(Packet &p, unsigned bit)
{
    p[p.size() - 1 - bit / 8] ^= 1U << (bit % 8);
}

inline bool correct(Packet &p, uint16_t syndrome)
{
    for (unsigned i = 0; i < syndromes.size(); ++i) {
        uint16_t remaining = syndrome ^ syndromes[i];
        if (!remaining) {
            flip(p, i);
            return true;
        }
        for (unsigned j = i + 1; j < syndromes.size(); ++j)
            if (syndromes[j] == remaining) {
                flip(p, i);
                flip(p, j);
                return true;
            }
    }
    return false;
}

inline bool decode(Packet p, Sample &out)
{
    uint16_t syndrome = 0;
    for (uint8_t byte : p)
        syndrome = add_byte(syndrome, byte, bch_poly);
    if (syndrome && !correct(p, syndrome)) return false;

    // The STM32 CRC unit ingests two little-endian words, MSB first.
    uint16_t crc = 0xffff;
    for (unsigned i = 0; i < 8; ++i)
        crc = add_byte(crc, p[i ^ 3], 0x1021);
    if (crc != (p[8] | (p[9] << 8)) || sensor_uid != (p[0] | (p[1] << 8)) || (p[2] & 1))
        return false;

    const unsigned direction = (p[4] << 4) | (p[3] >> 4);
    const unsigned cup_frequency_tenths = ((p[3] & 15) << 7) | (p[2] >> 1);
    out.direction = direction < 3600 ? direction * .1f : NAN;
    out.knots = cup_frequency_tenths * .258f;
    const int x = (p[7] << 4) | (p[6] >> 4);
    const int y = ((p[6] & 15) << 8) | p[5];
    const bool valid_accel = x != 0xfff && y != 0xfff;
    out.ax = valid_accel ? (x >= 2048 ? x - 4096 : x) / 512.0f : NAN;
    out.ay = valid_accel ? (y >= 2048 ? y - 4096 : y) / 512.0f : NAN;
    return true;
}
}
