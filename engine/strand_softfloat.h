// Float compares and float -> int for the controller, worked out on the bits.
//
// The ESP8266 has no float hardware. Add, subtract and multiply are in its ROM, but the compiler's
// routines for comparing two floats and for turning one into an int are linked into flash, where
// code runs through a 16 KB direct-mapped cache. Every "a < b" in an effect's loop is a call to
// one of them, and when its address lands on the cache lines of the loop that calls it, each call
// reads flash again (see STRAND_HOT in strand_engine.cpp). The usermod gives the firmware these
// instead, placed in RAM (strand_softfloat.cpp); this header is the arithmetic, so the host tests
// can check it against the machine's own floats.
//
// They answer as the compiler's routines do (GCC "soft float library routines"):
//   eq   0 when a == b, else nonzero (NaN: nonzero)        ne is the same routine
//   ge   >= 0 when a >= b, NaN: -1                         gt: > 0 when a > b, NaN: -1
//   le   <= 0 when a <= b, NaN: 1                          lt: < 0 when a < b, NaN: 1
//   unord nonzero when either is NaN
//   fix  toward zero; past int32 it is the nearest end, and NaN is the top one (as on the Xtensa)
#pragma once
#include <stdint.h>

// Always inlined: the routines that use them are placed in RAM, and so must their bodies be.
#define STRAND_SF inline __attribute__((always_inline))

namespace strand_sf {

STRAND_SF bool isNan(uint32_t u) { return (u << 1) > 0xFF000000u; }
// a float's bits as an int that orders the same way (-0 and +0 are both 0)
STRAND_SF int32_t key(uint32_t u) { return (int32_t)u < 0 ? (int32_t)(0x80000000u - u) : (int32_t)u; }
// -1, 0 or 1 for two numbers that are not NaN
STRAND_SF int cmp(uint32_t a, uint32_t b) { const int32_t x = key(a), y = key(b); return x < y ? -1 : x > y; }

STRAND_SF int eq(uint32_t a, uint32_t b) { return (isNan(a) || isNan(b)) ? 1 : key(a) != key(b); }
STRAND_SF int ge(uint32_t a, uint32_t b) { return (isNan(a) || isNan(b)) ? -1 : cmp(a, b); }
STRAND_SF int le(uint32_t a, uint32_t b) { return (isNan(a) || isNan(b)) ? 1 : cmp(a, b); }
STRAND_SF int unord(uint32_t a, uint32_t b) { return isNan(a) || isNan(b); }

STRAND_SF int32_t fix(uint32_t a) {
    const uint32_t e = (a >> 23) & 0xFFu;
    if (e < 127u) return 0;                                   // under 1 (zero and the tiny ones too)
    if (e >= 158u) {                                          // 2^31 and up, infinity, NaN
        if (e == 255u && (a << 9)) return 0x7FFFFFFF;
        return (int32_t)a < 0 ? (int32_t)0x80000000u : 0x7FFFFFFF;
    }
    const uint32_t m = (a & 0x7FFFFFu) | 0x800000u;           // the value is m * 2^(e - 150)
    const uint32_t r = e >= 150u ? m << (e - 150u) : m >> (150u - e);
    return (int32_t)a < 0 ? -(int32_t)r : (int32_t)r;
}

} // namespace strand_sf
