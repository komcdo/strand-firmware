// Strand effects engine: C++ port of design/review/fx.js. See strand_engine.h.
//
// Porting notes (fx.js -> here):
//  * float, never double. pow/exp/log/sin are fast polynomial versions (relative error ~1e-6);
//    nothing calls libm per pixel except sqrtf when a flame picks a new target.
//  * hash() is bit-exact. Comparisons of a hash against a setting (twinkle's "which bulbs" and
//    burst chances, dissolve) are done on the 32-bit integer against a precomputed threshold,
//    which is exact, and cheaper than converting to float.
//  * Math.random is a xorshift32 PRNG (Engine::rnd), called in the same order as fx.js calls
//    Math.random, so a test can swap the same generator into fx.js and compare frame for frame.
//    Exception: snow keeps only each flake's position; its speed, phase and twinkle rate come
//    from hash(flake, salt) instead of four stored random numbers (saves 12 bytes a flake).
//  * State is sized and allocated once in configure(). Lists that fx.js grows freely (fireworks,
//    eyes, drops, ripples, kernels, glint bursts, lightning) get a capacity from the settings that
//    is far above what they can reach (fx.js's own caps of 200/300/400 are the upper limit).
//  * Some state is stored compactly: trail colors and glint levels as uint16 with dithered
//    rounding (so slow fades still reach zero), flame targets as uint16.
//  * Fireflies keep each light's peak as the 24-bit random number it came from (recomputed exactly
//    when needed), so a firefly is 12 bytes. Embers keep no per-light heat: the heat map is rebuilt
//    each frame from the bed and the sparks (exactly what fx.js's last 1/20 s step wrote), in the
//    output buffer. Wander's smoothed colors and rain's streaks are uint16 with dithered rounding.
//  * Murmuration visits only the lights within reach of each flock (where a > 1e-4), flock by flock,
//    so every light still gets its flocks added in fx.js's order.
//  * Palette color weights (fx.js o.cw) are set up only when uneven, exactly as fx.js decides that, so
//    even weights run the plain code. Weighted random picks (fx.js pickI) are integer thresholds on the
//    32-bit hash or the 24 random bits, worked out in configure() from the weights as integers;
//    seqI's cycle is built as fx.js builds it; aurora and wander find their color band with integer
//    compares. Thresholds and the cycle live in the configure() allocation, only for effects using them.
//  * Twinkle bursts are evaluated per (source, distance) and scattered to both neighbors, instead
//    of per (light, distance, side): same terms, half the work, and with no spread delay each
//    source's twinkle is computed once.
//  * The background (fx.js background()) never calls sin per light. Its colors are a gradient that is
//    straight between color stops, so the color is stepped along the strand with three adds a light and
//    worked out afresh at each stop. Aurora's 17 knots come from three rotations (sin and cos of each
//    wave carried from knot to knot). Lights the effect left fully dark just take the background color
//    and lights at m = 1 are skipped, which is bit for bit what adding it at k * (1 - m) gives.
//  * The simple effects (solid, gradient, static, blends) work in screen values, as fx.js does for
//    them, but keep them as bytes: gradient and static store each light's color (3 bytes a light) and
//    blends its 256-color palette table (768 bytes), rounded to whole screen values, which is half an
//    output step at most (up to 0.0043 of linear light at full brightness). A 257-entry table in flash
//    turns screen values into linear light. Blends eases its lights in integers (screen value * 256,
//    dithered like wander), so it costs no float math per light beyond that table.
//  * Stack (fx.js renderLayers) renders each layer with its own Engine for the lights it covers and
//    puts it over the output. A bottom layer whose lights are one run renders straight into the
//    output; a solid color with no overlay needs no Engine at all.
#define STRAND_SPEC_TABLES
#include "strand_engine.h"
#include <string.h>
#include <stdlib.h>
#include <math.h>

#ifdef STRAND_COUNT_OPS
// Host-only build that counts every float operation, for the ESP8266 cost estimate.
#include "cfloat.h"
typedef strand_count::CFloat F;
#define STRAND_CONV() (strand_count::g_ops.conv++)
#define STRAND_SQRT() (strand_count::g_ops.sqrt++)
static inline float raw(F x) { return x.v; }
#else
typedef float F;
#define STRAND_CONV() ((void)0)
#define STRAND_SQRT() ((void)0)
static inline float raw(F x) { return x; }
#endif

// Where the small helpers that every effect calls for every light go. On the ESP8266 code runs
// from flash through a 16 KB direct-mapped cache, so a helper whose address lands on the same cache
// lines as the loop calling it is read from flash again at every call (measured: Fireflies 3 ms ->
// 7 ms a frame, Twinkle 20 -> 31, from a 288-byte shift elsewhere in the firmware). In RAM they
// can never collide with an effect, wherever a build happens to put things. Inlined copies stay
// with their caller; this only places the out-of-line ones.
#ifndef STRAND_HOT
#if defined(ARDUINO) && defined(ESP8266)
#define STRAND_HOT __attribute__((section(".iram.text.strand")))
#else
#define STRAND_HOT
#endif
#endif

namespace strand { struct HeapPlace {}; }
inline void* operator new(size_t, strand::HeapPlace, void* p) { return p; }
inline void operator delete(void*, strand::HeapPlace, void*) {}

