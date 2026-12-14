// Checks strand_softfloat.h against this machine's own floats: every pair of a set of awkward
// values, then millions of random bit patterns.
#include "../strand_softfloat.h"
#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>

static float f(uint32_t u) { float x; memcpy(&x, &u, 4); return x; }
static long checks = 0, failed = 0;
static void expect(bool ok, const char* what, uint32_t a, uint32_t b) {
    checks++;
    if (!ok && failed++ < 20) printf("FAILED %s: %08x %08x (%g, %g)\n", what, a, b, (double)f(a), (double)f(b));
}

static void pair(uint32_t a, uint32_t b) {
    const float x = f(a), y = f(b);
    const bool nan = std::isnan(x) || std::isnan(y);
    expect((strand_sf::eq(a, b) == 0) == (x == y), "==", a, b);
    expect((strand_sf::eq(a, b) != 0) == (x != y), "!=", a, b);
    expect((strand_sf::ge(a, b) >= 0) == (x >= y), ">=", a, b);
    expect((strand_sf::ge(a, b) > 0) == (x > y), ">", a, b);
    expect((strand_sf::le(a, b) <= 0) == (x <= y), "<=", a, b);
    expect((strand_sf::le(a, b) < 0) == (x < y), "<", a, b);
    expect((strand_sf::unord(a, b) != 0) == nan, "unordered", a, b);
}

static void one(uint32_t a) {
    const float x = f(a);
    int32_t want;
    if (std::isnan(x)) want = std::numeric_limits<int32_t>::max();
    else if (x >= 2147483648.0f) want = std::numeric_limits<int32_t>::max();
    else if (x <= -2147483648.0f) want = std::numeric_limits<int32_t>::min();
    else want = (int32_t)x;
    expect(strand_sf::fix(a) == want, "to int", a, 0);
}

int main() {
    const uint32_t edge[] = {
        0x00000000u, 0x80000000u, 0x00000001u, 0x80000001u, 0x007FFFFFu, 0x807FFFFFu, 0x00800000u, 0x80800000u,
        0x3F7FFFFFu, 0x3F800000u, 0x3F800001u, 0xBF7FFFFFu, 0xBF800000u, 0xBF800001u, 0x3F000000u, 0xBF000000u,
        0x40000000u, 0xC0000000u, 0x4B000000u, 0x4B7FFFFFu, 0x4B800000u, 0xCB800000u, 0x4EFFFFFFu, 0x4F000000u,
        0xCEFFFFFFu, 0xCF000000u, 0xCF000001u, 0x4F800000u, 0x7F7FFFFFu, 0xFF7FFFFFu, 0x7F800000u, 0xFF800000u,
        0x7F800001u, 0x7FC00000u, 0xFFC00000u, 0xFFFFFFFFu, 0x7FFFFFFFu, 0x3EAAAAABu, 0x42C80000u, 0xC2C80000u,
    };
    const int n = sizeof(edge) / sizeof(edge[0]);
    for (int i = 0; i < n; i++) { one(edge[i]); for (int j = 0; j < n; j++) pair(edge[i], edge[j]); }
    uint32_t s = 0x9E3779B9u;
    auto next = [&s]() { s ^= s << 13; s ^= s >> 17; s ^= s << 5; return s; };
    for (int i = 0; i < 4000000; i++) {
        const uint32_t a = next(), b = next();
        one(a);
        pair(a, b);
        pair(a, a ^ (b & 3u));                    // neighbours and equals
        pair(a, (a & 0x80000000u) | (b >> 1));    // same sign
        pair(a & 0x7FFFFFFFu, b | 0x80000000u);   // opposite signs
        if (!(i & 15)) { pair(a, edge[b % n]); pair(edge[b % n], a); }
    }
    printf("%s: %ld checks, %ld failed\n", failed ? "FAILED" : "PASSED", checks, failed);
    return failed ? 1 : 0;
}
