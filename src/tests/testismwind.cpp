#include "ism_wind.h"
#include <cassert>
#include <cstdio>

int main()
{
    // Live SDRplay capture from UID 0x4328. Exercise the exact byte order of
    // the STM32 CRC, packed accelerometer axes and on-air BCH parity.
    const ism_wind::Packet reference{0x28,0x43,0x00,0x70,0x3e,0xf0,0x01,0xff,0x94,0x97,0x02,0xe1};
    auto check = [](const ism_wind::Packet &packet) {
        ism_wind::Sample s{};
        assert(ism_wind::decode(packet, s));
        assert(std::fabs(s.direction - 99.9f) < .001f);
        assert(s.knots == 0 && s.ax == -.03125f && s.ay == .96875f);
    };
    check(reference);
    for (unsigned i = 0; i < 96; ++i) {
        auto one = reference;
        ism_wind::flip(one, i);
        check(one);
        for (unsigned j = i + 1; j < 96; ++j) {
            auto two = one;
            ism_wind::flip(two, j);
            check(two);
        }
    }
    auto damaged = reference;
    damaged[7] ^= 0x07;
    ism_wind::Sample s{};
    assert(!ism_wind::decode(damaged, s));
    // Additional vectors encoded by the transmitter's BCH reference library.
    assert(ism_wind::decode({0x28,0x43,0xa0,0x70,0xc3,0xff,0x52,0xdd,0xaf,0xa1,0xb2,0xb5}, s));
    assert(std::fabs(s.direction-312.7f)<.001f && std::fabs(s.knots-20.64f)<.001f);
    assert(s.ax == -555/512.0f && s.ay == 767/512.0f);
    assert(ism_wind::decode({0x28,0x43,0x22,0x00,0xfa,0x5b,0xf0,0xff,0xa3,0xa5,0x46,0xc4}, s));
    assert(std::isnan(s.direction) && std::isnan(s.ax) && std::isnan(s.ay));
    // Valid BCH, but incorrect application CRC or a non-wind type.
    assert(!ism_wind::decode({0x28,0x43,0x22,0x20,0x1c,0x41,0xd0,0x04,0x0e,0xa8,0xb3,0xcb}, s));
    assert(!ism_wind::decode({0x28,0x43,0x23,0x20,0x1c,0x41,0xd0,0x04,0x6e,0x10,0x14,0x5e}, s));
    puts("PASS ISM wind: SDR capture, all single/double-bit corrections and corrupt frame rejection");
}