namespace strand {
using namespace spec;

namespace {

// ---------------------------------------------------------------- constants (fx.js H(...))
const Color WHITE = { 1.0f, 0.899384499f, 0.781750679f };     // FFF3E4
const Color BLUEWHITE = { 0.722672462f, 0.812241495f, 1.0f }; // DCE8FF
const Color VIOLET = { 0.592438042f, 0.399293303f, 1.0f };    // C9A8FF
const Color GOLD = { 1.0f, 0.566809714f, 0.0f };              // FFC500
const Color FIRE_RAMP[5] = {
    { 0.0f, 0.0f, 0.0f },
    { 0.259027332f, 0.000992374262f, 0.0f }, // 8A0B00
    { 1.0f, 0.0657538772f, 0.0f },           // FF4A00
    { 1.0f, 0.329729021f, 0.00658495724f },  // FF9A1A
    { 1.0f, 0.75189507f, 0.259027332f },     // FFE08A
};
const Color EMBER_RAMP[5] = { // fx.js EMBER
    { 0.0f, 0.0f, 0.0f },
    { 0.197516426f, 0.00196341611f, 0.000175123976f }, // 7A0F05
    { 1.0f, 0.0429870114f, 0.0f },                      // FF3D00
    { 1.0f, 0.329729021f, 0.00658495724f },             // FF9A1A
    { 1.0f, 0.804559112f, 0.358653903f },               // FFE7A0
};
// fx.js quadwave8 (FastLED), integers
STRAND_HOT inline uint8_t quadwave8(uint32_t x) {
    x &= 255;
    uint32_t t = (x & 128) ? 255 - x : x;
    t = (t << 1) & 255;
    uint32_t j = (t & 128) ? 255 - t : t;
    uint32_t q = ((j * (j + 1)) >> 8) << 1;
    if (t & 128) q = 255 - q;
    return (uint8_t)(q & 255);
}
// wander, embers and murmuration run their random walks in fixed 1/20 s steps
const float WALK_STEP = 0.05f;
const float WALK_D = 0.833333333f; // fx.js d = step / .06
const float PI_F = 3.14159265f, TWO_PI_F = 6.28318531f;

// ---------------------------------------------------------------- float helpers
STRAND_HOT inline uint32_t bitsOf(F x) { float f = raw(x); uint32_t u; memcpy(&u, &f, 4); return u; }
STRAND_HOT inline F fromBits(uint32_t u) { float f; memcpy(&f, &u, 4); return F(f); }
STRAND_HOT inline F fmaxF(F a, F b) { return a > b ? a : b; }
STRAND_HOT inline F fminF(F a, F b) { return a < b ? a : b; }
STRAND_HOT inline F fabsF(F a) { return a < 0.0f ? -a : a; }
STRAND_HOT inline F clampF(F x, F a, F b) { return fminF(b, fmaxF(a, x)); }
// Math.floor, saturating to +-2e9
STRAND_HOT inline int32_t ifloor(F x) {
    if (x >= 2.0e9f) return 2000000000;
    if (x <= -2.0e9f) return -2000000000;
    STRAND_CONV();
    int32_t i = (int32_t)raw(x);
    return F(i) > x ? i - 1 : i;
}
STRAND_HOT inline int32_t iround(F x) { return ifloor(x + 0.5f); } // Math.round
STRAND_HOT inline uint16_t u16(F x) { int32_t i = ifloor(x); return (uint16_t)(i < 0 ? 0 : i > 65535 ? 65535 : i); }
STRAND_HOT inline int32_t imod(int32_t a, int32_t m) { int32_t r = a % m; return r < 0 ? r + m : r; }
// fx.js mod() for floats
STRAND_HOT inline F fmodF(F a, F m) {
    if (m == 0.0f) return F(0.0f);
    F r = a - m * F(ifloor(a / m));
    if (r < 0.0f) r += m;
    if (r >= m) r -= m;
    return r;
}

// 2^x, relative error ~2e-7
STRAND_HOT inline F fexp2(F x) {
    if (x < -125.0f) return F(0.0f);
    if (x > 127.0f) x = F(127.0f);
    int32_t i = ifloor(x);
    F f = x - F(i);
    F p = 0.999999881f + f * (0.693154633f + f * (0.240140766f + f * (0.0558632836f + f * (0.00894621573f + f * 0.0018951071f))));
    return fromBits(bitsOf(p) + ((uint32_t)i << 23));
}
// log2(x) for x > 0, absolute error ~6e-7
STRAND_HOT inline F flog2(F x) {
    uint32_t b = bitsOf(x);
    int32_t e = (int32_t)(b >> 23) - 127;
    uint32_t mb = (b & 0x7FFFFFu) | 0x3F800000u;
    if (mb > 0x3FB504F3u) { mb -= 0x00800000u; e++; } // mantissa into [sqrt(.5), sqrt(2))
    F u = fromBits(mb) - 1.0f;
    F p = 1.44269645f + u * (-0.721364021f + u * (0.480629146f + u * (-0.359350652f + u * (0.295633614f + u * (-0.269506276f + u * 0.172128737f)))));
    return F(e) + u * p;
}
// x ** y for x >= 0 (0 ** 0 = 1, like JS)
STRAND_HOT inline F fpow(F x, F y) {
    if (y == 0.0f) return F(1.0f);
    if (x <= 0.0f) return F(0.0f);
    return fexp2(y * flog2(x));
}
// x ** y with the common exponents done exactly
STRAND_HOT inline F fpowc(F x, F y) {
    if (y == 1.0f) return x;
    if (y == 2.0f) return x * x;
    return fpow(x, y);
}
// x ** y1 and x ** y2 sharing one log2 (flames, warm fades)
STRAND_HOT inline void fpow2(F x, F y1, F y2, F& o1, F& o2) {
    if (x <= 0.0f) { o1 = y1 == 0.0f ? F(1.0f) : F(0.0f); o2 = y2 == 0.0f ? F(1.0f) : F(0.0f); return; }
    F l = flog2(x);
    o1 = fexp2(y1 * l); o2 = fexp2(y2 * l);
}
STRAND_HOT inline F fexp(F x) { return fexp2(x * 1.44269504f); }
STRAND_HOT inline F fsqrt(F x) { STRAND_SQRT(); return F(sqrtf(raw(x))); }
// sin(x), absolute error ~1e-7 plus range reduction (good for |x| up to ~1e5)
STRAND_HOT inline F fsin(F x) {
    int32_t k = iround(x * 0.159154943f);
    F fk = F(k);
    F r = x - fk * 6.28125f - fk * 0.00193530717f;
    if (r > 1.57079633f) r = PI_F - r;
    else if (r < -1.57079633f) r = -PI_F - r;
    F r2 = r * r;
    return r * (1.0f + r2 * (-0.166666667f + r2 * (0.00833333333f + r2 * (-0.000198412698f + r2 * (2.75573192e-6f + r2 * -2.50521084e-8f)))));
}
STRAND_HOT inline F perc(F w) { return fpow(w, F(2.2f)); }
STRAND_HOT inline F ease(F x, uint8_t shape) {
    return shape == OPT_smooth ? x * x * (3.0f - 2.0f * x) : shape == OPT_late ? x * x : shape == OPT_early ? 1.0f - (1.0f - x) * (1.0f - x) : x;
}

// ---------------------------------------------------------------- hash (bit-exact with fx.js)
STRAND_HOT inline uint32_t hash32(int32_t a, int32_t b) {
    uint32_t h = (uint32_t)a * 374761393u + (uint32_t)b * 668265263u;
    h = (h ^ (h >> 13)) * 1274126177u;
    return h ^ (h >> 16);
}
// hash() as a float in [0, 1) (24 bits)
STRAND_HOT inline F hashF(int32_t a, int32_t b) { return F((int32_t)(hash32(a, b) >> 8)) * 5.96046448e-8f; }
// thresholds: (h < thrLess(x)) == (h / 2^32 < x), (h < thrLE(x)) == (h / 2^32 <= x), exact
inline uint64_t thrLess(float x) {
    if (!(x > 0.0f)) return 0;
    if (x >= 1.0f) return 1ull << 32;
    float T = x * 4294967296.0f; // exact (power of two scale)
    uint64_t f = (uint64_t)T;
    return (float)f < T ? f + 1 : f;
}
inline uint64_t thrLE(float x) {
    if (x < 0.0f) return 0;
    if (x >= 1.0f) return 1ull << 32;
    float T = x * 4294967296.0f;
    return (uint64_t)T + 1; // floor(T) + 1
}
// exact threshold for h / 2^32 < r * r (fx.js squares in double, exactly)
inline uint64_t thrLessSq(float r) {
    if (!(r > 0.0f)) return 0;
    if (r >= 1.0f) return 1ull << 32;
    uint32_t b; memcpy(&b, &r, 4);
    int32_t e = (int32_t)(b >> 23) - 127 - 23; // r = M * 2^e
    uint64_t M = (b >> 23) ? ((b & 0x7FFFFFu) | 0x800000u) : (b & 0x7FFFFFu);
    if (!(b >> 23)) e = -126 - 23;
    uint64_t M2 = M * M; // r^2 = M2 * 2^(2e), so r^2 * 2^32 = M2 * 2^(2e + 32)
    int32_t s = 2 * e + 32;
    if (s >= 0) return M2 << s; // can't happen for r < 1, kept for completeness
    if (-s >= 64) return 1;      // tiny but positive: h < 1 only for h == 0
    uint64_t q = M2 >> (-s);
    return (q << (-s)) == M2 ? q : q + 1; // ceil
}
STRAND_HOT inline uint32_t pickIdx(uint32_t h, uint32_t len) { return (uint32_t)(((uint64_t)h * len) >> 32); } // floor(h / 2^32 * len)

// ---------------------------------------------------------------- palette weights (fx.js pickI, bandPos, compile)
// fx.js pickI with uneven weights: the k it walks to is the number of cumulative weights S_1..S_{L-1}
// with r * T >= S_j, so for r = h / 2^32 it is the number of thresholds ceil(S_j * 2^32 / T) that h
// reaches. configure() works those out in integers, so a pick is a few integer compares.
STRAND_HOT inline uint8_t pickThr(const uint32_t* thr, uint8_t L, uint32_t h) {
    uint8_t k = 0;
    while (k + 1 < L && h >= thr[k]) k++;
    return k;
}
// a * b >= c * 2^32, exactly, for b and c below 2^44 (pickNot's weighted walk)
inline bool mulGE(uint32_t a, uint64_t b, uint64_t c) {
    const uint64_t hi = (uint64_t)a * (b >> 32), lo = (uint64_t)a * (b & 0xFFFFFFFFu); // a * b = hi * 2^32 + lo
    if (c <= hi) return true;
    const uint64_t d = c - hi; // compare lo with d * 2^32
    return d < (1ull << 32) && lo >= (d << 32);
}
// A positive float as mantissa (24 bits) and biased exponent.
inline void splitF(float x, uint32_t& m, int32_t& e) { uint32_t b; memcpy(&b, &x, 4); e = (int32_t)(b >> 23); m = (b & 0x7FFFFFu) | 0x800000u; }
// fx.js's evenness test |x - w0| > 1e-6 * w0, done exactly (x, w0 positive normal floats)
inline bool weightDiffers(float x, float w0) {
    uint32_t mx, m0; int32_t ex, e0;
    splitF(x, mx, ex); splitF(w0, m0, e0);
    if (ex - e0 > 1 || e0 - ex > 1) return true; // more than 2x apart
    const int32_t e = ex < e0 ? ex : e0;
    const uint64_t A = (uint64_t)mx << (ex - e), B = (uint64_t)m0 << (e0 - e);
    return (A > B ? A - B : B - A) * 1000000u > B;
}
// fx.js bandPosW over a precomputed table: f (0..1) -> k + fraction toward color k + 1. Each color's
// band is as wide as its weight; it holds, then blends into the next over the smaller of the two bands.
// Band ends are compared as int32 bits (same order as the floats for f >= 0, and a -0 f sorts first),
// so finding the band costs no soft-float compares.
struct Bands {
    // band k ends at hi[k]; it blends into k + 1 from bs[k], at slope inv[k] (in f)
    int32_t hi[STRAND_MAX_COLORS]; F bs[STRAND_MAX_COLORS], inv[STRAND_MAX_COLORS];
    int L;
    void init(const float* w, int n, F tot) {
        L = n;
        const F invT = 1.0f / tot;
        F S = 0.0f;
        for (int k = 0; k < n; k++) {
            const F m = fminF(F(w[k]), F(w[k + 1 < n ? k + 1 : 0])); // fx.js Math.min(w[k], w[(k + 1) % L])
            S = S + F(w[k]); hi[k] = (int32_t)bitsOf(S * invT); bs[k] = (S - m) * invT; inv[k] = tot / m;
        }
    }
    // fx.js's pos as its whole part k and fraction (a fraction of 1 is fx.js's k + 1 with fraction 0)
    STRAND_HOT void at(F f, int32_t& k, F& frac) const {
        const int32_t fb = (int32_t)bitsOf(f);
        k = 0;
        while (k < L - 1 && fb >= hi[k]) k++;
        frac = clampF((f - bs[k]) * inv[k], F(0.0f), F(1.0f));
    }
};

// ---------------------------------------------------------------- colors
struct V3 { F r, g, b; };
STRAND_HOT inline V3 v3(F r, F g, F b) { V3 x; x.r = r; x.g = g; x.b = b; return x; }
STRAND_HOT inline V3 ld(const Color& c) { return v3(F(c.r), F(c.g), F(c.b)); }
STRAND_HOT inline V3 scale3(const V3& c, F k) { return v3(c.r * k, c.g * k, c.b * k); }
STRAND_HOT inline V3 mix3(const V3& a, const V3& b, F t) { return v3(a.r + (b.r - a.r) * t, a.g + (b.g - a.g) * t, a.b + (b.b - a.b) * t); }
STRAND_HOT inline void add(Color* v, int n, int i, const V3& c, F k) {
    if (i < 0 || i >= n) return;
    v[i].r = raw(F(v[i].r) + c.r * k); v[i].g = raw(F(v[i].g) + c.g * k); v[i].b = raw(F(v[i].b) + c.b * k);
}
STRAND_HOT inline void add1(Color* v, int n, int i, const V3& c) { // add(v, i, c, 1)
    if (i < 0 || i >= n) return;
    v[i].r = raw(F(v[i].r) + c.r); v[i].g = raw(F(v[i].g) + c.g); v[i].b = raw(F(v[i].b) + c.b);
}
STRAND_HOT inline void add3(Color* v, int n, int i, F r, F g, F b) {
    if (i < 0 || i >= n) return;
    v[i].r = raw(F(v[i].r) + r); v[i].g = raw(F(v[i].g) + g); v[i].b = raw(F(v[i].b) + b);
}
STRAND_HOT inline void addF(Color* v, int n, F x, const V3& c, F k) {
    int32_t i = ifloor(x);
    F f = x - F(i);
    add(v, n, i, c, k * (1.0f - f));
    add(v, n, i + 1, c, k * f);
}
STRAND_HOT inline void addW(Color* v, int n, F x, const V3& c, F k, int32_t w) {
    if (w <= 1) { addF(v, n, x, c, k); return; }
    F invW = 1.0f / F(w);
    for (int32_t j = 0; j < w; j++) addF(v, n, x - F(j), c, k * (1.0f - F(j) * invW * 0.5f));
}
// fx.js addFlame with exponents e1 = 1 + red, e2 = 1 + red * 2.3
STRAND_HOT inline void addFlame(Color* v, int n, int i, const V3& c, F b, F e1, F e2) {
    F p1, p2; fpow2(b, e1, e2, p1, p2);
    add3(v, n, i, c.r * b, c.g * p1, c.b * p2);
}

// ---------------------------------------------------------------- parsing
int hexVal(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}
// a plain decimal number ("0.4", ".55", "1e-1"), without strtod (which drags in double)
bool parseNum(const char* s, size_t len, float& out) {
    size_t i = 0;
    bool neg = false;
    if (i < len && (s[i] == '+' || s[i] == '-')) neg = s[i++] == '-';
    uint32_t mant = 0; int32_t exp10 = 0, digits = 0;
    for (; i < len && s[i] >= '0' && s[i] <= '9'; i++, digits++) { if (mant < 100000000u) mant = mant * 10 + (uint32_t)(s[i] - '0'); else exp10++; }
    if (i < len && s[i] == '.') {
        i++;
        for (; i < len && s[i] >= '0' && s[i] <= '9'; i++, digits++) if (mant < 100000000u) { mant = mant * 10 + (uint32_t)(s[i] - '0'); exp10--; }
    }
    if (!digits) return false;
    if (i < len && (s[i] == 'e' || s[i] == 'E')) {
        i++;
        bool en = false; int32_t ev = 0, ed = 0;
        if (i < len && (s[i] == '+' || s[i] == '-')) en = s[i++] == '-';
        for (; i < len && s[i] >= '0' && s[i] <= '9'; i++, ed++) if (ev < 100) ev = ev * 10 + (s[i] - '0');
        if (!ed) return false;
        exp10 += en ? -ev : ev;
    }
    float v = (float)mant;
    // powers of ten up to 1e10 are exact in float, so one division/multiply rounds correctly
    while (exp10 > 0) { int32_t k = exp10 > 10 ? 10 : exp10; float p = 1.0f; for (int32_t j = 0; j < k; j++) p *= 10.0f; v *= p; exp10 -= k; }
    while (exp10 < 0) { int32_t k = -exp10 > 10 ? 10 : -exp10; float p = 1.0f; for (int32_t j = 0; j < k; j++) p *= 10.0f; v /= p; exp10 += k; }
    out = neg ? -v : v;
    return true;
}

int findHash(const uint32_t* tbl, int n, uint32_t h) {
    for (int i = 0; i < n; i++) if (tbl[i] == h) return i;
    return -1;
}
// The row for a key: the effect's spec first, then the overlay's, then the background's (fx.js compile order).
bool findRow(uint8_t fx, uint8_t over, uint8_t key, Row& out) {
    uint32_t ranges[3][2] = { { FX_ROWS[fx], FX_ROWS[fx + 1] }, { OVER_ROWS[over], OVER_ROWS[over + 1] }, { BG_ROWS[0], BG_ROWS[1] } };
    for (int r = 0; r < 3; r++)
        for (uint32_t i = ranges[r][0]; i < ranges[r][1]; i++) {
            uint32_t meta = ROWS[i].meta;
            if ((meta & 0xFF) == key) { out.meta = meta; out.def = ROWS[i].def; out.min = ROWS[i].min; out.max = ROWS[i].max; return true; }
        }
    return false;
}

// ---------------------------------------------------------------- pattern expansion (fx.js buildPattern)
// Streams the pattern one light at a time, so spread's one-block-per-color pattern never has to be stored.
struct PatGen {
    const Color* cols; const uint8_t* flags; const uint16_t* counts; uint16_t uniform;
    uint8_t G; int32_t k, gap; uint8_t shape;
    uint8_t a, seg, type; uint16_t j;
    void init(const Color* c, const uint8_t* f, const uint16_t* n, uint16_t u, uint8_t g, int32_t fadeLen, int32_t darkGap, uint8_t sh) {
        cols = c; flags = f; counts = n; uniform = u; G = g; k = fadeLen; gap = darkGap; shape = sh;
        a = 0; seg = 0; j = 0; plan();
    }
    uint16_t count(uint8_t i) const { return counts ? counts[i] : uniform; }
    bool off(uint8_t i) const { return (flags[i] & COLOR_OFF) != 0; }
    void plan() {
        if (a >= G) return;
        bool ao = off(a), bo = off((uint8_t)((a + 1) % G));
        type = ao && bo ? 0 : ao || bo ? 1 : gap > 0 ? 2 : G > 1 ? 3 : 0;
    }
    uint32_t extra() const { return type == 1 || type == 3 ? (uint32_t)k : type == 2 ? (uint32_t)(2 * k + gap) : 0; }
    F step(uint16_t jj) const { return ease(F((int32_t)jj + 1) / F(k + 1), shape); }
    STRAND_HOT bool next(V3& c, uint8_t& fl) {
        for (;;) {
            if (a >= G) return false;
            uint8_t b = (uint8_t)((a + 1) % G);
            switch (seg) {
            case 0:
                if (j < count(a)) { j++; c = ld(cols[a]); fl = flags[a]; if (fl & COLOR_OFF) c = v3(0.0f, 0.0f, 0.0f); return true; }
                seg = 1; j = 0; continue;
            case 1:
                if (type != 0 && (int32_t)j < k) {
                    F s = step(j++); fl = 0;
                    if (type == 1) c = off(a) ? scale3(ld(cols[b]), perc(s)) : scale3(ld(cols[a]), perc(1.0f - s));
                    else if (type == 2) c = scale3(ld(cols[a]), perc(1.0f - s));
                    else c = mix3(ld(cols[a]), ld(cols[b]), s);
                    return true;
                }
                seg = 2; j = 0; continue;
            case 2:
                if (type == 2 && (int32_t)j < gap) { j++; c = v3(0.0f, 0.0f, 0.0f); fl = COLOR_OFF; return true; }
                seg = 3; j = 0; continue;
            default:
                if (type == 2 && (int32_t)j < k) { F s = step(j++); c = scale3(ld(cols[b]), perc(s)); fl = 0; return true; }
                a++; seg = 0; j = 0; plan(); continue;
            }
        }
    }
    // total length and whether any light flickers, from the current (initial) state
    uint32_t length(bool& flicker) {
        uint32_t L = 0; flicker = false;
        for (a = 0; a < G; a++) { plan(); L += count(a) + extra(); if (flags[a] & COLOR_FLICKER) flicker = true; }
        a = 0; seg = 0; j = 0; plan();
        return L;
    }
};

// ---------------------------------------------------------------- simple effects: the palette as a table (fx.js paletteLut)
// screen byte (and 256, the same as 255) -> linear light, (k / 255) ^ 2.2 as float bits
const uint32_t GAMMA_LIN[257] STRAND_FLASH = {
    0x00000000u, 0x36AA5B8Bu, 0x37C3B082u, 0x386EBF48u, 0x38E0C9C7u, 0x3937A17Cu, 0x39891FCFu, 0x39C07C32u,
    0x3A011B5Fu, 0x3A274BBAu, 0x3A52EFB8u, 0x3A82128Eu, 0x3A9D83B0u, 0x3ABBD804u, 0x3ADD1B7Cu, 0x3B00ACA8u,
    0x3B144E0Eu, 0x3B2976F4u, 0x3B402C23u, 0x3B58722Au, 0x3B724D63u, 0x3B86E0FFu, 0x3B9569FFu, 0x3BA4C3A1u,
    0x3BB4EFC1u, 0x3BC5F02Cu, 0x3BD7C6A0u, 0x3BEA74CDu, 0x3BFDFC55u, 0x3C092F67u, 0x3C13CEE1u, 0x3C1EDD5Au,
    0x3C2A5B8Bu, 0x3C364A2Cu, 0x3C42A9EEu, 0x3C4F7B7Eu, 0x3C5CBF86u, 0x3C6A76ABu, 0x3C78A190u, 0x3C83A069u,
    0x3C8B2A87u, 0x3C92EF6Du, 0x3C9AEF67u, 0x3CA32ABCu, 0x3CABA1B5u, 0x3CB45499u, 0x3CBD43ABu, 0x3CC66F31u,
    0x3CCFD76Du, 0x3CD97CA0u, 0x3CE35F0Au, 0x3CED7EEDu, 0x3CF7DC85u, 0x3D013C08u, 0x3D06A8E6u, 0x3D0C34F9u,
    0x3D11E060u, 0x3D17AB36u, 0x3D1D9599u, 0x3D239FA5u, 0x3D29C975u, 0x3D301326u, 0x3D367CD1u, 0x3D3D0692u,
    0x3D43B082u, 0x3D4A7ABDu, 0x3D51655Bu, 0x3D587076u, 0x3D5F9C27u, 0x3D66E887u, 0x3D6E55AEu, 0x3D75E3B4u,
    0x3D7D92B1u, 0x3D82B15Fu, 0x3D86A9F8u, 0x3D8AB331u, 0x3D8ECD13u, 0x3D92F7ABu, 0x3D973303u, 0x3D9B7F27u,
    0x3D9FDC22u, 0x3DA449FFu, 0x3DA8C8C7u, 0x3DAD5887u, 0x3DB1F949u, 0x3DB6AB16u, 0x3DBB6DF9u, 0x3DC041FEu,
    0x3DC5272Cu, 0x3DCA1D90u, 0x3DCF2532u, 0x3DD43E1Du, 0x3DD9685Au, 0x3DDEA3F4u, 0x3DE3F0F3u, 0x3DE94F61u,
    0x3DEEBF48u, 0x3DF440B1u, 0x3DF9D3A5u, 0x3DFF782Eu, 0x3E02972Bu, 0x3E057B11u, 0x3E0867D0u, 0x3E0B5D6Bu,
    0x3E0E5BE7u, 0x3E116348u, 0x3E147393u, 0x3E178CCBu, 0x3E1AAEF6u, 0x3E1DDA17u, 0x3E210E33u, 0x3E244B4Eu,
    0x3E27916Cu, 0x3E2AE091u, 0x3E2E38C1u, 0x3E319A01u, 0x3E350454u, 0x3E3877BFu, 0x3E3BF445u, 0x3E3F79EAu,
    0x3E4308B3u, 0x3E46A0A4u, 0x3E4A41BFu, 0x3E4DEC0Au, 0x3E519F88u, 0x3E555C3Cu, 0x3E59222Bu, 0x3E5CF158u,
    0x3E60C9C7u, 0x3E64AB7Cu, 0x3E68967Au, 0x3E6C8AC6u, 0x3E708862u, 0x3E748F53u, 0x3E789F9Bu, 0x3E7CB940u,
    0x3E806E22u, 0x3E828455u, 0x3E849F3Bu, 0x3E86BED6u, 0x3E88E328u, 0x3E8B0C32u, 0x3E8D39F6u, 0x3E8F6C76u,
    0x3E91A3B3u, 0x3E93DFB0u, 0x3E96206Du, 0x3E9865EDu, 0x3E9AB031u, 0x3E9CFF3Bu, 0x3E9F530Du, 0x3EA1ABA8u,
    0x3EA4090Du, 0x3EA66B3Fu, 0x3EA8D23Eu, 0x3EAB3E0Eu, 0x3EADAEAEu, 0x3EB02422u, 0x3EB29E69u, 0x3EB51D87u,
    0x3EB7A17Cu, 0x3EBA2A4Au, 0x3EBCB7F3u, 0x3EBF4A78u, 0x3EC1E1DBu, 0x3EC47E1Cu, 0x3EC71F3Fu, 0x3EC9C543u,
    0x3ECC702Cu, 0x3ECF1FFAu, 0x3ED1D4AEu, 0x3ED48E4Au, 0x3ED74CD1u, 0x3EDA1042u, 0x3EDCD8A0u, 0x3EDFA5ECu,
    0x3EE27827u, 0x3EE54F54u, 0x3EE82B72u, 0x3EEB0C85u, 0x3EEDF28Du, 0x3EF0DD8Bu, 0x3EF3CD82u, 0x3EF6C272u,
    0x3EF9BC5Cu, 0x3EFCBB43u, 0x3EFFBF28u, 0x3F016406u, 0x3F02EAF8u, 0x3F04746Bu, 0x3F06005Fu, 0x3F078ED5u,
    0x3F091FCFu, 0x3F0AB34Cu, 0x3F0C494Du, 0x3F0DE1D4u, 0x3F0F7CDFu, 0x3F111A71u, 0x3F12BA8Au, 0x3F145D2Bu,
    0x3F160253u, 0x3F17AA05u, 0x3F195440u, 0x3F1B0105u, 0x3F1CB055u, 0x3F1E6230u, 0x3F201697u, 0x3F21CD8Cu,
    0x3F23870Du, 0x3F25431Cu, 0x3F2701BAu, 0x3F28C2E7u, 0x3F2A86A4u, 0x3F2C4CF2u, 0x3F2E15D0u, 0x3F2FE140u,
    0x3F31AF43u, 0x3F337FD8u, 0x3F355301u, 0x3F3728BEu, 0x3F390110u, 0x3F3ADBF7u, 0x3F3CB974u, 0x3F3E9988u,
    0x3F407C32u, 0x3F426175u, 0x3F44494Fu, 0x3F4633C3u, 0x3F4820D0u, 0x3F4A1077u, 0x3F4C02B9u, 0x3F4DF796u,
    0x3F4FEF0Fu, 0x3F51E924u, 0x3F53E5D6u, 0x3F55E526u, 0x3F57E714u, 0x3F59EBA1u, 0x3F5BF2CDu, 0x3F5DFC98u,
    0x3F600904u, 0x3F621811u, 0x3F6429C0u, 0x3F663E10u, 0x3F685503u, 0x3F6A6E9Au, 0x3F6C8AD4u, 0x3F6EA9B2u,
    0x3F70CB35u, 0x3F72EF5Eu, 0x3F75162Cu, 0x3F773FA1u, 0x3F796BBDu, 0x3F7B9A80u, 0x3F7DCBECu, 0x3F800000u,
    0x3F800000u,
};
STRAND_HOT inline F gammaLin(uint32_t k) { return fromBits(GAMMA_LIN[k]); }
// a screen value * 256 (0..65280) -> linear light, straight between table entries
STRAND_HOT inline F gammaLin16(uint32_t q) {
    const uint32_t hi = q >> 8, lo = q & 255u;
    const F a = gammaLin(hi);
    return lo ? a + (gammaLin(hi + 1) - a) * (F((int32_t)lo) * 0.00390625f) : a;
}
STRAND_HOT inline F toScr1(F x) { return x > 0.0f ? 255.0f * fpow(x, F(0.454545455f)) : F(0.0f); }
STRAND_HOT inline V3 toScr(const Color& c) { return v3(toScr1(F(c.r)), toScr1(F(c.g)), toScr1(F(c.b))); } // fx.js toScr
STRAND_HOT inline uint8_t scrByte(F x) { const int32_t i = iround(x); return (uint8_t)(i < 0 ? 0 : i > 255 ? 255 : i); }
STRAND_HOT inline bool finite(float x) { return x == x && x < 3.0e38f && x > -3.0e38f; }
const float SPREAD = 0.06f; // fx.js SPREAD
// The palette as 256 screen colors: each color a peak at its position that fades into the fill over
// its spread, or with no fill a straight blend from each color to the next in position order.
struct PalTable {
    V3 C[STRAND_MAX_COLORS], fill;
    F pos[STRAND_MAX_COLORS], inv[STRAND_MAX_COLORS]; // inv: 1 / max(.004, spread)
    uint8_t by[STRAND_MAX_COLORS];                    // the colors in position order
    int L; bool hasFill;
    void init(const Color* c, int n, const Config& cfg, bool withFill, const Color& fillC) {
        L = n; hasFill = withFill;
        if (withFill) fill = toScr(fillC);
        for (int j = 0; j < n; j++) {
            C[j] = toScr(c[j]);
            pos[j] = cfg.nPos == n ? clampF(F(finite(cfg.pos[j]) ? cfg.pos[j] : 0.0f), F(0.0f), F(1.0f)) : (F(j) + 0.5f) / F(n);
            const F sp = cfg.nW == n ? F(finite(cfg.w[j]) ? cfg.w[j] : 0.0f) : F(SPREAD);
            inv[j] = 1.0f / fmaxF(F(0.004f), sp);
            int k = j; // insertion sort by position, earlier colors first among equals
            while (k > 0 && pos[by[k - 1]] > pos[j]) { by[k] = by[k - 1]; k--; }
            by[k] = (uint8_t)j;
        }
    }
    V3 at(int i) const {
        if (!hasFill) {
            const F x = F(i) / 255.0f;
            int nx = 0;
            while (nx < L && !(pos[by[nx]] >= x)) nx++;
            if (nx == L) return C[by[L - 1]];
            if (nx == 0) return C[by[0]];
            const int a = by[nx - 1], z = by[nx];
            const F span = pos[z] - pos[a];
            return mix3(C[a], C[z], span <= 0.0f ? F(1.0f) : (x - pos[a]) / span);
        }
        const F x = F(i) * 0.00390625f;
        F ws = 0.0f; V3 acc = v3(0.0f, 0.0f, 0.0f);
        for (int j = 0; j < L; j++) {
            const F d0 = fabsF(x - pos[j]), w = 1.0f - fminF(d0, 1.0f - d0) * inv[j];
            if (w > 0.0f) { ws = ws + w; acc.r = acc.r + w * C[j].r; acc.g = acc.g + w * C[j].g; acc.b = acc.b + w * C[j].b; }
        }
        if (ws <= 1.0f) { const F k = 1.0f - ws; return v3(fill.r * k + acc.r, fill.g * k + acc.g, fill.b * k + acc.b); }
        const F k = 1.0f / ws;
        return scale3(acc, k);
    }
};

inline size_t align4(size_t x) { return (x + 3) & ~(size_t)3; }

} // namespace

// ---------------------------------------------------------------- list entries
struct Engine::Particle { float a, b; uint8_t c, c2; };            // burst (x, t0), ripple (x, t0), popcorn (x, v)
struct Engine::Eye { float t0, life, p; int16_t x; uint8_t c; };
struct Engine::Drop { float t0; uint8_t c; };
struct Engine::GlintBurst { float t0; int16_t i; uint8_t reach; int8_t way; uint8_t c; };
struct Engine::Flash { float t0, d, k; int16_t a, b; };
// fireflies: m = bits 0-23 the Math.random() that set the peak (pk = 1 - peakVar * r), 24-25 state, 26-29 color
struct Engine::Firefly { float b, r; uint32_t m; };
struct Engine::Mote { float x, u, h; }; // embers spark (x, u, h), murmuration flock (p, u, w)

template <class T> static void pushKeepNewest(T* list, uint16_t& n, uint16_t cap, const T& x) {
    if (!cap) return;
    if (n >= cap) { memmove(list, list + 1, sizeof(T) * (cap - 1)); n = cap - 1; }
    list[n++] = x;
}

// ---------------------------------------------------------------- colors and config
bool parseColor(const char* s, Color& out, uint8_t& flags) {
    flags = 0; out.r = out.g = out.b = 0.0f;
    if (!s || !*s || !strcmp(s, "off")) { flags = COLOR_OFF; return true; }
    if (*s == '#') s++;
    size_t len = strlen(s);
    if (len && s[len - 1] == '!') { flags |= COLOR_FLICKER; len--; }
    size_t star = len;
    for (size_t i = 0; i < len; i++) if (s[i] == '*') { star = i; break; }
    float k = 1.0f;
    if (star < len) {
        size_t e = star + 1;
        while (e < len && s[e] != '*') e++;
        if (!parseNum(s + star + 1, e - star - 1, k)) return false;
    }
    float ch[3];
    for (int c = 0; c < 3; c++) {
        int v = 0, digits = 0;
        for (size_t j = (size_t)c * 2; j < (size_t)c * 2 + 2 && j < star; j++) { int d = hexVal(s[j]); if (d < 0) break; v = v * 16 + d; digits++; }
        if (!digits) return false;
        ch[c] = raw(perc(F((int32_t)v) / 255.0f) * F(k));
    }
    out.r = ch[0]; out.g = ch[1]; out.b = ch[2];
    return true;
}

void Config::clear() {
    fx = FX_none; over = OVER_none;
    memset(val, 0, sizeof(val)); memset(isSet, 0, sizeof(isSet));
    nC = nSeq = nGlint = nW = nBg = nPos = 0; hasBase = false; baseFlags = 0; speed = 1.0f;
    base.r = base.g = base.b = 0.0f;
}
bool Config::setFx(const char* name) { int i = findHash(FX_HASH, FX_COUNT, nameHash(name)); if (i < 0) return false; fx = (uint8_t)i; return true; }
bool Config::setOverlay(const char* name) { int i = findHash(OVER_HASH, OVER_COUNT, nameHash(name)); if (i < 0) return false; over = (uint8_t)i; return true; }
void Config::set(uint8_t key, float v) { if (key >= K_COUNT) return; val[key] = v; isSet[key >> 3] |= (uint8_t)(1u << (key & 7)); }
bool Config::setNumber(const char* key, float v) {
    int k = findHash(KEY_HASH, K_COUNT, nameHash(key));
    if (k < 0 || v != v) return false;
    set((uint8_t)k, v);
    return true;
}
bool Config::setBool(const char* key, bool v) { return setNumber(key, v ? 1.0f : 0.0f); }
bool Config::setString(const char* key, const char* v) {
    int k = findHash(KEY_HASH, K_COUNT, nameHash(key));
    if (k < 0) return false;
    int o = findHash(OPT_HASH, OPT_COUNT, nameHash(v));
    // fx.js keeps unknown strings too; they match no branch, which OPT_UNKNOWN reproduces
    set((uint8_t)k, (float)(o < 0 ? OPT_UNKNOWN : o));
    return o >= 0;
}
bool Config::addColor(const char* hex) {
    if (nC >= STRAND_MAX_COLORS) return false;
    if (!parseColor(hex, C[nC], cFlags[nC])) return false;
    nC++;
    return true;
}
bool Config::addPatternStep(const char* hex, float count) {
    if (nSeq >= STRAND_MAX_STEPS) return false;
    if (!parseColor(hex, seqC[nSeq], seqFlags[nSeq])) return false;
    int32_t c = count != count ? 1 : iround(F(count)); // fx.js Math.max(1, Math.round(n))
    seqN[nSeq] = (uint16_t)(c < 1 ? 1 : c > STRAND_MAX_PATTERN ? STRAND_MAX_PATTERN : c);
    nSeq++;
    return true;
}
bool Config::setBase(const char* hex) {
    if (!parseColor(hex, base, baseFlags)) return false;
    hasBase = !(baseFlags & COLOR_OFF);
    return true;
}
bool Config::addBackground(const char* hex) {
    if (nBg >= STRAND_MAX_BG) return false;
    uint8_t f;
    if (!parseColor(hex, bg[nBg], f)) return false;
    if (!(f & COLOR_OFF)) nBg++;
    return true;
}
bool Config::addGlintColor(const char* hex) {
    if (nGlint >= STRAND_MAX_GLINT) return false;
    uint8_t f;
    if (!parseColor(hex, glint[nGlint], f)) return false;
    nGlint++;
    return true;
}
bool Config::addWeight(float x) { if (nW >= STRAND_MAX_COLORS) return false; w[nW++] = x; return true; } // configure() applies fx.js's limits
bool Config::addPosition(float p) { if (nPos >= STRAND_MAX_COLORS) return false; pos[nPos++] = p; return true; } // configure() applies fx.js's limits
float Config::get(uint8_t key) const {
    if (key >= K_COUNT) return 0.0f;
    Row r;
    bool found = findRow(fx < FX_COUNT ? fx : (uint8_t)FX_none, over < OVER_COUNT ? over : (uint8_t)OVER_none, key, r);
    if (!has(key)) return found ? r.def : FALLBACK[key];
    float v = val[key];
    if (!found || rowType(r) != TYPE_RANGE) return v;
    uint8_t fl = rowFlags(r);
    if ((fl & FLAG_ZERO) && v <= 0.0f) return 0.0f;
    if ((fl & FLAG_INF) && v >= INF) return INF;
    return v < r.min ? r.min : v > r.max ? r.max : v;
}

// ---------------------------------------------------------------- engine
Engine::Engine() : fx_(FX_none), over_(OVER_none), n_(0), look_(0), nC_(0), nG_(0), cw_(false), cwT_(0.0f), cwExp_(0), nBg_(0), ok_(false),
    rng_(0x9E3779B9u), frame_(0), mem_(0), memBytes_(0), memUsed_(0), lookBytes_(0) {
    release();
}
Engine::~Engine() { release(); }
Engine* Engine::create() { void* m = malloc(sizeof(Engine)); return m ? new (HeapPlace(), m) Engine() : 0; }
void Engine::destroy(Engine* e) { if (!e) return; e->~Engine(); free(e); }

void Engine::release() {
    if (mem_) free(mem_);
    mem_ = 0; memBytes_ = memUsed_ = 0;
    if (look_) free(look_);
    look_ = 0; lookBytes_ = 0; o_ = 0; C_ = 0; cFlags_ = 0; G_ = 0; w_ = 0; bg_ = 0;
    nC_ = nG_ = nBg_ = 0; cw_ = false; ok_ = false;
    memset(oi_, 0, sizeof(oi_));
    pat_ = 0; patFlags_ = 0; patLen_ = patStored_ = 0; patFlicker_ = false; groups_ = 0; nGroups_ = 0;
    fv_ = 0; ft_ = 0; fn_ = 0; gm_ = 1.0f; gt_ = 0.0f; hasGt_ = false;
    own_ = 0; twN_ = 1; thrWild_ = thrOn_ = thrBurst_ = 0;
    tb_ = 0; jb_ = 0;
    parts_ = 0; nParts_ = capParts_ = 0; eyes_ = 0; nEyes_ = capEyes_ = 0;
    drops_ = 0; nDrops_ = capDrops_ = 0; splash_ = 0; nSplash_ = capSplash_ = 0; nx_ = 0.0f; hasNx_ = false; dripK_ = 0;
    flakes_ = 0; nFlakes_ = 0; flakesInit_ = false; flakeSalt_ = 0; snowGt_ = snowGd_ = 0.0f; snowHasGt_ = false;
    heat_ = 0; heatM_ = 0; acc_ = 0.0f;
    ff_ = 0;
    cwThr_ = 0; cyc_ = 0; nCyc_ = 0;
    wo_ = 0; wb_ = 0; wCur_ = 0; wTo_ = 0; wWw_ = 0; wShF_ = wWr_ = wAcc_ = 0.0f; wShI_ = 0; wInit_ = w0_ = false;
    motes_ = 0; nMotes_ = capMotes_ = 0; motesInit_ = false; eBed_ = 0; eBedN_ = 0; eAcc_ = mAcc_ = 0.0f;
    rb_ = 0; rc_ = 0; rPl_ = 0.0f; rPool_ = 0; rPc_ = 0;
    stX_ = 0.0f; stH_ = 0; stK_ = 0;
    prK_ = 0; prI_ = 0; prHas_ = false;
    gl_ = 0; glc_ = 0; gb_ = 0; nGb_ = capGb_ = 0;
    fl_ = 0; nFl_ = 0; thNx_ = 0.0f; thHasNx_ = false;
    img_ = 0; bl_ = 0; spd_ = 1.0f;
}

void* Engine::carve(size_t bytes) {
    if (!bytes) return 0;
    void* p = mem_ + memUsed_;
    memUsed_ += align4(bytes);
    return p;
}

STRAND_HOT uint32_t Engine::rnd32() { uint32_t x = rng_; x ^= x << 13; x ^= x >> 17; x ^= x << 5; rng_ = x; return x; }
STRAND_HOT float Engine::rnd() { return raw(F((int32_t)(rnd32() >> 8)) * 5.96046448e-8f); }
// floor(Math.random() * m) for an integer m, exactly
STRAND_HOT uint32_t Engine::rndIdx(uint32_t m) { return (uint32_t)(((uint64_t)(rnd32() >> 8) * m) >> 24); }
// fx.js pickI / seqI (see compile's weights in configure)
STRAND_HOT uint8_t Engine::pickH(uint32_t h) const { return cwThr_ ? pickThr(cwThr_, nC_, h) : (uint8_t)pickIdx(h, nC_); }
// one Math.random(): rndIdx(nC_) when even, the same 24 bits through the thresholds when not
STRAND_HOT uint8_t Engine::rndPick() { return cwThr_ ? pickThr(cwThr_, nC_, (rnd32() >> 8) << 8) : (uint8_t)rndIdx(nC_); }
STRAND_HOT uint8_t Engine::seqI(int32_t j) const { return cyc_ ? cyc_[imod(j, nCyc_)] : (uint8_t)imod(j, nC_); }
// Weights as integers in a common unit, 2^-16 of the largest weight's mantissa step (< 2^40 each):
// exact unless a weight is under 2^-16 of the largest, which then loses bits worth < 2^-40 of the total.
STRAND_HOT uint64_t Engine::weightInt(uint8_t i) const {
    uint32_t m; int32_t e; splitF(w_[i], m, e);
    const int32_t sh = 16 - (cwExp_ - e);
    return sh >= 0 ? (uint64_t)m << sh : sh > -24 ? (uint64_t)(m >> -sh) : 0;
}
// fx.js pickNot: a color other than ex, weighted among the others (needs 2+ colors). Weighted, it walks
// the other colors' integer weights (it runs a couple of times a frame, so no table).
STRAND_HOT uint8_t Engine::pickNotH(uint32_t h, uint8_t ex) const {
    if (!cw_) { const uint8_t k = (uint8_t)pickIdx(h, nC_ - 1u); return k >= ex ? k + 1 : k; } // min(L - 2, floor(r * (L - 1)))
    uint64_t T = 0;
    for (uint8_t k = 0; k < nC_; k++) if (k != ex) T += weightInt(k);
    uint64_t S = 0; uint8_t last = 0;
    for (uint8_t k = 0; k < nC_; k++) {
        if (k == ex) continue;
        last = k;
        S += weightInt(k);
        if (!mulGE(h, T, S)) return k; // r * (T - w[ex]) < the weights so far, through k
    }
    return last;
}
// Math.floor(Math.random() * x)
STRAND_HOT float Engine::rndFloorMul(float x) {
    if (x > 0.0f && x < 16777216.0f && (float)(int32_t)x == x) return (float)rndIdx((uint32_t)x);
    return raw(F(ifloor(F(rnd()) * F(x))));
}

#define O(k) F(o_[oi_[K_##k]])
#define SEL(k) ((uint8_t)o_[oi_[K_##k]])
#define ON(k) (o_[oi_[K_##k]] != 0.0f)

bool Engine::configure(const Config& cfg, uint16_t n) {
    release();
    if (n > STRAND_MAX_LEDS) n = STRAND_MAX_LEDS;
    n_ = n;
    fx_ = cfg.fx < FX_COUNT ? cfg.fx : (uint8_t)FX_none;
    over_ = cfg.over < OVER_COUNT ? cfg.over : (uint8_t)OVER_none;
    // The look's own block: the settings that are not 0 (the rest share o_[0]), then the palette (C,
    // else the pattern's colors without "off"; never empty), glint colors, weights and background colors.
    uint8_t nz = 0;
    for (uint8_t k = 0; k < K_COUNT; k++) oi_[k] = cfg.get(k) != 0.0f ? ++nz : 0;
    uint8_t nC = cfg.nC;
    if (!nC) for (uint8_t i = 0; i < cfg.nSeq && nC < STRAND_MAX_COLORS; i++) if (!(cfg.seqFlags[i] & COLOR_OFF)) nC++;
    const bool fromSeq = !cfg.nC && nC;
    if (!nC) nC = 1;
    const uint8_t nG = cfg.nGlint > STRAND_MAX_GLINT ? STRAND_MAX_GLINT : cfg.nGlint;
    const uint8_t nBg = cfg.nBg > STRAND_MAX_BG ? STRAND_MAX_BG : cfg.nBg ? cfg.nBg : cfg.hasBase ? 1 : 0;
    const bool hasW = cfg.nW == nC;
    lookBytes_ = ((size_t)nz + 1) * 4 + (size_t)(nC + nG + nBg) * sizeof(Color) + (hasW ? nC * 4u : 0) + align4(nC);
    look_ = (uint8_t*)malloc(lookBytes_);
    if (!look_) { lookBytes_ = 0; return false; }
    {
        uint8_t* p = look_;
        o_ = (float*)p; p += ((size_t)nz + 1) * 4;
        C_ = (Color*)p; p += nC * sizeof(Color);
        G_ = (Color*)p; p += nG * sizeof(Color);
        bg_ = (Color*)p; p += nBg * sizeof(Color);
        if (hasW) { w_ = (float*)p; p += nC * 4u; }
        cFlags_ = p;
    }
    o_[0] = 0.0f;
    for (uint8_t k = 0; k < K_COUNT; k++) if (oi_[k]) o_[oi_[k]] = cfg.get(k);
    nC_ = 0;
    if (cfg.nC) { for (uint8_t i = 0; i < cfg.nC; i++) { C_[nC_] = cfg.C[i]; cFlags_[nC_++] = cfg.cFlags[i]; } }
    else if (fromSeq) { for (uint8_t i = 0; i < cfg.nSeq && nC_ < STRAND_MAX_COLORS; i++) if (!(cfg.seqFlags[i] & COLOR_OFF)) { C_[nC_] = cfg.seqC[i]; cFlags_[nC_++] = cfg.seqFlags[i]; } }
    else { C_[0] = WHITE; cFlags_[0] = 0; nC_ = 1; }
    nG_ = nG; for (uint8_t i = 0; i < nG_; i++) G_[i] = cfg.glint[i];
    // background: bg, else the one base color
    nBg_ = nBg;
    if (cfg.nBg) for (uint8_t i = 0; i < nBg_; i++) bg_[i] = cfg.bg[i];
    else if (nBg_) bg_[0] = cfg.base;
    // The simple effects have no background pass: static and blends take the first background color
    // as the fill of their palette table instead.
    const bool simple = fx_ == FX_solid || fx_ == FX_gradient || fx_ == FX_static || fx_ == FX_blends;
    const bool hasFill = simple && nBg_ > 0;
    if (simple) nBg_ = 0;
    spd_ = cfg.speed > 0.0f ? cfg.speed : 1.0f;

    // color weights (fx.js compile): one per palette color, Math.max(1e-3, +x || 0), used only when uneven
    cw_ = false;
    if (hasW) {
        for (uint8_t i = 0; i < nC_; i++) { float x = cfg.w[i]; w_[i] = !(x >= 1e-3f) ? 1e-3f : x > 1e30f ? 1e30f : x; }
        for (uint8_t i = 1; i < nC_; i++) if (weightDiffers(w_[i], w_[0])) cw_ = true;
    }
    uint8_t q[STRAND_MAX_COLORS];
    uint32_t nCyc = 0;
    if (cw_) {
        F T = 0.0f;
        uint8_t imax = 0;
        for (uint8_t i = 0; i < nC_; i++) { T = T + F(w_[i]); if (w_[i] > w_[imax]) imax = i; }
        cwT_ = raw(T);
        uint32_t m; int32_t emax; splitF(w_[imax], m, emax); cwExp_ = (int16_t)emax;
        const uint64_t Amax = weightInt(imax);
        // seqI's cycle length: each color gets max(1, Math.round(16 * w / max)) steps
        for (uint8_t i = 0; i < nC_; i++) { uint64_t r = (32 * weightInt(i) + Amax) / (2 * Amax); q[i] = (uint8_t)(r < 1 ? 1 : r); nCyc += q[i]; }
    }
    // only the effects that pick colors get the thresholds, only those that run through them in order the cycle
    const bool usesPick = cw_ && ((fx_ == FX_twinkle && o_[oi_[K_random]] > 0.0f) || fx_ == FX_wicks || fx_ == FX_burst || (fx_ == FX_procession && ON(shuffle)) ||
        fx_ == FX_eyes || fx_ == FX_ripple || fx_ == FX_popcorn || fx_ == FX_fireflies || fx_ == FX_rain || (over_ == OVER_glints && SEL(glintColor) == OPT_palette));
    const bool usesSeq = cw_ && ((fx_ == FX_twinkle && o_[oi_[K_random]] < 1.0f) || fx_ == FX_trail || (fx_ == FX_procession && !ON(shuffle)) || fx_ == FX_wipe ||
        fx_ == FX_snow || (fx_ == FX_drip && ON(cycle)) || fx_ == FX_juggle || fx_ == FX_dissolve || fx_ == FX_balls || fx_ == FX_murmuration);
    const bool usesWw = cw_ && fx_ == FX_wander;

    const uint32_t N = n;
    const int32_t fadeLen = iround(O(fadeLen)), darkGap = iround(O(darkGap));
    const uint8_t fadeShape = SEL(fadeShape);
    const bool blocks = fx_ == FX_spread && ON(blocks);

    // pattern groups: seq, else C one light each, else white
    static const uint8_t ZERO_FLAG = 0;
    static const uint16_t ONE = 1;
    PatGen gen;
    if (cfg.nSeq) gen.init(cfg.seqC, cfg.seqFlags, cfg.seqN, 0, cfg.nSeq, fadeLen, darkGap, fadeShape);
    else if (cfg.nC) gen.init(cfg.C, cfg.cFlags, 0, 1, cfg.nC, fadeLen, darkGap, fadeShape);
    else gen.init(&WHITE, &ZERO_FLAG, &ONE, 0, 1, fadeLen, darkGap, fadeShape);
    const bool usesPat = (fx_ == FX_spread && !blocks) || fx_ == FX_chase || fx_ == FX_breathe || fx_ == FX_heartbeat;
    bool patFlicker = false;
    uint32_t L = usesPat ? gen.length(patFlicker) : 0;
    if (L > STRAND_MAX_PATTERN) L = STRAND_MAX_PATTERN; // fx.js has no limit; patterns this long are not useful on a strand
    uint32_t stored = fx_ == FX_chase ? L : (L < N ? L : N);
    bool flicker = blocks ? false : patFlicker;
    if (blocks) for (uint8_t i = 0; i < nC_; i++) if (cFlags_[i] & COLOR_FLICKER) flicker = true;
    const bool needFlame = fx_ == FX_wicks || fx_ == FX_candles || (fx_ == FX_spread && flicker);

    // list capacities: far above the expected count, never above fx.js's own caps
    #define CAP(expect, hi) u16(fminF(F(hi), F(2.0f) * F(expect) + 10.0f))
    uint16_t capParts = 0, capEyes = 0, capDrops = 0, capSplash = 0, capGb = 0, nFlakes = 0, heatM = 0, capMotes = 0, bedN = 0, pool = 0;
    if (fx_ == FX_burst) capParts = CAP(O(rate) * (O(life) + 0.1f), 200);
    if (fx_ == FX_ripple) capParts = CAP(O(rate) * O(life), 200);
    if (fx_ == FX_popcorn) capParts = CAP(O(rate) * 2.6833f * fsqrt(O(height)), 300);
    if (fx_ == FX_eyes) { int32_t c = iround(F((int32_t)N) / 22.0f * O(count)); capEyes = (uint16_t)(c < 1 ? 1 : c); }
    if (fx_ == FX_drip) {
        F g = F((int32_t)N) * 1.3f * O(gravity);
        F alive = O(swell) + fsqrt(F(2.0f) * F((int32_t)N) / g) + 0.2f;
        F c = alive / (O(every) * 0.6f) + 3.0f;
        capDrops = u16(fminF(F(300.0f), c));
        if (ON(splash)) capSplash = u16(fminF(F(64.0f), F(0.5f) / (O(every) * 0.6f) + 3.0f));
    }
    if (over_ == OVER_glints && o_[oi_[K_glintBurst]] > 0.0f)
        capGb = CAP(F((int32_t)N) * O(glintRate) * O(glintBurst) * (O(glintReach) * O(glintDelay) + O(glintFade) * 6.0f), 400);
    if (fx_ == FX_snow) {
        int32_t want = (int32_t)ifloor(F((int32_t)N) / 7.0f * O(density));
        if (F(want) < F((int32_t)N) / 7.0f * O(density)) want++; // Math.ceil
        if (want < 1) want = 1;
        nFlakes = (uint16_t)(want > 1024 ? 1024 : want); // fx.js has no cap; 1024 flakes is 4+ per light at 300
    }
    if (fx_ == FX_fire) heatM = (uint16_t)(SEL(origin) == OPT_one ? N : (N + 1) / 2 + 1);
    if (fx_ == FX_embers) {
        // a spark lives until it cools to .06 (from at most 1: life * ln(1 / .06)) or crosses the
        // strand (its speed never drops below .05: 48 / speed seconds), whichever comes first
        capMotes = CAP(O(rate) * (fminF(O(life) * 2.8134f, F(48.0f) / O(speed)) + 0.1f), 200);
        int32_t b = iround(O(bed));
        bedN = (uint16_t)(b < 0 ? 0 : (uint32_t)b > N ? N : (uint32_t)b);
    }
    if (fx_ == FX_murmuration) { int32_t m = iround(O(flocks)); capMotes = (uint16_t)(m < 0 ? 0 : m); }
    if (fx_ == FX_rain) {
        // a drop takes 2.49 s / gravity to fall the whole strand (at any length)
        capParts = CAP(O(rate) * (F(2.49f) / O(gravity) + 0.1f), 200);
        int32_t p = iround(O(pool));
        pool = (uint16_t)(p < 0 ? 0 : (uint32_t)p > N ? N : (uint32_t)p);
    }
    #undef CAP

    // one allocation for everything
    size_t sz = 0;
    sz += align4(stored * sizeof(Color)) + (fx_ == FX_spread ? align4(stored) : 0);
    if (needFlame) sz += align4(N * 4) + align4(N * 2) + align4(N * 4);
    if (fx_ == FX_twinkle && o_[oi_[K_burst]] > 0.0f) sz += align4(N);
    if (fx_ == FX_trail) sz += align4(N * 6);
    if (fx_ == FX_juggle) sz += align4(N * 12);
    sz += align4((size_t)capParts * sizeof(Particle)) + align4((size_t)capEyes * sizeof(Eye));
    sz += align4((size_t)capDrops * sizeof(Drop)) + align4((size_t)capSplash * 4);
    sz += align4((size_t)nFlakes * 4) + align4((size_t)heatM * 4);
    if (fx_ == FX_fireflies) sz += align4(N * sizeof(Firefly));
    if (fx_ == FX_wander) sz += align4(N * 4) + align4(N * 6) + align4(nC_ * sizeof(Color)) + align4(nC_);
    sz += align4((size_t)capMotes * sizeof(Mote)) + align4((size_t)bedN * 2);
    if (fx_ == FX_rain) sz += align4(N * 2) + align4(N);
    if (over_ == OVER_glints) sz += align4(N * 2) + align4(N) + align4((size_t)capGb * sizeof(GlintBurst));
    if (over_ == OVER_thunder) sz += align4(32 * sizeof(Flash));
    if (usesPick) sz += align4((nC_ - 1) * 4u);
    if (usesSeq) sz += align4(nCyc);
    if (usesWw) sz += align4(nC_ * 4u);
    const size_t imgBytes = fx_ == FX_gradient || fx_ == FX_static ? (size_t)N * 3 : fx_ == FX_blends ? 768 : 0;
    sz += align4(imgBytes);
    if (fx_ == FX_blends) sz += align4(N * 6);
    if (sz) {
        mem_ = (uint8_t*)malloc(sz);
        if (!mem_) { ok_ = false; return false; }
        memset(mem_, 0, sz);
        memBytes_ = sz;
    }

    if (usesPick) {
        cwThr_ = (uint32_t*)carve((nC_ - 1) * 4u);
        uint64_t T = 0, S = 0;
        for (uint8_t i = 0; i < nC_; i++) T += weightInt(i); // < 2^44
        for (uint8_t k = 0; k + 1 < nC_; k++) {
            S += weightInt(k);
            // ceil(S * 2^32 / T) in two steps (S << 32 would overflow)
            const uint64_t a = S << 20, q1 = a / T, b = (a % T) << 12, q2 = b / T;
            const uint64_t thr = (q1 << 12) + q2 + (b % T ? 1 : 0);
            cwThr_[k] = thr > 0xFFFFFFFFu ? 0xFFFFFFFFu : (uint32_t)thr;
        }
    }
    if (usesSeq) {
        // fx.js o.cyc: smooth weighted round-robin, so colors interleave (R R G R R G), then turned to
        // start on the first color (color 0 always has a step), by three reversals in place
        cyc_ = (uint8_t*)carve(nCyc); nCyc_ = (uint16_t)nCyc;
        int32_t cur[STRAND_MAX_COLORS] = { 0 };
        uint32_t z = nCyc;
        for (uint32_t j = 0; j < nCyc; j++) {
            uint8_t b = 0;
            for (uint8_t k = 0; k < nC_; k++) { cur[k] += q[k]; if (cur[k] > cur[b]) b = k; }
            cur[b] -= (int32_t)nCyc;
            if (z == nCyc && b == 0) z = j;
            cyc_[j] = b;
        }
        auto rev = [](uint8_t* p, uint32_t len) { for (uint32_t i = 0; i < len / 2; i++) { uint8_t x = p[i]; p[i] = p[len - 1 - i]; p[len - 1 - i] = x; } };
        if (z < nCyc) { rev(cyc_, z); rev(cyc_ + z, nCyc - z); rev(cyc_, nCyc); }
    }
    if (usesWw) wWw_ = (float*)carve(nC_ * 4u);
    patLen_ = (uint16_t)L; patStored_ = (uint16_t)stored; patFlicker_ = patFlicker;
    pat_ = (Color*)carve(stored * sizeof(Color));
    if (fx_ == FX_spread) patFlags_ = (uint8_t*)carve(stored);
    for (uint32_t i = 0; i < stored; i++) {
        V3 c; uint8_t fl = 0;
        if (!gen.next(c, fl)) break;
        pat_[i].r = raw(c.r); pat_[i].g = raw(c.g); pat_[i].b = raw(c.b);
        if (patFlags_) patFlags_[i] = fl;
    }
    if (needFlame) {
        fv_ = (float*)carve(N * 4); ft_ = (uint16_t*)carve(N * 2); fn_ = (float*)carve(N * 4);
        for (uint32_t i = 0; i < N; i++) { fv_[i] = 0.8f; ft_[i] = 52428; /* .8 */ fn_[i] = 0.0f; }
    }
    if (fx_ == FX_twinkle) {
        int32_t tn = iround(1.0f / O(density));
        twN_ = (uint16_t)(tn < 1 ? 1 : tn > 65535 ? 65535 : tn);
        thrWild_ = thrLessSq(o_[oi_[K_random]]);
        thrOn_ = thrLE(o_[oi_[K_density]]);
        thrBurst_ = thrLess(o_[oi_[K_burst]]);
        if (o_[oi_[K_burst]] > 0.0f) {
            own_ = (uint8_t*)carve(N);
            for (uint32_t i = 0; i < N; i++)
                own_[i] = hash32((int32_t)i, 77) < thrWild_ ? pickH(hash32((int32_t)i, 303)) : seqI((int32_t)(i / twN_));
        }
    }
    if (fx_ == FX_trail) tb_ = (uint16_t*)carve(N * 6);
    if (fx_ == FX_juggle) jb_ = (float*)carve(N * 12);
    capParts_ = capParts; parts_ = (Particle*)carve((size_t)capParts * sizeof(Particle));
    capEyes_ = capEyes; eyes_ = (Eye*)carve((size_t)capEyes * sizeof(Eye));
    capDrops_ = capDrops; drops_ = (Drop*)carve((size_t)capDrops * sizeof(Drop));
    capSplash_ = capSplash; splash_ = (float*)carve((size_t)capSplash * 4);
    nFlakes_ = nFlakes; flakes_ = (float*)carve((size_t)nFlakes * 4);
    heatM_ = heatM; heat_ = (float*)carve((size_t)heatM * 4);
    if (fx_ == FX_fireflies) ff_ = (Firefly*)carve(N * sizeof(Firefly));
    if (fx_ == FX_wander) { wo_ = (float*)carve(N * 4); wb_ = (uint16_t*)carve(N * 6); wCur_ = (Color*)carve(nC_ * sizeof(Color)); wTo_ = (uint8_t*)carve(nC_); }
    capMotes_ = capMotes; motes_ = (Mote*)carve((size_t)capMotes * sizeof(Mote));
    eBedN_ = bedN; eBed_ = (uint16_t*)carve((size_t)bedN * 2);
    if (fx_ == FX_rain) { rb_ = (uint16_t*)carve(N * 2); rc_ = (uint8_t*)carve(N); rPool_ = pool; }
    if (over_ == OVER_glints) { gl_ = (uint16_t*)carve(N * 2); glc_ = (uint8_t*)carve(N); capGb_ = capGb; gb_ = (GlintBurst*)carve((size_t)capGb * sizeof(GlintBurst)); }
    if (over_ == OVER_thunder) fl_ = (Flash*)carve(32 * sizeof(Flash));
    if (imgBytes) {
        img_ = (uint8_t*)carve(imgBytes);
        if (fx_ == FX_gradient) {
            // fx.js gradient: the palette colors blended in a loop, laid out once along the strand
            V3 scr[STRAND_MAX_COLORS];
            for (uint8_t j = 0; j < nC_; j++) scr[j] = toScr(C_[j]);
            for (uint32_t i = 0; i < N; i++) {
                const uint32_t x = (i * 256u / N) * nC_, a = x >> 8; // x / 256 along the loop of colors
                const V3 c = mix3(scr[a % nC_], scr[(a + 1) % nC_], F((int32_t)(x & 255u)) * 0.00390625f);
                img_[i * 3] = scrByte(c.r); img_[i * 3 + 1] = scrByte(c.g); img_[i * 3 + 2] = scrByte(c.b);
            }
        } else {
            // static: the palette table's color for each light; blends: the whole table
            // (the table's working numbers are ~350 bytes: on the heap for a moment, not on a small stack)
            PalTable* pt = (PalTable*)malloc(sizeof(PalTable));
            if (!pt) return false;
            pt->init(C_, nC_, cfg, hasFill, hasFill ? bg_[0] : WHITE);
            const uint32_t count = fx_ == FX_blends ? 256u : N;
            for (uint32_t i = 0; i < count; i++) {
                const V3 c = pt->at((int)(fx_ == FX_blends ? i : i * 256u / N));
                img_[i * 3] = scrByte(c.r); img_[i * 3 + 1] = scrByte(c.g); img_[i * 3 + 2] = scrByte(c.b);
            }
            free(pt);
        }
    }
    if (fx_ == FX_blends) bl_ = (uint16_t*)carve(N * 6);
    ok_ = true;
    return true;
}

void Engine::render(float t, float dt, Color* out) {
    memset(out, 0, sizeof(Color) * n_);
    if (!ok_ || !n_) return;
    frame_++;
    switch (fx_) {
    case FX_spread: fxSpread(t, dt, out); break;
    case FX_chase: fxChase(t, out); break;
    case FX_breathe: fxBreathe(t, out); break;
    case FX_heartbeat: fxHeartbeat(t, out); break;
    case FX_twinkle: fxTwinkle(t, out); break;
    case FX_aurora: fxAurora(t, out); break;
    case FX_wicks: fxWicks(t, dt, out); break;
    case FX_candles: fxCandles(t, dt, out); break;
    case FX_trail: fxTrail(t, dt, out); break;
    case FX_burst: fxBurst(t, dt, out); break;
    case FX_procession: fxProcession(t, out); break;
    case FX_wipe: fxWipe(t, dt, out); break;
    case FX_eyes: fxEyes(t, dt, out); break;
    case FX_snow: fxSnow(t, dt, out); break;
    case FX_drip: fxDrip(t, out); break;
    case FX_fire: fxFire(dt, out); break;
    case FX_juggle: fxJuggle(t, dt, out); break;
    case FX_ripple: fxRipple(t, dt, out); break;
    case FX_dissolve: fxDissolve(t, out); break;
    case FX_balls: fxBalls(t, out); break;
    case FX_popcorn: fxPopcorn(dt, out); break;
    case FX_fireflies: fxFireflies(dt, out); break;
    case FX_wander: fxWander(dt, out); break;
    case FX_embers: fxEmbers(dt, out); break;
    case FX_rain: fxRain(dt, out); break;
    case FX_murmuration: fxMurmuration(dt, out); break;
    case FX_solid: fxSolid(out); break;
    case FX_gradient: case FX_static: fxImage(out); break;
    case FX_blends: fxBlends(dt, out); break;
    default: break;
    }
    if (nBg_ && o_[oi_[K_baseLevel]] > 0.0f) background(t, out);
    if (over_ == OVER_glints) overGlints(t, dt, out);
    else if (over_ == OVER_thunder) overThunder(t, out);
}

// ---------------------------------------------------------------- background (fx.js background())
namespace {
const int BG_GAP = 12, BG_KNOTS = 16; // fx.js BG_GAP, BG_KNOTS
// sin and cos of the angle each aurora wave turns from one knot to the next: 5 / 16, 9 / 16 and 7 / 16
const float BG_S1 = 0.307438515f, BG_C1 = 0.951567948f, BG_S2 = 0.533302674f, BG_C2 = 0.845924499f, BG_S3 = 0.423676257f, BG_C3 = 0.905813683f;
STRAND_HOT inline bool isDark(const Color& p) { uint32_t u[3]; memcpy(u, &p, 12); return !(u[0] | u[1] | u[2]); } // all three exactly +0
// How much of the background light p takes: fx.js 1 - m, m = min(1, max channel * 1.5). False for none.
STRAND_HOT inline bool bgShare(const Color& p, F& w) {
    const F m = fmaxF(F(p.r), fmaxF(F(p.g), F(p.b))) * 1.5f;
    if (m >= 1.0f) return false;
    w = 1.0f - m;
    return true;
}
// Adds background color c (already times its level) to light p.
STRAND_HOT inline void bgPut(Color& p, const V3& c) {
    if (isDark(p)) { p.r = raw(c.r); p.g = raw(c.g); p.b = raw(c.b); return; }
    F w;
    if (!bgShare(p, w)) return;
    p.r = raw(F(p.r) + c.r * w); p.g = raw(F(p.g) + c.g * w); p.b = raw(F(p.b) + c.b * w);
}
STRAND_HOT inline V3 lerp3(const V3& a, const V3& d, F f) { return v3(a.r + d.r * f, a.g + d.g * f, a.b + d.b * f); } // a + d * f
STRAND_HOT inline V3 sub3(const V3& a, const V3& b) { return v3(a.r - b.r, a.g - b.g, a.b - b.b); }
// A place on the gradient, in loops, as the stop it is past (0..L-1) and how far toward the next one.
STRAND_HOT inline void bgSeek(F q, int L, int& k, F& fr) {
    const F pos = (q - F(ifloor(q))) * F(L);
    k = (int)ifloor(pos);
    if (k < 0) k = 0;
    if (k >= L) { k = 0; fr = F(0.0f); return; } // q rounded up to a whole loop
    fr = pos - F(k);
}
} // namespace

void Engine::background(float tf, Color* v) {
    const int n = n_, L = nBg_;
    const F k = O(baseLevel), room = O(bgRoom);
    const uint8_t mv = SEL(bgMove);

    // room: gaps in the effect, BG_GAP lights apart
    if (room > 0.0f) {
        F keep[BG_GAP]; uint8_t cut[BG_GAP]; // 0 untouched, 1 dimmed, 2 dark
        const F h = room * 6.0f;
        for (int j = 0; j < BG_GAP; j++) {
            keep[j] = clampF(fabsF(F(j) - 5.5f) - h + 0.5f, F(0.0f), F(1.0f));
            cut[j] = keep[j] >= 1.0f ? 0 : keep[j] > 0.0f ? 1 : 2;
        }
        for (int i = 0, j = 0; i < n; i++) {
            if (cut[j] == 2) v[i].r = v[i].g = v[i].b = 0.0f;
            else if (cut[j] && !isDark(v[i])) { v[i].r = raw(F(v[i].r) * keep[j]); v[i].g = raw(F(v[i].g) * keep[j]); v[i].b = raw(F(v[i].b) * keep[j]); }
            if (++j == BG_GAP) j = 0;
        }
    }

    const F T = F(tf) * O(bgSpeed);
    if (mv != OPT_aurora) {
        // one level for the whole strand: baseLevel, times the breath
        const F lv = mv == OPT_breathe ? k * (0.675f + 0.325f * fsin(T * 1.04719755f + 1.57079633f)) : k;
        if (L == 1) {
            // one color: the same everywhere (and exactly the base glow older looks have)
            const V3 b = ld(bg_[0]), bk = scale3(b, lv);
            for (int i = 0; i < n; i++) {
                if (isDark(v[i])) { v[i].r = raw(bk.r); v[i].g = raw(bk.g); v[i].b = raw(bk.b); continue; }
                F w;
                if (bgShare(v[i], w)) add(v, n, i, b, lv * w);
            }
            return;
        }
        // the gradient: straight from each stop to the next, so the color steps by dc a light
        V3 S[STRAND_MAX_BG], D[STRAND_MAX_BG];
        for (int j = 0; j < L; j++) S[j] = scale3(ld(bg_[j]), lv);
        for (int j = 0; j < L; j++) D[j] = sub3(S[j + 1 < L ? j + 1 : 0], S[j]);
        const F dpos = F(L) / F(n);
        int kk; F fr;
        bgSeek(mv == OPT_drift ? -T / 30.0f : F(0.0f), L, kk, fr);
        V3 c = lerp3(S[kk], D[kk], fr), dc = scale3(D[kk], dpos);
        for (int i = 0; i < n; i++) {
            bgPut(v[i], c);
            fr = fr + dpos;
            if (fr >= 1.0f) {
                do { fr = fr - 1.0f; if (++kk == L) kk = 0; } while (fr >= 1.0f);
                c = lerp3(S[kk], D[kk], fr); dc = scale3(D[kk], dpos);
            } else { c.r = c.r + dc.r; c.g = c.g + dc.g; c.b = c.b + dc.b; }
        }
        return;
    }

    // aurora: the wander (wq, in loops) and the level (wl, times baseLevel) at each knot. Each wave is
    // sin(a * j / 16 + phase): its sin and cos turn by a / 16 from knot to knot.
    F wq[BG_KNOTS + 1], wl[BG_KNOTS + 1];
    {
        const F p1 = T * 0.31f, p2 = 2.0f - T * 0.19f, p3 = 4.0f - T * 0.43f;
        const bool wander = L > 1; // one color has no place in a gradient to wander from
        F s1 = wander ? fsin(p1) : F(0.0f), c1 = wander ? fsin(p1 + 1.57079633f) : F(0.0f);
        F s2 = fsin(p2), c2 = fsin(p2 + 1.57079633f), s3 = fsin(p3), c3 = fsin(p3 + 1.57079633f);
        for (int j = 0; j <= BG_KNOTS; j++) {
            wl[j] = k * (0.66f + 0.22f * s3 + 0.12f * s2);
            F s;
            if (wander) { wq[j] = 0.1f * s1 + 0.06f * s2; s = s1 * BG_C1 + c1 * BG_S1; c1 = c1 * BG_C1 - s1 * BG_S1; s1 = s; }
            s = s2 * BG_C2 + c2 * BG_S2; c2 = c2 * BG_C2 - s2 * BG_S2; s2 = s;
            s = s3 * BG_C3 + c3 * BG_S3; c3 = c3 * BG_C3 - s3 * BG_S3; s3 = s;
        }
    }
    // Light i is at knot i * 16 / n: the lights from knot j up to knot j + 1 are i0 .. i1 - 1, in whole
    // numbers, and the first of them is f of the way there.
    const F invN = 1.0f / F(n), du = F(BG_KNOTS) * invN; // knots a light
    V3 S[STRAND_MAX_BG], D[STRAND_MAX_BG];
    for (int a = 0; a < L; a++) S[a] = ld(bg_[a]);
    for (int a = 0; a < L; a++) D[a] = sub3(S[a + 1 < L ? a + 1 : 0], S[a]);
    const F Lf = F(L);
    for (int j = 0, i0 = 0; j < BG_KNOTS; j++) {
        const int i1 = ((j + 1) * n + BG_KNOTS - 1) / BG_KNOTS;
        if (i1 == i0) continue; // fewer lights than knots
        const F f = F(i0 * BG_KNOTS - j * n) * invN, dl = wl[j + 1] - wl[j];
        F lv = wl[j] + dl * f;
        const F dlv = dl * du;
        if (L == 1) {
            // one color: only the level rolls, straight from knot to knot, so the color steps by dc a light
            V3 c = scale3(S[0], lv);
            const V3 dc = scale3(S[0], dlv);
            for (int i = i0; i < i1; i++) { bgPut(v[i], c); c.r = c.r + dc.r; c.g = c.g + dc.g; c.b = c.b + dc.b; }
        } else {
            // several colors: the place in the gradient runs straight too, dpos a light. It is kept as
            // the stop it is past (kk) and the way to the next (fr).
            const F dq = wq[j + 1] - wq[j], dpos = (invN + dq * du) * Lf;
            int kk; F fr;
            bgSeek(F(i0) * invN + wq[j] + dq * f, L, kk, fr);
            for (int i = i0; i < i1; i++) {
                if (isDark(v[i])) { const V3 c = scale3(lerp3(S[kk], D[kk], fr), lv); v[i].r = raw(c.r); v[i].g = raw(c.g); v[i].b = raw(c.b); }
                else { F w; if (bgShare(v[i], w)) add(v, n, i, lerp3(S[kk], D[kk], fr), lv * w); }
                lv = lv + dlv;
                fr = fr + dpos;
                if (fr >= 1.0f) { fr = fr - 1.0f; if (++kk == L) kk = 0; }
                else if (fr < 0.0f) { fr = fr + 1.0f; if (--kk < 0) kk = L - 1; }
                else continue;
                if (fr >= 1.0f || fr < 0.0f) { // more than a stop a light: a strand shorter than its gradient
                    const int32_t whole = ifloor(fr);
                    fr = fr - F(whole); kk = (int)imod(kk + whole % L, L);
                }
            }
        }
        i0 = i1;
    }
}

// ---------------------------------------------------------------- flame (shared by wicks, candles, flickering colors)
const float* Engine::flame(float tf, float dtf) {
    const int n = n_;
    const F t = tf, dt = dtf, fk = O(flicker), rate = O(rate), calm = O(calm);
    const F lim = 60.0f / rate, invRate = 1.0f / rate, stillP = calm * 0.5f;
    const F kk = fminF(F(1.0f), dt * 9.0f * rate);
    for (int i = 0; i < n; i++) {
        F fni = F(fn_[i]);
        if (t > fni || fni - t > lim) {
            bool still = F(rnd()) < stillP;
            F ft = still ? 1.0f - fk * 0.12f * F(rnd()) : 1.0f - fk + fk * fsqrt(F(rnd()));
            ft = clampF(ft, F(0.0f), F(1.0f));
            STRAND_CONV();
            ft_[i] = (uint16_t)raw(ft * 65535.0f + 0.5f);
            fn_[i] = raw(t + (still ? 0.4f + F(rnd()) * 0.8f : 0.05f + F(rnd()) * 0.22f) * invRate);
        }
        F fvi = F(fv_[i]);
        fv_[i] = raw(fvi + (F((int32_t)ft_[i]) * 1.52590219e-5f - fvi) * kk);
    }
    if (ON(gust) && F(rnd()) < dt * O(gust) / 60.0f) { gt_ = tf; hasGt_ = true; }
    gm_ = hasGt_ ? raw(1.0f - 0.55f * fexp(-(t - F(gt_)) / 0.3f)) : 1.0f;
    return fv_;
}

// ---------------------------------------------------------------- spread
void Engine::fxSpread(float tf, float dtf, Color* v) {
    const int n = n_;
    const F t = tf;
    const bool blocks = ON(blocks);
    bool anyFl = patFlicker_;
    if (blocks) { anyFl = false; for (uint8_t i = 0; i < nC_; i++) if (cFlags_[i] & COLOR_FLICKER) anyFl = true; }
    const float* fv = anyFl ? flame(tf, dtf) : 0;
    const F w = F(TWO_PI_F) / O(shimmerCycle), shim = O(shimmer);
    const bool hasSh = ON(shimmer);
    const F e1 = 1.6f, e2 = F(1.0f) + F(0.6f) * 2.3f; // addFlame's default red = .6
    PatGen gen;
    if (blocks) {
        uint16_t each = (uint16_t)((n + nC_ - 1) / nC_); // Math.ceil(n / C.length)
        gen.init(C_, cFlags_, 0, each, nC_, iround(O(fadeLen)), iround(O(darkGap)), SEL(fadeShape));
    }
    int pi = 0;
    for (int i = 0; i < n; i++) {
        V3 c; uint8_t fl = COLOR_OFF;
        if (blocks) { if (!gen.next(c, fl)) fl = COLOR_OFF; }
        else { c = ld(pat_[pi]); fl = patFlags_[pi]; if (++pi >= patLen_) pi = 0; }
        if (fl & COLOR_OFF) continue;
        F sh = 1.0f;
        if (hasSh) sh = 1.0f - shim * 0.66f * (0.5f + 0.5f * fsin(t * w * (0.6f + 0.8f * hashF(i, 5)) + hashF(i, 6) * 7.0f));
        if (fv && (fl & COLOR_FLICKER)) addFlame(v, n, i, c, F(fv[i]) * sh, e1, e2);
        else add(v, n, i, c, sh);
    }
}

// ---------------------------------------------------------------- chase
void Engine::fxChase(float tf, Color* v) {
    const int n = n_, L = patLen_;
    if (!L) return;
    const F t = tf, speed = O(speed), flip = O(flipEvery);
    F off = flip > 0.0f ? speed * (flip - fabsF(fmodF(t, F(2.0f) * flip) - flip)) : t * speed;
    if (ON(steps)) off = F(ifloor(off));
    const uint8_t dir = SEL(dir);
    if (dir == OPT_bounce) { F span = ON(bounceLen) ? O(bounceLen) : F(L * 2); off = fabsF(fmodF(off, span * 2.0f) - span); }
    else off = fmodF(off, F(L)); // the pattern repeats every L lights; keeps x small
    const F mid = F(n - 1) / 2.0f;
    int32_t idx = 0, prev = 0;
    for (int i = 0; i < n; i++) {
        F fi = F(i), m = fabsF(fi - mid);
        F x = dir == OPT_center ? m - off : dir == OPT_in ? m + off : dir == OPT_rev ? fi + off : fi - off;
        int32_t x0 = ifloor(x);
        F f = x - F(x0);
        if (i == 0) idx = imod(x0, L);
        else { idx += x0 - prev; while (idx < 0) idx += L; while (idx >= L) idx -= L; }
        prev = x0;
        V3 a = ld(pat_[idx]);
        if (f < 1e-6f) add1(v, n, i, a);
        else add1(v, n, i, mix3(a, ld(pat_[idx + 1 == L ? 0 : idx + 1]), f));
    }
}

// ---------------------------------------------------------------- breathe
void Engine::fxBreathe(float tf, Color* v) {
    const int n = n_, P = patLen_;
    if (!P) return;
    const F t = tf, period = O(period), holdTop = O(holdTop), depth = O(depth);
    const F up = period / 2.0f, L = period + holdTop + O(holdBottom), invUp = 1.0f / up;
    const uint8_t shape = SEL(shape);
    const bool waves = ON(waves);
    const F kw = O(waves) * L / F(n);
    F b = 0.0f;
    int pi = 0;
    for (int i = 0; i < n; i++) {
        if (waves || i == 0) {
            F tau = fmodF(waves ? t - kw * F(i) : t, L);
            F x = tau < up ? tau * invUp : tau < up + holdTop ? F(1.0f) : tau < up * 2.0f + holdTop ? 1.0f - (tau - up - holdTop) * invUp : F(0.0f);
            b = 1.0f - depth + depth * ease(x, shape);
        }
        add(v, n, i, ld(pat_[pi]), b);
        if (++pi >= P) pi = 0;
    }
}

// ---------------------------------------------------------------- heartbeat
void Engine::fxHeartbeat(float tf, Color* v) {
    const int n = n_, P = patLen_;
    if (!P) return;
    const F t = tf, period = O(period), sharp = O(sharp);
    const F ph = fmodF(t, period) / period;
    F beats[2];
    const F at[2] = { F(0.0f), O(gap2) };
    for (int k = 0; k < 2; k++) {
        F x = ph - at[k];
        beats[k] = x < 0.0f ? F(0.0f) : x < 0.035f ? x / 0.035f : fexp(-(x - 0.035f) / sharp);
    }
    const F rest = O(rest);
    const F b = rest + (1.0f - rest) * fminF(F(1.0f), beats[0] + O(second) * beats[1]);
    int pi = 0;
    for (int i = 0; i < n; i++) { add(v, n, i, ld(pat_[pi]), b); if (++pi >= P) pi = 0; }
}

// ---------------------------------------------------------------- twinkle
namespace {
struct TwCfg {
    F rise, hold, fade, wait, live, timing, fadeCurve, peakVar, dvL2, invRise, invFade, P0, invP0;
    bool forever, durVar, stepSet, fixed;
    uint16_t N; uint8_t nC; uint64_t thrWild, thrOn;
    const uint32_t* thr; const uint8_t* cyc; uint16_t nCyc; // uneven color weights (null when even)
};
// time-independent part of fx.js twinkleAt for one bulb
struct TwBulb { F rise, hold, fade, P, invP, invRise, invFade, offset; bool wild, mayBeOn; int32_t i; };
struct TwAt { int32_t c; F tau; bool on; };

STRAND_HOT inline void twBulb(const TwCfg& k, int32_t i, TwBulb& b) {
    b.i = i;
    b.wild = hash32(i, 77) < k.thrWild;
    b.mayBeOn = b.wild || k.stepSet || imod(i, k.N) == 0;
    F m = 1.0f, im = 1.0f;
    if (k.durVar) { m = fexp2((hashF(i, 31) - 0.5f) * k.dvL2); im = 1.0f / m; }
    b.rise = k.rise * m; b.hold = k.forever ? F(INF) : k.hold * m; b.fade = k.fade * m;
    if (k.durVar) { b.P = fmaxF(F(0.02f), b.rise + b.hold + b.fade + k.wait * m); b.invP = 1.0f / b.P; }
    else { b.P = k.P0; b.invP = k.invP0; }
    b.invRise = k.invRise * im; b.invFade = k.invFade * im;
    b.offset = hashF(i, 2) * k.timing * fmaxF(F(0.02f), k.live * m);
}
STRAND_HOT inline void twAt(const TwCfg& k, const TwBulb& b, F t, TwAt& a) {
    F tt = fmaxF(F(0.0f), t + b.offset);
    a.c = ifloor(k.durVar ? tt / b.P : tt * b.invP);
    a.tau = tt - F(a.c) * b.P;
    const int32_t i = b.i;
    a.on = b.wild ? hash32(i, a.c + 101) < k.thrOn : k.stepSet ? imod(a.c + i, k.N) == 0 : imod(i, k.N) == 0;
}
STRAND_HOT inline F twEnv(const TwCfg& k, const TwBulb& b, const TwAt& a) {
    const F tau = a.tau;
    F e = tau < b.rise ? tau * b.invRise : tau < b.rise + b.hold ? F(1.0f)
        : tau < b.rise + b.hold + b.fade ? fpowc(1.0f - (tau - b.rise - b.hold) * b.invFade, k.fadeCurve) : F(0.0f);
    return e * (1.0f - k.peakVar * hashF(b.i, a.c + 505));
}
// fx.js seqI(o, floor(i / N)) for i >= 0
STRAND_HOT inline uint8_t twSeq(const TwCfg& k, int32_t i) {
    const uint32_t j = (uint32_t)i / k.N;
    return k.cyc ? k.cyc[j % k.nCyc] : (uint8_t)(j % k.nC);
}
STRAND_HOT inline uint8_t twColor(const TwCfg& k, const TwBulb& b, const TwAt& a) {
    if (!b.wild) return twSeq(k, b.i);
    const uint32_t h = hash32(b.i, k.fixed ? 303 : a.c + 303);
    return k.thr ? pickThr(k.thr, k.nC, h) : (uint8_t)pickIdx(h, k.nC);
}
// put(): adds a color at strength kk, fading warm (blue first, red last) when cool is on
STRAND_HOT inline void twPut(Color* v, int i, const V3& c, F kk, bool cool) {
    if (cool) { F p1, p2; fpow2(kk, F(1.6f), F(2.4f), p1, p2); v[i].r = raw(F(v[i].r) + c.r * kk); v[i].g = raw(F(v[i].g) + c.g * p1); v[i].b = raw(F(v[i].b) + c.b * p2); }
    else { v[i].r = raw(F(v[i].r) + c.r * kk); v[i].g = raw(F(v[i].g) + c.g * kk); v[i].b = raw(F(v[i].b) + c.b * kk); }
}
} // namespace

void Engine::fxTwinkle(float tf, Color* v) {
    const int n = n_;
    const F t = tf;
    TwCfg k;
    k.forever = o_[oi_[K_hold]] >= INF;
    k.rise = O(rise); k.hold = O(hold); k.fade = O(fade); k.wait = O(wait);
    k.live = k.rise + k.fade + k.wait + (k.forever ? F(0.0f) : k.hold);
    k.timing = O(timing); k.fadeCurve = O(fadeCurve); k.peakVar = O(peakVar);
    k.durVar = ON(durVar);
    k.dvL2 = k.durVar ? F(2.0f) * flog2(1.0f + 3.0f * O(durVar)) : F(0.0f);
    k.invRise = 1.0f / k.rise; k.invFade = 1.0f / k.fade;
    k.P0 = fmaxF(F(0.02f), k.rise + (k.forever ? F(INF) : k.hold) + k.fade + k.wait); k.invP0 = 1.0f / k.P0;
    k.stepSet = ON(stepSet); k.fixed = ON(fixed);
    k.N = twN_; k.nC = nC_; k.thrWild = thrWild_; k.thrOn = thrOn_;
    k.thr = cwThr_; k.cyc = cyc_; k.nCyc = nCyc_;
    const F rest = O(rest), restK = 1.0f - rest;
    const bool cool = ON(cool);

    for (int i = 0; i < n; i++) {
        TwBulb b; twBulb(k, i, b);
        F env = 0.0f; uint8_t ci;
        if (b.mayBeOn || rest > 0.0f) {
            TwAt a; twAt(k, b, t, a);
            if (a.on) env = twEnv(k, b, a);
            ci = twColor(k, b, a);
        } else ci = twSeq(k, i);
        F base = rest + restK * env;
        if (base > 0.0f) twPut(v, i, ld(C_[ci]), base, cool);
    }

    if (!(o_[oi_[K_burst]] > 0.0f)) return;
    // bursts: every twinkle that bursts lights its neighbors d away, d * delay later
    const int32_t R = iround(O(burstReach));
    const F delay = O(burstDelay), reachVar = O(burstReachVar), fall4 = O(burstFalloff) * 4.0f;
    const uint8_t sides = SEL(burstSides), bcol = SEL(burstColor);
    const bool sameTime = !(delay != 0.0f);
    for (int src = 0; src < n; src++) {
        TwBulb b; twBulb(k, src, b);
        if (!b.mayBeOn) continue;
        TwAt a; F qb = 0.0f; bool burst = false; uint8_t qc = 0;
        F reachF = 0.0f; int32_t reach = 0, way = 0;
        for (int32_t d = 1; d <= R; d++) {
            if (src - d < 0 && src + d >= n) break;
            if (d == 1 || !sameTime) {
                twAt(k, b, t - delay * F(d), a);
                burst = false;
                if (!a.on || !(hash32(src, a.c + 707) < thrBurst_)) continue;
                qb = twEnv(k, b, a);
                if (!(qb > 0.0f)) continue;
                reach = iround(F(R) * (1.0f - reachVar * hashF(src, a.c + 808)));
                if (reach < 1) reach = 1;
                reachF = F(reach);
                way = sides == OPT_both ? 0 : sides == OPT_fwd ? 1 : sides == OPT_rev ? -1 : hashF(src, a.c + 909) < 0.5f ? 1 : -1;
                qc = twColor(k, b, a);
                burst = true;
            }
            if (!burst) { if (sameTime) break; continue; }
            if (d > reach) { if (sameTime) break; continue; }
            const F fall = fpowc(1.0f - F(d - 1) / reachF, fall4);
            const F kq = qb * fall * restK;
            const V3 qC = ld(C_[qc]);
            for (int side = 1; side >= -1; side -= 2) {
                if (way && way != side) continue;
                int i = src + side * d;
                if (i < 0 || i >= n) continue;
                V3 c = bcol == OPT_same ? qC : bcol == OPT_own ? ld(C_[own_[i]]) : mix3(qC, ld(C_[own_[i]]), F(d) / (reachF + 1.0f));
                twPut(v, i, c, kq, cool);
            }
        }
    }
}

// ---------------------------------------------------------------- aurora
void Engine::fxAurora(float tf, Color* v) {
    const int n = n_, L = nC_;
    const F t = tf, drift = O(drift), ripple = O(ripple), contrast = O(contrast);
    const F inv = 1.0f / F(n) / O(scale);
    const F a1 = t * 0.3f * drift, a2 = t * 0.03f * drift, a3 = t * 0.6f * ripple, a4 = t * 0.2f * ripple;
    Bands bands; // fx.js bandPos: uneven weights widen and narrow the color bands
    if (cw_) bands.init(w_, L, F(cwT_));
    for (int i = 0; i < n; i++) {
        F u = F(i) * inv;
        F x = u * 1.2f + 0.25f * fsin(u * 5.0f + a1) + a2;
        const F f = x - F(ifloor(x));
        int32_t kk; F fr;
        if (cw_) bands.at(f, kk, fr);
        else { const F pos = f * F(L); kk = ifloor(pos); fr = pos - F(kk); }
        V3 c = mix3(ld(C_[kk % L]), ld(C_[(kk + 1) % L]), fr);
        F s = 0.5f + 0.5f * fsin(u * 11.0f - a3 + 2.0f * fsin(u * 3.0f + a4));
        add(v, n, i, c, 1.0f - contrast + contrast * s * s);
    }
}

// ---------------------------------------------------------------- wicks
void Engine::fxWicks(float tf, float dtf, Color* v) {
    const int n = n_;
    const float* fv = flame(tf, dtf);
    const F gm = F(gm_), red = O(redden), e1 = 1.0f + red, e2 = 1.0f + red * 2.3f;
    for (int i = 0; i < n; i++) addFlame(v, n, i, ld(C_[pickH(hash32(i, 7))]), F(fv[i]) * gm, e1, e2);
}

// ---------------------------------------------------------------- candles
void Engine::fxCandles(float tf, float dtf, Color* v) {
    static const int8_t ORDER_POS[9] = { 7, 6, 5, 4, -1, 3, 2, 1, 0 }; // [8,7,6,5,3,2,1,0].indexOf(k)
    const int n = n_;
    const float* fv = flame(tf, dtf);
    const F t = tf;
    const F lit = ON(night) ? O(night) : F(1 + imod(ifloor(t / O(nightLen)), 8));
    int32_t autoW = iround(F(n) / 45.0f);
    const F w = ON(width) ? O(width) : F(autoW < 1 ? 1 : autoW);
    const F span = F(n) * O(span), start = (F(n) - span) / 2.0f;
    const uint8_t helperIdx = nC_ > 1 && !(cFlags_[1] & COLOR_OFF) ? 1 : 0;
    const F gm = F(gm_), red = O(redden), e1 = 1.0f + red, e2 = 1.0f + red * 2.3f;
    const bool helperOn = ON(helper);
    const int32_t halfW = ifloor(w / 2.0f);
    for (int k = 0; k < 9; k++) {
        const bool helper = k == 4;
        if (helper ? !helperOn : F(ORDER_POS[k]) >= lit) continue; // candles are added from the right
        const int32_t cx = iround(start + (F(k) + 0.5f) / 9.0f * span) - halfW;
        const V3 c = ld(C_[helper ? helperIdx : 0]);
        const F gk = gm * (helper ? F(1.0f) : F(0.9f));
        for (int32_t j = 0; F(j) < w + (helper ? F(1.0f) : F(0.0f)); j++) {
            int32_t at = cx + j, ci = at < 0 ? 0 : at > n - 1 ? n - 1 : at;
            addFlame(v, n, at, c, F(fv[ci]) * gk, e1, e2);
        }
    }
}

// ---------------------------------------------------------------- trail
void Engine::fxTrail(float tf, float dtf, Color* v) {
    const int n = n_;
    const F t = tf, dt = dtf, sp = O(speed), rate = 2.3f / O(tail), sparkle = O(sparkle);
    const int32_t heads = iround(O(heads)), hs = iround(O(headSize));
    const F skip = sparkle * 0.33f, k0 = 1.0f - sparkle * 0.5f, dtRate = -dt * rate;
    uint16_t* b = tb_;
    for (int i = 0; i < n; i++) {
        if (F(rnd()) < skip) continue;
        F k = fexp(dtRate * (k0 + sparkle * F(rnd())));
        STRAND_CONV();
        uint32_t K = (uint32_t)raw(k * 65536.0f);
        uint32_t h = hash32(i, (int32_t)frame_); // dither, so slow fades still reach zero
        uint16_t* q = b + i * 3;
        q[0] = (uint16_t)((q[0] * K + (h & 0xFFFF)) >> 16);
        q[1] = (uint16_t)((q[1] * K + (h >> 16)) >> 16);
        q[2] = (uint16_t)((q[2] * K + ((h >> 8) & 0xFFFF)) >> 16);
    }
    const int32_t period = n + 20;
    const F periodF = F(period);
    const uint8_t dir = SEL(dir);
    const bool bounce = ON(bounce), whiteHead = ON(whiteHead);
    const F headSpread = O(headSpread);
    for (int32_t h = 0; h < heads; h++) {
        F offs = F(h) * periodF / F(heads) + hashF(h, 11) * headSpread * periodF;
        F x = t * sp + offs;
        int32_t lap = ifloor(x / periodF);
        x = fmodF(x, periodF);
        const bool back = dir == OPT_rev || (dir == OPT_both && (h & 1));
        if (bounce) { F span = F(n - 1), q = fmodF(t * sp + offs * 2.0f, span * 2.0f); x = q < span ? q : span * 2.0f - q; lap = h; }
        if (back) x = F(n - 1) - x;
        const Color& c = C_[seqI(lap + h)];
        const int32_t i = ifloor(x);
        for (int32_t j = hs - 1; j >= 0; j--) {
            int32_t at = back ? i + j : i - j;
            if (at < 0 || at >= n) continue;
            const Color& cc = j == 0 && whiteHead ? WHITE : c;
            const float ch[3] = { cc.r, cc.g, cc.b };
            for (int q = 0; q < 3; q++) {
                F s = clampF(F(ch[q]) * 32768.0f + 0.5f, F(0.0f), F(65535.0f));
                STRAND_CONV();
                b[at * 3 + q] = (uint16_t)raw(s);
            }
        }
    }
    for (int i = 0; i < n; i++) {
        v[i].r = raw(F(v[i].r) + F((int32_t)b[i * 3]) * 3.05175781e-5f);
        v[i].g = raw(F(v[i].g) + F((int32_t)b[i * 3 + 1]) * 3.05175781e-5f);
        v[i].b = raw(F(v[i].b) + F((int32_t)b[i * 3 + 2]) * 3.05175781e-5f);
    }
}

// ---------------------------------------------------------------- burst (fireworks)
void Engine::fxBurst(float tf, float dtf, Color* v) {
    const int n = n_;
    const F t = tf, dt = dtf, life = O(life);
    if (F(rnd()) < dt * O(rate)) {
        Particle p;
        p.c = rndPick();
        p.a = raw(F(n) * (0.5f + (F(rnd()) - 0.5f) * O(zone)));
        p.b = tf;
        p.c2 = ON(twoColor) ? rndPick() : p.c;
        pushKeepNewest(parts_, nParts_, capParts_, p);
    }
    uint16_t m = 0;
    for (uint16_t j = 0; j < nParts_; j++) if (t - F(parts_[j].b) < life + 0.1f) parts_[m++] = parts_[j];
    nParts_ = m;
    const bool flash = ON(flash);
    const F frags = O(frags), size = O(size), crackle = O(crackle);
    const F reachDen = 1.0f / (life * 0.78f * (1.0f - 0.78f / 1.7f));
    const V3 W = ld(WHITE);
    for (uint16_t j = 0; j < nParts_; j++) {
        const Particle& p = parts_[j];
        const F a = t - F(p.b), x = F(p.a);
        if (flash && a < 0.22f) {
            int32_t xi = iround(x);
            for (int32_t q = -1; q <= 1; q++) add(v, n, xi + q, W, (1.0f - a / 0.22f) * (q ? F(0.5f) : F(1.0f)));
        }
        if (a > 0.12f) {
            const F tt = fminF(a, life * 0.78f);
            const F reach = tt * (1.0f - tt / (life * 1.7f)) * reachDen;
            F f0 = fmaxF(F(0.0f), 1.0f - a / life);
            f0 = f0 * f0;
            const V3 c1 = ld(C_[p.c]), c2 = ld(C_[p.c2]);
            for (int32_t k = 1; F(k) <= frags; k++) {
                const F d = size * (F(k) / frags) * reach;
                const F fade = f0 * (1.0f - crackle + crackle * F(rnd()));
                const V3& c = k % 2 ? c1 : c2;
                addF(v, n, x + d, c, fade);
                addF(v, n, x - d, c, fade);
            }
        }
    }
}

// ---------------------------------------------------------------- procession
void Engine::fxProcession(float tf, Color* v) {
    const int n = n_;
    const int32_t N = nC_;
    if (o_[oi_[K_hold]] >= INF) { for (int i = 0; i < n; i++) add1(v, n, i, ld(C_[0])); return; }
    const F t = tf, hold = O(hold), fade = O(fade), L = hold + fade;
    const int32_t k = ifloor(t / L);
    const F f = t - F(k) * L;
    int32_t ids[2];
    if (!ON(shuffle) || N < 2) { ids[0] = seqI(k); ids[1] = seqI(k + 1); }
    else {
        // Random order: each step picks by weight among the colors other than the one before it, worked
        // out in order from the last one (prK_, prI_); a start, a jump back or one over 1000 steps starts afresh.
        if (!prHas_ || k < prK_ || k - prK_ > 1000) { prHas_ = true; prK_ = k; prI_ = pickH(hash32(k, 9)); }
        while (prK_ < k) { prK_++; prI_ = pickNotH(hash32(prK_, 9), prI_); }
        ids[0] = prI_; ids[1] = pickNotH(hash32(k + 1, 9), prI_);
    }
    const V3 a = ld(C_[ids[0]]), b = ld(C_[ids[1]]);
    const F rawQ = f > hold && fade > 0.0f ? (f - hold) / fade : F(0.0f);
    const F q = ease(rawQ, SEL(shape));
    const uint8_t style = SEL(style);
    if (style == OPT_wipe || style == OPT_center) {
        if (fade == 0.0f) { V3 c = rawQ > 0.0f ? b : a; for (int i = 0; i < n; i++) add1(v, n, i, c); return; }
        const F e = fmaxF(F(0.5f), O(edge)) / F(n), invE = 1.0f / e, qe = q * (1.0f + e);
        const F mid = F(n - 1) / 2.0f, invHalf = 1.0f / (F(n) / 2.0f), invN = 1.0f / F(n);
        for (int i = 0; i < n; i++) {
            F pos = style == OPT_center ? fabsF(F(i) - mid) * invHalf : F(i) * invN;
            add1(v, n, i, mix3(a, b, clampF((qe - pos) * invE, F(0.0f), F(1.0f))));
        }
        return;
    }
    V3 c;
    if (style == OPT_cut || fade == 0.0f) c = rawQ > 0.0f ? b : a;
    else if (style == OPT_dark) c = q < 0.5f ? scale3(a, perc(1.0f - q * 2.0f)) : scale3(b, perc(q * 2.0f - 1.0f));
    else c = mix3(a, b, q);
    for (int i = 0; i < n; i++) add1(v, n, i, c);
}

// ---------------------------------------------------------------- wipe
void Engine::fxWipe(float tf, float dtf, Color* v) {
    const int n = n_;
    const F t = tf, sp = O(speed);
    if (SEL(style) == OPT_stack) {
        F x = F(stX_) + sp * F(dtf);
        while (x >= F(n - 1 - (int32_t)stH_) && stH_ < n) { x -= F(n - 1 - (int32_t)stH_); stH_++; }
        if (stH_ >= n) { stH_ = 0; x = 0.0f; stK_++; }
        stX_ = raw(x);
        const V3 nu = ld(C_[seqI((int32_t)(stK_ + 1))]), old = ld(C_[seqI((int32_t)stK_)]);
        for (int i = 0; i < n; i++) add1(v, n, i, i >= n - (int32_t)stH_ ? nu : old);
        addF(v, n, x, nu, F(1.0f));
        return;
    }
    const bool forever = o_[oi_[K_pause]] >= INF;
    const F fillT = F(n) / sp, L = forever ? F(INF) : fillT + O(pause), edge = O(edge);
    const int32_t step = forever ? 0 : ifloor(t / L);
    const F p = fminF(F(n) + edge, (t - F(step) * L) * sp);
    const V3 nu = ld(C_[seqI(step + 1)]), old = ld(C_[seqI(step)]);
    const F invE = 1.0f / fmaxF(F(0.001f), edge), mid = F(n - 1) / 2.0f;
    const uint8_t style = SEL(style);
    const bool flipSide = (step & 1) && style == OPT_ends;
    for (int i = 0; i < n; i++) {
        F pos = style == OPT_center ? fabsF(F(i) - mid) * 2.0f : flipSide ? F(n - 1 - i) : F(i);
        add1(v, n, i, mix3(old, nu, clampF((p - pos) * invE, F(0.0f), F(1.0f))));
    }
}

// ---------------------------------------------------------------- eyes
void Engine::fxEyes(float tf, float dtf, Color* v) {
    const int n = n_;
    const F t = tf, dt = dtf, count = O(count);
    const int32_t sz = iround(O(size)), gap = iround(O(gap));
    const bool forever = o_[oi_[K_life]] >= INF;
    if (nEyes_ < capEyes_ && F(rnd()) < dt * 1.2f * count) {
        Eye e;
        e.life = forever ? INF : raw(O(life) * (0.6f + 0.8f * F(rnd())));
        int32_t room = n - gap - sz * 2;
        e.x = (int16_t)rndIdx((uint32_t)(room < 1 ? 1 : room));
        e.t0 = tf;
        e.p = rnd();
        e.c = rndPick();
        eyes_[nEyes_++] = e;
    }
    uint16_t m = 0;
    for (uint16_t j = 0; j < nEyes_; j++) if (t - F(eyes_[j].t0) < F(eyes_[j].life)) eyes_[m++] = eyes_[j];
    nEyes_ = m;
    const F per = O(blinkEvery), fadeIn = O(fadeIn), invFade = 1.0f / fadeIn, blinkLen = fminF(F(0.18f), per / 3.0f);
    const bool blinks = per < INF;
    for (uint16_t j = 0; j < nEyes_; j++) {
        const Eye& e = eyes_[j];
        const F a = t - F(e.t0);
        const bool blinking = blinks && a > fadeIn && fmodF(a + F(e.p) * per, per) < blinkLen;
        if (blinking) continue; // env 0 adds nothing
        const F env = clampF(fminF(a * invFade, (F(e.life) - a) * invFade), F(0.0f), F(1.0f));
        const V3 c = ld(C_[e.c]);
        for (int32_t q = 0; q < sz; q++) { add(v, n, e.x + q, c, env); add(v, n, e.x + sz + gap + q, c, env); }
    }
}

// ---------------------------------------------------------------- snow
void Engine::fxSnow(float tf, float dtf, Color* v) {
    const int n = n_;
    const F t = tf, dt = dtf, nF = F(n);
    if (!flakesInit_) {
        for (uint16_t k = 0; k < nFlakes_; k++) flakes_[k] = raw(F(rnd()) * nF);
        flakeSalt_ = rnd32();
        flakesInit_ = true;
    }
    const F drift = O(drift);
    if (ON(gust) && F(rnd()) < dt * O(gust) / 60.0f) { snowGt_ = tf; snowGd_ = F(rnd()) < 0.5f ? -1.0f : 1.0f; snowHasGt_ = true; }
    const F g = snowHasGt_ ? fexp(-(t - F(snowGt_)) / 1.2f) * fmaxF(F(6.0f), drift * 6.0f) * F(snowGd_) : F(0.0f);
    const F w = F(TWO_PI_F) / O(twCycle), tw = O(tw), tw0 = 1.0f - tw;
    const int32_t size = iround(O(size));
    const int32_t salt = (int32_t)flakeSalt_;
    for (uint16_t k = 0; k < nFlakes_; k++) {
        // fx.js draws these four from Math.random when the flakes are made; here they come from a hash
        const uint32_t h = hash32(k, salt);
        const F vel = ((h & 1) ? F(-1.0f) : F(1.0f)) * (0.4f + hashF(k, salt + 1) * 1.2f);
        const F ph = hashF(k, salt + 2) * 7.0f, r = 0.7f + hashF(k, salt + 3) * 0.6f;
        F x = F(flakes_[k]) + (vel * drift + g) * dt;
        if (x >= nF || x < 0.0f) x = fmodF(x, nF);
        flakes_[k] = raw(x);
        addW(v, n, x, ld(C_[seqI(k)]), tw0 + tw * (0.5f + 0.5f * fsin(t * w * r + ph)), size);
    }
}

// ---------------------------------------------------------------- drip
void Engine::fxDrip(float tf, Color* v) {
    const int n = n_;
    const F t = tf, every = O(every);
    if (!hasNx_ || t > F(nx_) || F(nx_) - t > every * 2.0f) {
        Drop d; d.t0 = tf; d.c = ON(cycle) ? seqI((int32_t)(dripK_++ & 0x7FFFFFFFu)) : 0;
        pushKeepNewest(drops_, nDrops_, capDrops_, d);
        nx_ = raw(t + every * (0.6f + 0.8f * F(rnd()))); hasNx_ = true;
    }
    const F g = F(n) * 1.3f * O(gravity), sw = O(swell);
    const int32_t tr = iround(O(trail));
    const F invTr = 1.0f / F(tr), lastX = F(n - 1);
    const bool splash = ON(splash);
    uint16_t m = 0;
    for (uint16_t j = 0; j < nDrops_; j++) {
        const Drop d = drops_[j];
        const F a = t - F(d.t0);
        const V3 c = ld(C_[d.c]);
        if (a < sw) { add(v, n, 0, c, a / sw); add(v, n, 1, c, a / sw / 2.0f); drops_[m++] = d; continue; }
        const F fa = a - sw, x = 0.5f * g * fa * fa;
        if (x >= lastX) { if (splash) pushKeepNewest(splash_, nSplash_, capSplash_, tf); continue; }
        const F stretch = 1.0f + x / 20.0f;
        for (int32_t q = 0; q < tr; q++) addF(v, n, fmaxF(F(0.0f), x - F(q) * stretch), c, 1.0f - F(q) * invTr * 0.85f);
        drops_[m++] = d;
    }
    nDrops_ = m;
    m = 0;
    for (uint16_t j = 0; j < nSplash_; j++) if (t - F(splash_[j]) < 0.5f) splash_[m++] = splash_[j];
    nSplash_ = m;
    const V3 W = ld(WHITE);
    for (uint16_t j = 0; j < nSplash_; j++) {
        const F k = 1.0f - (t - F(splash_[j])) / 0.5f;
        for (int32_t q = 0; q < 3; q++) add(v, n, n - 1 - q, W, k * (1.0f - F(q) * 0.3f));
    }
}

// ---------------------------------------------------------------- fire
void Engine::fxFire(float dtf, Color* v) {
    const int n = n_, m = heatM_;
    if (!m) return;
    float* h = heat_;
    F acc = fminF(F(acc_) + F(dtf), F(0.5f));
    const F cool = (0.9f / F(m) + 0.02f) * O(cool), spark = O(spark), zoneM = fminF(F(m), O(zone));
    const F TICK = 1.0f / 40.0f;
    while (acc > TICK) {
        acc -= TICK;
        for (int i = 0; i < m; i++) h[i] = raw(fmaxF(F(0.0f), F(h[i]) - F(rnd()) * cool));
        for (int i = m - 1; i >= 2; i--) h[i] = raw((F(h[i - 1]) + 2.0f * F(h[i - 2])) / 3.0f);
        if (F(rnd()) < spark) {
            int32_t y = (int32_t)rndFloorMul(raw(zoneM));
            const F boost = 0.55f + F(rnd()) * 0.4f;
            if (y >= 0 && y < m) h[y] = raw(fminF(F(1.0f), F(h[y]) + boost));
        }
    }
    acc_ = raw(acc);
    const Color* ramp; Color own[5];
    int R2;
    if (nC_ >= 3) {
        own[0] = FIRE_RAMP[0];
        int c = nC_ < 4 ? nC_ : 4;
        for (int i = 0; i < c; i++) own[i + 1] = C_[i];
        ramp = own; R2 = c;
    } else { ramp = FIRE_RAMP; R2 = 4; }
    const uint8_t origin = SEL(origin);
    const F mid = F(n - 1) / 2.0f, R2F = F(R2);
    for (int i = 0; i < n; i++) {
        int32_t d = origin == OPT_one ? i : origin == OPT_center ? ifloor(fabsF(F(i) - mid)) : (i < n - 1 - i ? i : n - 1 - i);
        F hh = F(h[d < m - 1 ? d : m - 1]) * R2F;
        int32_t k = ifloor(hh);
        if (k > R2 - 1) k = R2 - 1;
        add1(v, n, i, mix3(ld(ramp[k]), ld(ramp[k + 1]), hh - F(k)));
    }
}

// ---------------------------------------------------------------- juggle (deferred in fx.js, ported anyway)
void Engine::fxJuggle(float tf, float dtf, Color* v) {
    const int n = n_;
    float* b = jb_;
    const F k = fexp(-F(dtf) * O(trailFade));
    for (int i = 0; i < n * 3; i++) b[i] = raw(F(b[i]) * k);
    const F dots = O(dots), t = tf;
    for (int32_t j = 0; F(j) < dots; j++) {
        int32_t x = iround((fsin(t * F(j + 7) * 0.11f) * 0.5f + 0.5f) * F(n - 1));
        const Color& c = C_[seqI(j)];
        if (x < 0 || x >= n) continue;
        b[x * 3] = c.r; b[x * 3 + 1] = c.g; b[x * 3 + 2] = c.b;
    }
    for (int i = 0; i < n; i++) { v[i].r = raw(F(v[i].r) + F(b[i * 3])); v[i].g = raw(F(v[i].g) + F(b[i * 3 + 1])); v[i].b = raw(F(v[i].b) + F(b[i * 3 + 2])); }
}

// ---------------------------------------------------------------- ripple (deferred)
void Engine::fxRipple(float tf, float dtf, Color* v) {
    const int n = n_;
    const F t = tf, life = O(life);
    if (F(rnd()) < F(dtf) * O(rate)) {
        Particle p; p.a = raw(F(rnd()) * F(n)); p.b = tf; p.c = rndPick(); p.c2 = p.c;
        pushKeepNewest(parts_, nParts_, capParts_, p);
    }
    uint16_t m = 0;
    for (uint16_t j = 0; j < nParts_; j++) if (t - F(parts_[j].b) < life) parts_[m++] = parts_[j];
    nParts_ = m;
    const F sp = 9.0f * O(ringSpeed);
    for (uint16_t j = 0; j < nParts_; j++) {
        const F a = t - F(parts_[j].b), d = a * sp, q = 1.0f - a / life, k = q * q;
        const V3 c = ld(C_[parts_[j].c]);
        addF(v, n, F(parts_[j].a) + d, c, k); addF(v, n, F(parts_[j].a) - d, c, k);
    }
}

// ---------------------------------------------------------------- dissolve (deferred)
void Engine::fxDissolve(float tf, Color* v) {
    const int n = n_;
    const F t = tf, hold = O(hold);
    const int32_t cy = ifloor(t / hold);
    const F p = (t - F(cy) * hold) / (hold * 0.8f);
    const uint64_t thr = thrLess(raw(p));
    if (ON(paintOver)) {
        const V3 nu = ld(C_[seqI(cy + 1)]), old = ld(C_[seqI(cy)]);
        for (int i = 0; i < n; i++) add1(v, n, i, hash32(i, cy) < thr ? nu : old);
        return;
    }
    const bool fill = imod(cy, 2) == 0;
    const V3 c = ld(C_[seqI(ifloor(F(cy) / 2.0f))]);
    for (int i = 0; i < n; i++) { bool on = hash32(i, cy) < thr; if (fill ? on : !on) add1(v, n, i, c); }
}

// ---------------------------------------------------------------- balls (deferred)
void Engine::fxBalls(float tf, Color* v) {
    const int n = n_;
    const F t = tf, count = O(count), dur = O(dur);
    for (int32_t k = 0; F(k) < count; k++) {
        const F T2 = dur * (1.0f + F(k) * 0.22f), ph = fmodF(t + F(k) * 1.3f, T2) / T2;
        const F h = fabsF(fsin(PI_F * 5.0f * fpow(ph, F(0.8f)))) * fpow(1.0f - ph, F(1.5f));
        addF(v, n, h * F(n - 2), ld(C_[seqI(k)]), F(1.0f));
    }
}

// ---------------------------------------------------------------- popcorn (deferred)
void Engine::fxPopcorn(float dtf, Color* v) {
    const int n = n_;
    const F dt = dtf, nF = F(n);
    if (F(rnd()) < dt * O(rate)) {
        Particle p; p.a = 0.0f;
        p.b = raw((0.6f + F(rnd()) * 0.6f) * fsqrt(O(height)) * fsqrt(F(2.0f) * nF * 1.6f * nF));
        p.c = rndPick(); p.c2 = p.c;
        pushKeepNewest(parts_, nParts_, capParts_, p);
    }
    uint16_t m = 0;
    const F g = nF * 1.6f * dt;
    for (uint16_t j = 0; j < nParts_; j++) {
        Particle p = parts_[j];
        p.a = raw(F(p.a) + F(p.b) * dt);
        p.b = raw(F(p.b) - g);
        if (F(p.a) >= 0.0f) parts_[m++] = p;
    }
    nParts_ = m;
    for (uint16_t j = 0; j < nParts_; j++) addF(v, n, fminF(nF - 1.01f, F(parts_[j].a)), ld(C_[parts_[j].c]), F(1.0f));
}

// ---------------------------------------------------------------- fireflies
// Per-light fireflies: dark, rising, falling. A glowing one sometimes moves to a dark neighbor: its light
// fades across from one to the other.
// m: bits 0..23 the peak's random bits, 24..25 the state, 26..29 the color. Bit 30 on a glowing fly: it is
// on its way to a neighbor, bit 31 saying which (set = the next light). Bit 30 on a dark light: it is held
// for a fly that is coming, and its r is how far along that fly is (fx.js hop, held and h).
namespace {
const uint32_t FLY_ST = 3u << 24, FLY_MOVE = 1u << 30, FLY_NEXT = 1u << 31;
const float FLY_GLIDE = 0.6f, FLY_GLIDE_SHARE = 0.5f, FLY_ARRIVED = 0.9999f; // fx.js
}
void Engine::fxFireflies(float dtf, Color* v) {
    const int n = n_;
    const F dt = dtf, rise = O(rise), fade = O(fade), peakVar = O(peakVar), drift = O(drift);
    const F wake = 1.0f - fexp(-dt * 0.42f * O(count)), hop = dt * drift;
    const F glide = dt / (drift * FLY_GLIDE > FLY_GLIDE_SHARE ? F(FLY_GLIDE_SHARE) / drift : F(FLY_GLIDE));
    Firefly* ff = ff_;
    for (int i = 0; i < n; i++) {
        Firefly& f = ff[i];
        uint32_t st = (f.m >> 24) & 3u;
        if (st == 0) {
            if (!(f.m & FLY_MOVE) && F(rnd()) < wake) {
                const uint32_t c = rndPick();
                const uint32_t pr = rnd32() >> 8; // Math.random() for the peak, kept as its 24 bits
                const F pk = 1.0f - peakVar * (F((int32_t)pr) * 5.96046448e-8f);
                f.r = raw(pk / (rise * (0.5f + F(rnd()))));
                st = 1;
                f.m = pr | (st << 24) | (c << 26);
            }
        } else if (st == 1) {
            const F pk = 1.0f - peakVar * (F((int32_t)(f.m & 0xFFFFFFu)) * 5.96046448e-8f);
            F b = F(f.b) + F(f.r) * dt;
            if (b >= pk) {
                b = pk; st = 2;
                f.r = raw(pk / (fade * (0.4f + 1.2f * F(rnd()))));
                f.m = (f.m & ~FLY_ST) | (st << 24);
            }
            f.b = raw(b);
        } else {
            F b = F(f.b) - F(f.r) * dt;
            if (b <= 0.0f) {
                b = 0.0f; st = 0;
                if (f.m & FLY_MOVE) { // it went out on the way: the light it was moving to is free again
                    Firefly& g = ff[i + ((f.m & FLY_NEXT) ? 1 : -1)];
                    g.m &= ~FLY_MOVE; g.r = 0.0f;
                }
                f.m &= ~(FLY_ST | FLY_MOVE | FLY_NEXT);
            }
            f.b = raw(b);
        }
        if (!st) continue;
        if (f.m & FLY_MOVE) {
            const int j = i + ((f.m & FLY_NEXT) ? 1 : -1);
            Firefly& g = ff[j];
            const F h = F(g.r) + glide;
            g.r = raw(h);
            if (h >= FLY_ARRIVED) {
                // it has arrived; as in fx.js, one that moved forward skips its new light, so it isn't stepped twice
                g.r = 0.0f; g.m &= ~FLY_MOVE;
                f.m &= ~(FLY_MOVE | FLY_NEXT);
                const Firefly tmp = ff[i]; ff[i] = ff[j]; ff[j] = tmp;
                if (j > i) i++;
            }
        } else if (F(rnd()) < hop) {
            const int j = i + (F(rnd()) < 0.5f ? -1 : 1);
            if (j >= 0 && j < n && !(ff[j].m & (FLY_ST | FLY_MOVE))) {
                f.m |= FLY_MOVE | (j > i ? FLY_NEXT : 0u);
                ff[j].m |= FLY_MOVE; ff[j].r = 0.0f;
            }
        }
    }
    for (int i = 0; i < n; i++) {
        const Firefly& f = ff[i];
        const F b = F(f.b);
        if (!(b > 0.0f)) continue;
        const V3 c = ld(C_[(f.m >> 26) & 15u]);
        if (!(f.m & FLY_MOVE)) { add(v, n, i, c, perc(b)); continue; }
        // on its way: its light is shared between the two, easing from one to the other
        const int j = i + ((f.m & FLY_NEXT) ? 1 : -1);
        const F h = F(ff[j].r), e = h * h * (3.0f - 2.0f * h), k = perc(b);
        add(v, n, i, c, k * (1.0f - e));
        add(v, n, j, c, k * e);
    }
}

// ---------------------------------------------------------------- wander
// Wander Blends: the palette slides along the strand; each light reads it at its own offset and
// eases toward that color. The offset s.sh is kept as an integer and a fraction.
void Engine::fxWander(float dtf, Color* v) {
    const int n = n_, L = nC_;
    const F dt = dtf, STEP = WALK_STEP, r = O(restless) * 2.5f;
    if (!wInit_) {
        const F sh = F(rnd()) * 256.0f; // exact: 24 random bits times 256
        const int32_t si = ifloor(sh);
        wShI_ = (uint8_t)si; wShF_ = raw(sh - F(si));
        wWr_ = 6.0f; wAcc_ = 0.0f; w0_ = true; wInit_ = true;
        for (int j = 0; j < L; j++) { wCur_[j] = C_[j]; wTo_[j] = (uint8_t)j; }
        if (wWw_) for (int j = 0; j < L; j++) wWw_[j] = w_[j]; // s.ww; s.wwTo[j] is w_[wTo_[j]]
    }
    F acc = fminF(F(wAcc_) + dt, F(0.5f));
    if (acc >= STEP) {
        const F kWr = 0.5f * r * F(WALK_D), kWo = 3.0f * r * F(WALK_D);
        const bool swaps = o_[oi_[K_swapEvery]] < INF && L > 1;
        const F swapP = STEP / O(swapEvery);
        const F K = 0.0334462114f; // 1 - .96 ** d
        while (acc >= STEP) {
            acc -= STEP;
            if (r > 0.0f) {
                wWr_ = raw(clampF(F(wWr_) + (F(rnd()) - 0.5f) * kWr, F(2.0f), F(12.0f)));
                for (int i = 0; i < n; i++) wo_[i] = raw(clampF(F(wo_[i]) + (F(rnd()) - 0.5f) * kWo, F(-40.0f), F(40.0f)));
            }
            if (swaps && F(rnd()) < swapP) {
                const uint32_t a = rndIdx((uint32_t)L), z = rndIdx((uint32_t)L);
                const uint8_t tmp = wTo_[a]; wTo_[a] = wTo_[z]; wTo_[z] = tmp;
            }
            for (int j = 0; j < L; j++) {
                const Color& to = C_[wTo_[j]];
                Color& c = wCur_[j];
                c.r = raw(F(c.r) + (F(to.r) - F(c.r)) * K);
                c.g = raw(F(c.g) + (F(to.g) - F(c.g)) * K);
                c.b = raw(F(c.b) + (F(to.b) - F(c.b)) * K);
            }
            // weights travel with their colors when two colors trade places
            if (wWw_) for (int j = 0; j < L; j++) wWw_[j] = raw(F(wWw_[j]) + (F(w_[wTo_[j]]) - F(wWw_[j])) * K);
        }
    }
    wAcc_ = raw(acc);
    // s.sh = mod(s.sh + 1000 / 256 * s.wr * o.drift * dt, 256)
    F sf = F(wShF_) + 3.90625f * F(wWr_) * O(drift) * dt;
    const int32_t carry = ifloor(sf);
    sf = sf - F(carry);
    if (sf >= 1.0f) sf = F(0.0f); // a fraction that rounded up to 1
    wShF_ = raw(sf);
    wShI_ = (uint8_t)imod((int32_t)wShI_ + carry, 256);
    const F shI = F((int32_t)wShI_), per = 3.0f / O(stretch), scramble = O(scramble), LF = F(L);
    const F kk = w0_ || !(o_[oi_[K_smooth]] > 0.0f) ? F(1.0f) : 1.0f - fexp(-dt / O(smooth));
    w0_ = false;
    // the smoothed colors are uint16 (1 = 32768); each frame moves them kk of the way, kk as a
    // 32-bit fraction, with dithered rounding so slow blends don't stall
    const bool snap = !(kk < 1.0f);
    uint32_t kq = 0;
    if (!snap) { STRAND_CONV(); kq = (uint32_t)raw(kk * 4294967296.0f); }
    const F kPos = LF * 0.00390625f; // idx / 256 * L
    Bands bands; // fx.js bandPosW over the eased weights s.ww
    if (wWw_) {
        F wT = 0.0f;
        for (int j = 0; j < L; j++) wT = wT + F(wWw_[j]);
        bands.init(wWw_, L, wT);
    }
    uint8_t qw[16];
    for (int j = 0; j < 16; j++) qw[j] = quadwave8((uint32_t)((j + 1) * 16) & 255u); // ((i + 1) * 16) & 255 repeats every 16 lights
    for (int i = 0; i < n; i++) {
        const F x = shI + F(i) * per + scramble * F((int32_t)qw[i & 15]) + F(iround(F(wo_[i])));
        F idx = x - 256.0f * F(ifloor(x * 0.00390625f)); // mod(x, 256); x / 256 is exact as a multiply
        if (idx < 0.0f) idx += 256.0f;
        if (idx >= 256.0f) idx -= 256.0f;
        int32_t a; F fr;
        if (wWw_) bands.at(idx * 0.00390625f, a, fr);
        else { const F pos = idx * kPos; a = ifloor(pos); fr = pos - F(a); }
        const V3 c = mix3(ld(wCur_[imod(a, L)]), ld(wCur_[imod(a + 1, L)]), fr);
        const uint32_t h = hash32(i, (int32_t)(frame_ ^ 0x27d4eb2fu));
        const uint32_t dith[3] = { h, (h << 11) | (h >> 21), (h << 22) | (h >> 10) };
        const F ch[3] = { c.r, c.g, c.b };
        float* out = &v[i].r;
        for (int q = 0; q < 3; q++) {
            STRAND_CONV();
            const int32_t cq = (int32_t)raw(clampF(ch[q] * 32768.0f + 0.5f, F(0.0f), F(65535.0f)));
            uint16_t& w = wb_[i * 3 + q];
            int32_t nw = cq;
            if (!snap) nw = (int32_t)w + (int32_t)(((int64_t)(cq - (int32_t)w) * kq + dith[q]) >> 32);
            w = (uint16_t)nw;
            out[q] = raw(F(out[q]) + F(nw) * 3.05175781e-5f);
        }
    }
}

// ---------------------------------------------------------------- embers
// Sparks thrown from a flickering bed; each cools as it travels. Simulated in fixed 1/20 s steps.
void Engine::fxEmbers(float dtf, Color* v) {
    const int n = n_;
    const F STEP = WALK_STEP, nF = F(n);
    F acc = fminF(F(eAcc_) + F(dtf), F(0.5f));
    if (acc >= STEP) {
        const F cool = fexp(-STEP / O(life));
        // step * rate. rate / 20 rounds correctly, so its ceiling (the number of spawn tries) is
        // always fx.js's, even when step * rate is a whole number
        const F q0 = O(rate) / 20.0f;
        const F kx = nF / 40.0f * O(speed) * STEP / 0.06f; // p.u / .06 * L * o.speed * step
        const F M = 0.995831609f, kU = 0.025f;              // .995 ** d, .03 * d
        while (acc >= STEP) {
            acc -= STEP;
            for (F q = q0; q > 0.0f; q -= 1.0f) {
                if (F(rnd()) < q && nMotes_ < capMotes_) {
                    Mote p;
                    p.x = raw(F(rnd()) * 2.0f);
                    p.u = raw(0.12f + F(rnd()) * 0.35f);
                    p.h = raw(0.7f + F(rnd()) * 0.3f);
                    motes_[nMotes_++] = p;
                }
            }
            for (uint16_t i = 0; i < eBedN_; i++) {
                STRAND_CONV();
                eBed_[i] = (uint16_t)raw((0.15f + F(rnd()) * 0.3f) * 65535.0f + 0.5f);
            }
            uint16_t m = 0;
            for (uint16_t j = 0; j < nMotes_; j++) {
                Mote p = motes_[j];
                p.x = raw(F(p.x) + F(p.u) * kx);
                p.u = raw(fmaxF(F(0.05f), F(p.u) * M + (F(rnd()) - 0.5f) * kU));
                p.h = raw(F(p.h) * cool);
                if (F(p.h) <= 0.06f || F(p.x) >= nF) continue;
                motes_[m++] = p;
            }
            nMotes_ = m;
        }
    }
    eAcc_ = raw(acc);
    // fx.js's heat map after the last step, built in the output's red channel at each light's output position
    const bool rev = ON(reverse);
    for (uint16_t i = 0; i < eBedN_; i++) v[rev ? n - 1 - i : i].r = raw(F((int32_t)eBed_[i]) * 1.52590219e-5f);
    for (uint16_t j = 0; j < nMotes_; j++) {
        const int32_t k = ifloor(F(motes_[j].x));
        if (k < 0 || k >= n) continue;
        float& hr = v[rev ? n - 1 - k : k].r;
        if (F(motes_[j].h) > F(hr)) hr = motes_[j].h;
    }
    const Color* ramp; Color own[5];
    int R2;
    if (SEL(colors) == OPT_palette) {
        own[0] = EMBER_RAMP[0];
        const int c = nC_ < 4 ? nC_ : 4;
        for (int i = 0; i < c; i++) own[i + 1] = C_[i];
        ramp = own; R2 = c;
    } else { ramp = EMBER_RAMP; R2 = 4; }
    const F R2F = F(R2);
    for (int i = 0; i < n; i++) {
        const F hx = fminF(F(1.0f), F(v[i].r)) * R2F;
        int32_t k = ifloor(hx);
        if (k > R2 - 1) k = R2 - 1;
        const V3 c = mix3(ld(ramp[k]), ld(ramp[k + 1]), hx - F(k));
        v[i].r = raw(c.r); v[i].g = raw(c.g); v[i].b = raw(c.b);
    }
}

// ---------------------------------------------------------------- rain
// Drops start slow at the top, speed up, leave a fading streak and land in a glowing pool.
void Engine::fxRain(float dtf, Color* v) {
    const int n = n_;
    const F dt = dtf, nF = F(n), Lw = nF / 40.0f, g = O(gravity);
    const F vmax = F(70.0f / 3.0f) * Lw * g, acc = F(100.0f / 9.0f) * Lw * g * g;
    const int32_t pool = rPool_;
    if (F(rnd()) < dt * O(rate) && nParts_ < capParts_) {
        Particle p; p.a = 0.0f; p.b = raw(F(10.0f / 3.0f) * Lw * g); p.c = rndPick(); p.c2 = p.c;
        parts_[nParts_++] = p;
    }
    // streaks fade: uint16 (1 = 65535) with dithered rounding, so slow fades still reach zero
    const F k = fexp(-dt / O(trail));
    STRAND_CONV();
    const uint32_t K = (uint32_t)raw(k * 65536.0f + 0.5f);
    for (int i = 0; i < n; i++) {
        const uint32_t h = hash32(i, (int32_t)(frame_ ^ 0x165667b1u));
        rb_[i] = (uint16_t)((rb_[i] * K + (h & 0xFFFFu)) >> 16);
    }
    rPl_ = raw(F(rPl_) * fexp(-dt / O(poolFade)));
    uint16_t m = 0;
    for (uint16_t j = 0; j < nParts_; j++) {
        Particle d = parts_[j];
        const F x0 = F(d.a);
        d.b = raw(fminF(vmax, F(d.b) + acc * dt));
        const F x = x0 + F(d.b) * dt;
        d.a = raw(x);
        int32_t e = ifloor(x);
        if (e > n - 1) e = n - 1;
        for (int32_t i = ifloor(x0); i <= e; i++) { rb_[i] = 65535; rc_[i] = d.c; }
        if (x < nF) { parts_[m++] = d; continue; }
        if (pool > 0) { rPl_ = 1.0f; rPc_ = d.c; }
    }
    nParts_ = m;
    for (int i = 0; i < n; i++) if (rb_[i]) add(v, n, i, ld(C_[rc_[i]]), perc(F((int32_t)rb_[i]) * 1.52590219e-5f));
    const F pl = F(rPl_);
    if (pl > 0.001f) {
        const V3 c = ld(C_[rPc_]);
        const F invPool = 0.6f / F(pool);
        for (int32_t j = 0; j < pool; j++) add(v, n, n - 1 - j, c, perc(pl * (1.0f - F(j) * invPool)));
    }
}

// ---------------------------------------------------------------- murmuration
// Soft flocks of palette color glide around the strand (it wraps), drifting and now and then
// turning back. Steering runs in fixed 1/20 s steps.
void Engine::fxMurmuration(float dtf, Color* v) {
    const int n = n_;
    const F dt = dtf, nF = F(n), Lw = nF / 40.0f, STEP = WALK_STEP;
    if (!motesInit_) {
        for (uint16_t k = 0; k < capMotes_; k++) {
            Mote f;
            f.x = raw(F(rnd()) * nF);
            f.u = raw((F(rnd()) - 0.5f) * 0.6f);
            f.h = raw(1.2f + F(rnd()) * 2.5f * Lw);
            motes_[k] = f;
        }
        nMotes_ = capMotes_; mAcc_ = 0.0f; motesInit_ = true;
    }
    F acc = fminF(F(mAcc_) + dt, F(0.5f));
    const F turnP = STEP * O(turn) / 60.0f, kU = 0.0416666679f; // .05 * d
    while (acc >= STEP) {
        acc -= STEP;
        for (uint16_t k = 0; k < nMotes_; k++) {
            Mote& f = motes_[k];
            F u = clampF(F(f.u) + (F(rnd()) - 0.5f) * kU, F(-0.7f), F(0.7f));
            if (F(rnd()) < turnP) u = -u;
            f.u = raw(u);
        }
    }
    mAcc_ = raw(acc);
    const F kp = Lw * O(speed) * dt / 0.06f; // f.u / .06 * L * o.speed * dt
    for (uint16_t k = 0; k < nMotes_; k++) motes_[k].x = raw(fmodF(F(motes_[k].x) + F(motes_[k].u) * kp, nF));
    // a = exp(-(dd / w)^2) > 1e-4 exactly when dd < w * sqrt(ln(1e4)), and perc(a) = exp(-2.2 (dd / w)^2).
    // Each flock walks out both ways from its center over just those lights (dd is the distance
    // around the loop: right up to n / 2, left short of it, so no light is visited twice). Along a
    // walk exp(-A d^2) follows g *= r, r *= exp(-2A), re-anchored with exp every 32 lights. Flocks
    // are taken in order, so each light still sums its flocks in fx.js's order.
    const F size = O(size), half = nF * 0.5f;
    for (uint16_t k = 0; k < nMotes_; k++) {
        const Mote& f = motes_[k];
        const F p = F(f.x), w = F(f.h) * size, invW = 1.0f / w, A = 2.2f * invW * invW;
        const F reach = w * 3.03485193f, q = fexp(-2.0f * A);
        const V3 c = ld(C_[seqI(k)]);
        int32_t jr = ifloor(p);
        if (F(jr) < p) jr++; // first light at or right of p
        for (int side = 1; side >= -1; side -= 2) {
            int32_t j = side > 0 ? jr : jr - 1;
            int32_t i = imod(j, n);
            F g = 0.0f, r = 0.0f;
            for (int32_t cnt = 0;; cnt++, j += side) {
                const F d = side > 0 ? F(j) - p : p - F(j);
                if (!(d < reach) || (side > 0 ? d > half : !(d < half))) break;
                if (!(cnt & 31)) { g = fexp(-A * d * d); r = fexp(-A * (2.0f * d + 1.0f)); }
                add(v, n, i, c, g);
                g = g * r; r = r * q;
                i += side;
                if (i == n) i = 0; else if (i < 0) i = n - 1;
            }
        }
    }
}

// ---------------------------------------------------------------- simple effects: solid, gradient, static, blends
void Engine::fxSolid(Color* v) {
    const Color c = C_[0];
    for (int i = 0; i < n_; i++) v[i] = c;
}
// gradient and static: each light's color was worked out in configure()
void Engine::fxImage(Color* v) {
    const uint8_t* p = img_;
    for (int i = 0; i < n_; i++, p += 3) { v[i].r = raw(gammaLin(p[0])); v[i].g = raw(gammaLin(p[1])); v[i].b = raw(gammaLin(p[2])); }
}
// The palette table slides along the strand; each light reads it at its own offset and eases toward
// that color, in screen values.
void Engine::fxBlends(float dtf, Color* v) {
    const int n = n_;
    const F dt = dtf;
    if (!wInit_) {
        const F sh = F(rnd()) * 256.0f; // exact: 24 random bits times 256
        const int32_t si = ifloor(sh);
        wShI_ = (uint8_t)si; wShF_ = raw(sh - F(si));
        w0_ = true; wInit_ = true;
    }
    // s.bsh = mod(s.bsh + 1000 / 256 * 6 * dt, 256)
    F sf = F(wShF_) + 23.4375f * dt;
    const int32_t carry = ifloor(sf);
    sf = sf - F(carry);
    if (sf >= 1.0f) sf = F(0.0f); // a fraction that rounded up to 1
    wShF_ = raw(sf);
    wShI_ = (uint8_t)imod((int32_t)wShI_ + carry, 256);
    // each 60 ms of real time (dt / speed) a light keeps .5 + .42 * soft of its distance to its color
    F kk = w0_ ? F(1.0f) : 1.0f - fpow(0.5f + 0.42f * O(soft), dt / (F(spd_) * 0.06f));
    w0_ = false;
    if (kk < 0.0f) kk = F(0.0f);
    const bool snap = !(kk < 1.0f);
    uint32_t kq = 0;
    if (!snap) { STRAND_CONV(); kq = (uint32_t)raw(kk * 4294967296.0f); }
    uint8_t qw[16];
    for (int j = 0; j < 16; j++) qw[j] = quadwave8((uint32_t)((j + 1) * 16) & 255u); // ((i + 1) * 16) & 255 repeats every 16 lights
    const uint32_t sh = wShI_;
    for (int i = 0; i < n; i++) {
        const uint8_t* tg = img_ + ((sh + 3u * (uint32_t)i + qw[i & 15]) & 255u) * 3;
        const uint32_t h = hash32(i, (int32_t)(frame_ ^ 0x3c6ef372u));
        const uint32_t dith[3] = { h, (h << 11) | (h >> 21), (h << 22) | (h >> 10) };
        float* out = &v[i].r;
        for (int q = 0; q < 3; q++) {
            const int32_t cq = (int32_t)tg[q] << 8;
            uint16_t& w = bl_[i * 3 + q];
            int32_t nw = cq;
            if (!snap) nw = (int32_t)w + (int32_t)(((int64_t)(cq - (int32_t)w) * kq + dith[q]) >> 32);
            w = (uint16_t)nw;
            out[q] = raw(gammaLin16((uint32_t)nw));
        }
    }
}

// ---------------------------------------------------------------- layers (fx.js renderLayers)
namespace {
// p (a layer's light, already times its level) over o: fx.js composite()
STRAND_HOT inline void layOver(Color& o, F r, F g, F b) {
    const F m = fmaxF(r, fmaxF(g, b)) * 1.5f;
    if (m >= 1.0f) { o.r = raw(r); o.g = raw(g); o.b = raw(b); return; } // covers it whole
    const F keep = 1.0f - m;
    o.r = raw(F(o.r) * keep + r); o.g = raw(F(o.g) * keep + g); o.b = raw(F(o.b) * keep + b);
}

// 16-bit floats (IEEE half: 11 significant bits, 6e-8 to 65504) for the compact frame. Light is never
// negative; anything below 0 or not a number is kept as 0, anything too bright as the brightest.
// Bit work only: no float library calls.
STRAND_HOT inline uint16_t toHalf(float f) {
    uint32_t x; memcpy(&x, &f, 4);
    if (x & 0x80000000u) return 0;
    const uint32_t m = x & 0x7FFFFFu;
    const int32_t e = (int32_t)(x >> 23) - 112;                 // the half's exponent field
    if (e >= 31) return (x >> 23) == 255 && m ? 0 : 0x7BFF;     // NaN: dark. Too bright, infinite: the brightest
    if (e <= 0) {                                               // below the smallest normal half
        if (e < -10) return 0;
        const int sh = 14 - e;
        return (uint16_t)(((m | 0x800000u) + (1u << (sh - 1))) >> sh);
    }
    const uint32_t h = ((uint32_t)e << 10) + ((m + 0x1000u) >> 13);
    return (uint16_t)(h > 0x7BFFu ? 0x7BFFu : h);
}
STRAND_HOT inline float fromHalf(uint16_t h) {
    uint32_t e = h >> 10, m = h & 0x3FFu, x;
    if (!e) {
        if (!m) return 0.0f;
        uint32_t s = 0;
        while (!(m & 0x400u)) { m <<= 1; s++; }
        x = ((113u - s) << 23) | ((m & 0x3FFu) << 13);
    } else x = ((e + 112u) << 23) | (m << 13);
    float f; memcpy(&f, &x, 4);
    return f;
}
// the same over a light of the compact frame (o: its three halves)
STRAND_HOT inline void layOverH(uint16_t* o, F r, F g, F b) {
    const F m = fmaxF(r, fmaxF(g, b)) * 1.5f;
    if (m >= 1.0f || !(o[0] | o[1] | o[2])) { o[0] = toHalf(raw(r)); o[1] = toHalf(raw(g)); o[2] = toHalf(raw(b)); return; } // covers it whole, or nothing is under it
    const F keep = 1.0f - m;
    o[0] = toHalf(raw(F(fromHalf(o[0])) * keep + r)); o[1] = toHalf(raw(F(fromHalf(o[1])) * keep + g)); o[2] = toHalf(raw(F(fromHalf(o[2])) * keep + b));
}
} // namespace

Stack::Stack() : scratch_(0), own_(0), acc_(0), scratchN_(0), budget_(0), n_(0), nL_(0), asked_(0), mode_(0), stopped_(false), callerFrame_(false) { memset(L_, 0, sizeof(L_)); }
Stack::~Stack() { release(); }
void Stack::freeFrame() {
    if (scratch_) free(scratch_);
    if (own_) free(own_);
    if (acc_) free(acc_);
    scratch_ = 0; own_ = 0; acc_ = 0; scratchN_ = 0; mode_ = 0;
}
void Stack::release() {
    for (uint8_t k = 0; k < LAYER_MAX; k++) Engine::destroy(L_[k].eng);
    memset(L_, 0, sizeof(L_));
    freeFrame();
    nL_ = 0; asked_ = 0; stopped_ = false;
}
void Stack::begin(uint16_t n, size_t budget, bool callerFrame) {
    release();
    n_ = n > STRAND_MAX_LEDS ? STRAND_MAX_LEDS : n;
    budget_ = budget;
    callerFrame_ = callerFrame;
}
size_t Stack::layerBytes(uint8_t k) const { return k < nL_ && L_[k].eng ? sizeof(Engine) + L_[k].eng->stateBytes() : 0; }
// The frame memory the layers need: how long the scratch is, and (for the stack's own frame) whether
// the compact frame is the smaller.
void Stack::plan(bool own, uint16_t& scratchN, bool& compact) const {
    uint16_t notDirect = 0, any = 0; // the longest layer that needs the scratch in a plain frame, and in a compact one
    for (uint8_t k = 0; k < nL_; k++) {
        const Layer& L = L_[k];
        if (!L.eng) continue;
        if (L.m > any) any = L.m;
        if (!L.direct && L.m > notDirect) notDirect = L.m;
    }
    compact = own && (size_t)n_ * 12 + (size_t)notDirect * 12 > (size_t)n_ * 6 + (size_t)any * 12;
    scratchN = compact ? any : notDirect;
}
size_t Stack::frameBytes() const {
    if (mode_) return (size_t)scratchN_ * sizeof(Color) + (own_ ? (size_t)n_ * sizeof(Color) : 0) + (acc_ ? (size_t)n_ * 6 : 0);
    uint16_t sN; bool c;
    plan(!callerFrame_, sN, c);
    return (size_t)sN * sizeof(Color) + (callerFrame_ ? 0 : (size_t)n_ * (c ? 6 : sizeof(Color)));
}
bool Stack::compact() const {
    if (mode_) return mode_ == 3;
    uint16_t sN; bool c;
    plan(!callerFrame_, sN, c);
    return c;
}
size_t Stack::stateBytes() const {
    size_t b = frameBytes();
    for (uint8_t k = 0; k < nL_; k++) b += layerBytes(k);
    return b;
}
void Stack::seed(uint8_t k, uint32_t s) { if (k < nL_ && L_[k].eng) L_[k].eng->seed(s); }
void Stack::restart() { for (uint8_t k = 0; k < LAYER_MAX; k++) L_[k].t = 0.0f; }

bool Stack::add(const Config& cfg, const Range* at, uint8_t nAt, float lvl) {
    if (asked_ < 255) asked_++;
    if (stopped_ || nL_ >= LAYER_MAX) { stopped_ = true; return false; }
    Layer& L = L_[nL_];
    memset(&L, 0, sizeof(L));
    L.lvl = lvl != lvl ? 1.0f : lvl < 0.0f ? 0.0f : lvl > 1.0f ? 1.0f : lvl;
    L.speed = cfg.speed > 0.0f ? cfg.speed : 1.0f;
    // its lights: the first AT_MAX ranges, clamped to the strand, as sorted runs with no overlap
    if (!nAt || !at) { if (n_) { L.at[0][0] = 0; L.at[0][1] = (uint16_t)(n_ - 1); L.nAt = 1; } }
    else for (uint8_t r = 0; r < nAt && r < AT_MAX; r++) {
        int32_t a = at[r].first < at[r].last ? at[r].first : at[r].last, b = at[r].first < at[r].last ? at[r].last : at[r].first;
        if (a < 0) a = 0;
        if (b > (int32_t)n_ - 1) b = (int32_t)n_ - 1;
        if (a > b) continue; // misses the strand
        // take out every run it overlaps or touches, growing it to cover them, then put it in order
        uint8_t m = 0;
        for (uint8_t j = 0; j < L.nAt; j++) {
            if ((int32_t)L.at[j][0] <= b + 1 && (int32_t)L.at[j][1] >= a - 1) { if (L.at[j][0] < a) a = L.at[j][0]; if (L.at[j][1] > b) b = L.at[j][1]; }
            else { L.at[m][0] = L.at[j][0]; L.at[m][1] = L.at[j][1]; m++; }
        }
        uint8_t k = m;
        while (k > 0 && (int32_t)L.at[k - 1][0] > a) { L.at[k][0] = L.at[k - 1][0]; L.at[k][1] = L.at[k - 1][1]; k--; }
        L.at[k][0] = (uint16_t)a; L.at[k][1] = (uint16_t)b;
        L.nAt = (uint8_t)(m + 1);
    }
    for (uint8_t j = 0; j < L.nAt; j++) L.m = (uint16_t)(L.m + L.at[j][1] - L.at[j][0] + 1);
    const uint8_t fx = cfg.fx < FX_COUNT ? cfg.fx : (uint8_t)FX_none, over = cfg.over < OVER_COUNT ? cfg.over : (uint8_t)OVER_none;
    if (fx == FX_solid && over == OVER_none) {
        // one color and nothing over it: no engine. The palette's first color, as configure() picks it.
        Color c = WHITE;
        if (cfg.nC) c = cfg.C[0];
        else for (uint8_t i = 0; i < cfg.nSeq; i++) if (!(cfg.seqFlags[i] & COLOR_OFF)) { c = cfg.seqC[i]; break; }
        L.solid.r = raw(F(c.r) * F(L.lvl)); L.solid.g = raw(F(c.g) * F(L.lvl)); L.solid.b = raw(F(c.b) * F(L.lvl));
    } else if (L.m) {
        L.direct = nL_ == 0 && L.nAt == 1;
        L.eng = Engine::create();
        if (!L.eng || !L.eng->configure(cfg, L.m)) { Engine::destroy(L.eng); memset(&L, 0, sizeof(L)); stopped_ = true; return false; }
        // each layer its own random numbers; the bottom one keeps the engine's own seed, so a plain look plays as it always did
        if (nL_) L.eng->seed(0x9E3779B9u + nL_ * 0x85EBCA6Bu);
    }
    // with it the layers and the frame must stay inside the budget (the frame is only counted here: it is taken later, once)
    freeFrame();
    nL_++;
    if (budget_ && nL_ > 1 && stateBytes() > budget_) {
        nL_--;
        Engine::destroy(L.eng); memset(&L, 0, sizeof(L));
        stopped_ = true;
        return false;
    }
    return true;
}

// Takes the frame memory: for the stack's own frame (own) or for render() into the caller's.
// Without enough memory the top layer goes and the rest is tried again.
bool Stack::take(bool own) {
    freeFrame();
    for (;;) {
        uint16_t sN; bool c;
        plan(own, sN, c);
        bool ok = true;
        if (sN) { scratch_ = (Color*)malloc((size_t)sN * sizeof(Color)); ok = scratch_ != 0; }
        if (ok && own && n_) {
            if (c) { acc_ = (uint16_t*)malloc((size_t)n_ * 6); ok = acc_ != 0; }
            else { own_ = (Color*)malloc((size_t)n_ * sizeof(Color)); ok = own_ != 0; }
            if (ok) { if (c) memset(acc_, 0, (size_t)n_ * 6); else memset(own_, 0, (size_t)n_ * sizeof(Color)); }
        }
        if (ok) { scratchN_ = sN; mode_ = !own ? 1 : c ? 3 : 2; return true; }
        freeFrame();
        if (!nL_) return false;
        nL_--;
        Engine::destroy(L_[nL_].eng); memset(&L_[nL_], 0, sizeof(Layer));
        stopped_ = true;
    }
}
bool Stack::prepare() { return mode_ >= 2 || take(true); }

void Stack::advance(float dt, float* t, float* d) {
    for (uint8_t k = 0; k < nL_; k++) {
        Layer& L = L_[k];
        d[k] = raw(F(dt) * F(L.speed));
        L.t = raw(F(L.t) + F(d[k]));
        if (L.t > 86400.0f) L.t = 0.0f; // keep float time precise
        t[k] = L.t;
    }
}
void Stack::render(float dt, Color* out) {
    float t[LAYER_MAX], d[LAYER_MAX];
    advance(dt, t, d);
    renderAt(t, d, out);
}
void Stack::renderAt(const float* t, const float* dt, Color* out) {
    if (mode_ != 1) take(false); // (cannot fail for good: with no layer left it takes nothing)
    drawPlain(t, dt, out);
}
void Stack::frame(float dt) {
    float t[LAYER_MAX], d[LAYER_MAX];
    advance(dt, t, d);
    frameAt(t, d);
}

// One frame into a float frame: the caller's, or the stack's own plain one.
void Stack::drawPlain(const float* t, const float* dt, Color* out) {
    // a bottom layer on every light writes the whole frame itself
    if (!(nL_ && L_[0].direct && L_[0].m == n_)) memset(out, 0, sizeof(Color) * n_);
    for (uint8_t k = 0; k < nL_; k++) {
        const Layer& L = L_[k];
        if (!L.m) continue;
        const F lvl = L.lvl;
        if (L.direct) {
            Color* o = out + L.at[0][0];
            L.eng->render(t[k], dt[k], o);
            if (L.lvl != 1.0f) for (uint16_t i = 0; i < L.m; i++) { o[i].r = raw(F(o[i].r) * lvl); o[i].g = raw(F(o[i].g) * lvl); o[i].b = raw(F(o[i].b) * lvl); }
            continue;
        }
        if (!L.eng) {
            if (isDark(L.solid)) continue; // a black (or level 0) solid layer shows what is under it
            const F r = L.solid.r, g = L.solid.g, b = L.solid.b;
            for (uint8_t j = 0; j < L.nAt; j++) for (uint32_t i = L.at[j][0]; i <= L.at[j][1]; i++) layOver(out[i], r, g, b);
            continue;
        }
        L.eng->render(t[k], dt[k], scratch_);
        const Color* p = scratch_;
        const bool whole = L.lvl == 1.0f;
        for (uint8_t j = 0; j < L.nAt; j++) for (uint32_t i = L.at[j][0]; i <= L.at[j][1]; i++, p++) {
            if (isDark(*p)) continue; // dark: what is under it shows as it is
            if (whole) layOver(out[i], F(p->r), F(p->g), F(p->b));
            else layOver(out[i], F(p->r) * lvl, F(p->g) * lvl, F(p->b) * lvl);
        }
    }
}

void Stack::frameAt(const float* t, const float* dt) {
    if (mode_ < 2 && !take(true)) return;
    if (mode_ == 2) { drawPlain(t, dt, own_); return; }
    // compact: every layer draws into the scratch and is laid over the frame of halves
    memset(acc_, 0, (size_t)n_ * 6);
    for (uint8_t k = 0; k < nL_; k++) {
        const Layer& L = L_[k];
        if (!L.m) continue;
        if (!L.eng) {
            if (isDark(L.solid)) continue;
            const F r = L.solid.r, g = L.solid.g, b = L.solid.b;
            for (uint8_t j = 0; j < L.nAt; j++) for (uint32_t i = L.at[j][0]; i <= L.at[j][1]; i++) layOverH(acc_ + i * 3, r, g, b);
            continue;
        }
        L.eng->render(t[k], dt[k], scratch_);
        const Color* p = scratch_;
        const F lvl = L.lvl;
        const bool whole = L.lvl == 1.0f;
        for (uint8_t j = 0; j < L.nAt; j++) for (uint32_t i = L.at[j][0]; i <= L.at[j][1]; i++, p++) {
            if (isDark(*p)) continue;
            if (whole) layOverH(acc_ + i * 3, F(p->r), F(p->g), F(p->b));
            else layOverH(acc_ + i * 3, F(p->r) * lvl, F(p->g) * lvl, F(p->b) * lvl);
        }
    }
}

void Stack::read(uint16_t first, uint16_t count, Color* out) const {
    for (uint16_t k = 0; k < count; k++) {
        const uint32_t i = (uint32_t)first + k;
        if (i >= n_ || mode_ < 2) { out[k].r = out[k].g = out[k].b = 0.0f; continue; }
        if (mode_ == 2) out[k] = own_[i];
        else { out[k].r = fromHalf(acc_[i * 3]); out[k].g = fromHalf(acc_[i * 3 + 1]); out[k].b = fromHalf(acc_[i * 3 + 2]); }
    }
}
STRAND_HOT void Stack::rgb8(uint16_t first, uint16_t count, float bri, uint8_t* rgb) const {
    if (mode_ == 2 && (uint32_t)first + count <= n_) { toRGB8(own_ + first, count, bri, rgb); return; }
    Color c[8];
    for (uint16_t k = 0; k < count; k += 8) {
        const uint16_t m = (uint16_t)(count - k < 8 ? count - k : 8);
        read((uint16_t)(first + k), m, c);
        toRGB8(c, m, bri, rgb + (size_t)k * 3);
    }
}

// ---------------------------------------------------------------- glints overlay
void Engine::overGlints(float tf, float dtf, Color* v) {
    const int n = n_;
    const F t = tf, dt = dtf;
    const uint8_t gc = SEL(glintColor);
    const Color* G; uint8_t GL;
    if (gc == OPT_white) { G = &WHITE; GL = 1; }
    else if (gc == OPT_gold) { G = &GOLD; GL = 1; }
    else if (gc == OPT_palette) { G = C_; GL = nC_; }
    else if (nG_) { G = G_; GL = nG_; }
    else { G = &WHITE; GL = 1; }
    const F fade = O(glintFade);
    const F k = fexp(-dt / fade), pr = 1.0f - fexp(-dt * O(glintRate));
    STRAND_CONV();
    const uint32_t K = (uint32_t)raw(k * 65536.0f);
    const int32_t sz = iround(O(glintSize));
    const F burstP = O(glintBurst);
    const bool bursts = burstP > 0.0f;
    const uint8_t sides = SEL(glintSides);
    const F reachK = O(glintReach), reachVar = O(glintReachVar);
    for (int i = 0; i < n; i++) {
        const uint32_t h = hash32(i, (int32_t)frame_ ^ 0x5bd1e995);
        gl_[i] = (uint16_t)((gl_[i] * K + (h & 0xFFFF)) >> 16); // g *= k, dithered
        if (F(rnd()) < pr) {
            gl_[i] = 65535; glc_[i] = G == C_ ? rndPick() : (uint8_t)rndIdx(GL);
            if (bursts && F(rnd()) < burstP && nGb_ < capGb_) {
                GlintBurst b;
                int32_t r = iround(reachK * (1.0f - reachVar * F(rnd())));
                b.reach = (uint8_t)(r < 1 ? 1 : r > 255 ? 255 : r);
                b.way = (int8_t)(sides == OPT_both ? 0 : sides == OPT_fwd ? 1 : sides == OPT_rev ? -1 : F(rnd()) < 0.5f ? 1 : -1);
                b.i = (int16_t)i; b.t0 = tf; b.c = glc_[i];
                gb_[nGb_++] = b;
            }
        }
        if (gl_[i] > 655) { // > .01
            const F gv = F((int32_t)gl_[i]) * 1.52590219e-5f * 1.2f;
            const V3 c = ld(G[glc_[i] % GL]);
            for (int32_t j = 0; j < sz; j++) add(v, n, i + j, c, j ? gv * 0.6f : gv);
        }
    }
    if (!nGb_) return;
    // bursts: neighbors light in turn, each fading like a sparkle
    const F delay = O(glintDelay), fall4 = O(glintFalloff) * 4.0f, life6 = fade * 6.0f, invFade = 1.0f / fade;
    const uint8_t bc = SEL(glintBurstColor);
    uint16_t m = 0;
    for (uint16_t j = 0; j < nGb_; j++) if (t - F(gb_[j].t0) < F((int32_t)gb_[j].reach) * delay + life6) gb_[m++] = gb_[j];
    nGb_ = m;
    for (uint16_t j = 0; j < nGb_; j++) {
        const GlintBurst& bu = gb_[j];
        const F reachF = F((int32_t)bu.reach);
        const V3 bc3 = ld(G[bu.c % GL]);
        for (int32_t d = 1; d <= bu.reach; d++) {
            const F age = t - F(bu.t0) - F(d) * delay;
            if (age < 0.0f) continue;
            const F kk = fexp(-age * invFade) * fpowc(1.0f - F(d - 1) / reachF, fall4) * 1.2f;
            if (kk < 0.01f) continue;
            for (int side = 1; side >= -1; side -= 2) {
                if (bu.way && bu.way != side) continue;
                const int32_t q = bu.i + side * d;
                if (q < 0 || q >= n) continue;
                V3 c = bc3;
                if (bc != OPT_same) {
                    const V3 own = ld(v[q]);
                    F mx = fmaxF(own.r, fmaxF(own.g, own.b));
                    if (mx == 0.0f) mx = F(1.0f);
                    const V3 o3 = scale3(own, 1.0f / mx);
                    c = bc == OPT_own ? o3 : mix3(bc3, o3, F(d) / (reachF + 1.0f));
                }
                add(v, n, q, c, kk);
            }
        }
    }
}

// ---------------------------------------------------------------- thunder overlay
void Engine::overThunder(float tf, Color* v) {
    const int n = n_;
    const F t = tf, every = O(every);
    if (!thHasNx_ || F(thNx_) - t > every * 2.0f) { thNx_ = raw(t + fminF(F(1.5f), every)); thHasNx_ = true; }
    if (t > F(thNx_)) {
        const int32_t count = 1 + (int32_t)rndFloorMul(o_[oi_[K_flashes]]);
        int32_t w = ifloor(F(n) * O(width) * (0.6f + 0.4f * F(rnd())));
        if (w < 1) w = 1;
        const int32_t a = (int32_t)rndIdx((uint32_t)(n - w < 1 ? 1 : n - w)), b = a + w < n ? a + w : n;
        F at = t;
        for (int32_t j = 0; j < count; j++) {
            Flash f; f.t0 = raw(at); f.d = raw(0.06f + F(rnd()) * 0.07f); f.k = j || count == 1 ? 1.0f : 0.45f; f.a = (int16_t)a; f.b = (int16_t)b;
            uint16_t nf = nFl_; pushKeepNewest(fl_, nf, 32, f); nFl_ = (uint8_t)nf;
            at += 0.34f + F(rnd()) * 0.25f; // never more than 3 flashes a second
        }
        thNx_ = raw(at + every * (0.6f + 0.8f * F(rnd())));
    }
    uint8_t m = 0;
    for (uint8_t j = 0; j < nFl_; j++) if (t - F(fl_[j].t0) < F(fl_[j].d) + 0.3f) fl_[m++] = fl_[j];
    nFl_ = m;
    const uint8_t tint = SEL(tint);
    const V3 tc = ld(tint == OPT_white ? WHITE : tint == OPT_violet ? VIOLET : BLUEWHITE);
    const F power = O(power);
    for (uint8_t j = 0; j < nFl_; j++) {
        const Flash& f = fl_[j];
        const F a = t - F(f.t0);
        if (a < 0.0f) continue;
        const F k = (a < F(f.d) ? F(f.k) : F(f.k) * fmaxF(F(0.0f), 1.0f - (a - F(f.d)) / 0.3f) * 0.3f) * power, k1 = 1.0f - k;
        for (int i = f.a; i < f.b; i++) {
            v[i].r = raw(F(v[i].r) * k1 + tc.r * k);
            v[i].g = raw(F(v[i].g) * k1 + tc.g * k);
            v[i].b = raw(F(v[i].b) * k1 + tc.b * k);
        }
    }
}

// ---------------------------------------------------------------- output
namespace {
// smallest float (as bits) with toS(x) >= k, k = 1..255; generated from fx.js toS
const uint32_t TOS_THRESH[255] STRAND_FLASH = {
    0x35944E0Eu, 0x374FD76Du, 0x381FDC23u, 0x38A7916Cu, 0x3911A3B4u, 0x39627828u, 0x39A3870Du, 0x39E00905u,
    0x3A13870Fu, 0x3A3C6D5Au, 0x3A6AD67Au, 0x3A8F6F80u, 0x3AAC50B1u, 0x3ACC1B25u, 0x3AEEDA6Eu, 0x3B0A4CBAu,
    0x3B1EB144u, 0x3B349FB9u, 0x3B4C1CC5u, 0x3B652CDCu, 0x3B7FD444u, 0x3B8E0B8Au, 0x3B9CFC9Eu, 0x3BACBF44u,
    0x3BBD5551u, 0x3BCEC08Au, 0x3BE102A6u, 0x3BF41D4Cu, 0x3C04090Du, 0x3C0E7151u, 0x3C194832u, 0x3C248E70u,
    0x3C3044C3u, 0x3C3C6BDEu, 0x3C490472u, 0x3C560F29u, 0x3C638CABu, 0x3C717D9Cu, 0x3C7FE29Cu, 0x3C875E24u,
    0x3C8F059Du, 0x3C96E804u, 0x3C9F05A2u, 0x3CA75EC0u, 0x3CAFF3A6u, 0x3CB8C498u, 0x3CC1D1DCu, 0x3CCB1BB4u,
    0x3CD4A264u, 0x3CDE662Bu, 0x3CE86749u, 0x3CF2A5FFu, 0x3CFD2289u, 0x3D03EE93u, 0x3D096B07u, 0x3D0F06C1u,
    0x3D14C1DCu, 0x3D1A9C75u, 0x3D2096A9u, 0x3D26B093u, 0x3D2CEA50u, 0x3D3343FBu, 0x3D39BDADu, 0x3D405783u,
    0x3D471195u, 0x3D4DEBFEu, 0x3D54E6D8u, 0x3D5C023Bu, 0x3D633E40u, 0x3D6A9B00u, 0x3D721894u, 0x3D79B713u,
    0x3D80BB4Bu, 0x3D84AB99u, 0x3D88AC80u, 0x3D8CBE0Cu, 0x3D90E048u, 0x3D95133Fu, 0x3D9956FBu, 0x3D9DAB8Au,
    0x3DA210F4u, 0x3DA68745u, 0x3DAB0E88u, 0x3DAFA6C8u, 0x3DB4500Eu, 0x3DB90A65u, 0x3DBDD5D7u, 0x3DC2B26Fu,
    0x3DC7A037u, 0x3DCC9F39u, 0x3DD1AF7Eu, 0x3DD6D111u, 0x3DDC03FBu, 0x3DE14846u, 0x3DE69DFCu, 0x3DEC0525u,
    0x3DF17DCCu, 0x3DF707FAu, 0x3DFCA3B7u, 0x3E012887u, 0x3E040804u, 0x3E06F056u, 0x3E09E182u, 0x3E0CDB8Du,
    0x3E0FDE7Bu, 0x3E12EA50u, 0x3E15FF11u, 0x3E191CC3u, 0x3E1C4368u, 0x3E1F7306u, 0x3E22ABA1u, 0x3E25ED3Du,
    0x3E2937DDu, 0x3E2C8B88u, 0x3E2FE83Fu, 0x3E334E08u, 0x3E36BCE7u, 0x3E3A34DFu, 0x3E3DB5F4u, 0x3E41402Bu,
    0x3E44D387u, 0x3E48700Cu, 0x3E4C15BFu, 0x3E4FC4A3u, 0x3E537CBBu, 0x3E573E0Cu, 0x3E5B089Au, 0x3E5EDC67u,
    0x3E62B979u, 0x3E669FD2u, 0x3E6A8F77u, 0x3E6E886Au, 0x3E728AB0u, 0x3E76964Cu, 0x3E7AAB42u, 0x3E7EC996u,
    0x3E8178A5u, 0x3E839132u, 0x3E85AE72u, 0x3E87D069u, 0x3E89F716u, 0x3E8C227Du, 0x3E8E529Fu, 0x3E90877Du,
    0x3E92C11Au, 0x3E94FF77u, 0x3E974295u, 0x3E998A77u, 0x3E9BD71Eu, 0x3E9E288Cu, 0x3EA07EC1u, 0x3EA2D9C1u,
    0x3EA5398Du, 0x3EA79E25u, 0x3EAA078Du, 0x3EAC75C4u, 0x3EAEE8CEu, 0x3EB160ABu, 0x3EB3DD5Eu, 0x3EB65EE7u,
    0x3EB8E548u, 0x3EBB7084u, 0x3EBE009Au, 0x3EC0958Eu, 0x3EC32F60u, 0x3EC5CE12u, 0x3EC871A5u, 0x3ECB1A1Cu,
    0x3ECDC776u, 0x3ED079B7u, 0x3ED330E0u, 0x3ED5ECF1u, 0x3ED8ADECu, 0x3EDB73D4u, 0x3EDE3EA9u, 0x3EE10E6Cu,
    0x3EE3E320u, 0x3EE6BCC5u, 0x3EE99B5Eu, 0x3EEC7EEBu, 0x3EEF676Eu, 0x3EF254E8u, 0x3EF5475Bu, 0x3EF83EC8u,
    0x3EFB3B31u, 0x3EFE3C96u, 0x3F00A17Du, 0x3F02272Fu, 0x3F03AF61u, 0x3F053A15u, 0x3F06C74Au, 0x3F085702u,
    0x3F09E93Eu, 0x3F0B7DFDu, 0x3F0D1540u, 0x3F0EAF09u, 0x3F104B58u, 0x3F11EA2Du, 0x3F138B8Au, 0x3F152F6Eu,
    0x3F16D5DBu, 0x3F187ED2u, 0x3F1A2A52u, 0x3F1BD85Cu, 0x3F1D88F1u, 0x3F1F3C13u, 0x3F20F1C0u, 0x3F22A9FBu,
    0x3F2464C3u, 0x3F26221Au, 0x3F27E1FFu, 0x3F29A474u, 0x3F2B6979u, 0x3F2D310Fu, 0x3F2EFB37u, 0x3F30C7F0u,
    0x3F32973Cu, 0x3F34691Bu, 0x3F363D8Eu, 0x3F381495u, 0x3F39EE31u, 0x3F3BCA63u, 0x3F3DA92Bu, 0x3F3F8A8Au,
    0x3F416E81u, 0x3F43550Fu, 0x3F453E36u, 0x3F4729F7u, 0x3F491851u, 0x3F4B0945u, 0x3F4CFCD5u, 0x3F4EF2FFu,
    0x3F50EBC6u, 0x3F52E72Au, 0x3F54E52Bu, 0x3F56E5CAu, 0x3F58E907u, 0x3F5AEEE3u, 0x3F5CF75Fu, 0x3F5F027Bu,
    0x3F611037u, 0x3F632095u, 0x3F653394u, 0x3F674936u, 0x3F69617Bu, 0x3F6B7C63u, 0x3F6D99EFu, 0x3F6FBA20u,
    0x3F71DCF5u, 0x3F740271u, 0x3F762A92u, 0x3F78555Bu, 0x3F7A82CAu, 0x3F7CB2E2u, 0x3F7EE5A1u,
};
}
STRAND_HOT uint8_t toS(float x) {
    uint32_t b; memcpy(&b, &x, 4);
    if ((int32_t)b <= 0) return 0;     // zero or negative (integer tests: no soft-float compares)
    if (b >= 0x3F800000u) return 255;  // >= 1 (and inf/NaN)
    // binary search: count thresholds <= b (positive floats order like their bits)
    uint32_t lo = 0, hi = 255;
    while (lo < hi) { uint32_t mid = (lo + hi) >> 1; if (TOS_THRESH[mid] <= b) lo = mid + 1; else hi = mid; }
    return (uint8_t)lo;
}
STRAND_HOT void toRGB8(const Color* in, uint16_t n, float bri, uint8_t* rgb) {
    if (bri == 1.0f) {
        for (uint16_t i = 0; i < n; i++) { rgb[i * 3] = toS(in[i].r); rgb[i * 3 + 1] = toS(in[i].g); rgb[i * 3 + 2] = toS(in[i].b); }
        return;
    }
    for (uint16_t i = 0; i < n; i++) {
        rgb[i * 3] = toS(in[i].r * bri);
        rgb[i * 3 + 1] = toS(in[i].g * bri);
        rgb[i * 3 + 2] = toS(in[i].b * bri);
    }
}

} // namespace strand
