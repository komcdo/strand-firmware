// ---------------------------------------------------------------- picture (fx.js picture, pictureMeteors)
// A pattern laid out like a time picture of a 157-light strand (4 px a light across, 1 px = 1/20 s
// down), read one row at a time and stretched over the strand. Each pattern gives a palette index a
// light (-1 dark; PIC_PAIR and up: two colors half and half). Tilt turns the picture, Patch size scales
// it, Smallest patch fills short runs, Edge softness averages taps of the picture read at fixed row
// times (fx.js pictureSoftFast, below).
//
// Porting notes:
//  * Nothing is kept between frames except caches (fx.js keeps nothing either): each noise call site
//    keeps its last cell's four corner hashes and its last row's y terms (the y smoothstep, and the
//    corners folded with it), keyed exactly by cell, salt and y, so a lookup that hits gives what a
//    fresh one would. Along a row the cells change every few lights and y not at all (tilt 0), so a
//    noise lookup is mostly a smoothstep and one multiply-add.
//  * Edge softness (fx.js pictureSoftFast): taps, whole rows of 3 keys a light (at -d, 0 and +d lights),
//    read at rows kH, H = max(1.5 soft, 1), and averaged over a window of 7.5 soft rows centred on now,
//    each tap weighted by how much of its span [kH - H/2, kH + H/2] the window covers. A tap's keys are
//    4 bits each (dark or a palette index: 2 lights in 3 bytes), or for tartan's pairs (and more than 15
//    colors) 5 bits each, 3 to a 16-bit word. At most 6 taps carry weight (a tap whose share is under 1e-5
//    counts as none), plus one being read ahead: 7 taps, 1.7 KB at 157 lights (2.2 KB for tartan).
//    The tap ahead is read in the free slot over the frames before the window reaches it, the same
//    share each frame (by its deadline: the frames until then, at this frame's dt), each slice a stretch
//    of a sweep along the strand, so the caches keep hitting; a tap that is needed and not whole (the
//    first frame, a jump in t) is read at once. That reading is about 3n samples every H rows, 9,000 a
//    second at 157 lights and soft 0.7 whatever the frame rate, so camo and its sample loop run from RAM
//    (picTapRead, PicSampler::camo), and camo's shape noise stops adding octaves once the ones left
//    can't change the answer (pfbm3Above). The
//    sum is in integers: the palette scaled to 14 bits, the weights to 14 bits.
//  * The Voronoi-like patterns (glass, leopard, tie-dye) keep their 3x3 cell neighbourhood (points,
//    sizes, salts) until the sample moves to another cell. Glass compares squared distances; leopard
//    finds sin(2 atan2 + phase) from the offset itself and skips neighbours whose distance can't win
//    (bounded by the shape's +-12% wobble and the shared noise term); tie-dye skips neighbours more
//    than 10 lights (its noise's range) behind the nearest. Only the winner's angle is worked out.
//  * The palette indices are kept in the output buffer (as int bits in .r) until the colors go in,
//    so plain patterns need no per-light state. Meteors keep their randoms (24 bits each) and work
//    out speed, tail, life and peak from them each frame (12 bytes a meteor or star).
//  * pquant's thresholds depend only on constants, so they are here as numbers (golden_picture.js
//    checks them against fx.js).
namespace {
const int32_t PIC_PAIR = 1 << 24;
// fx.js pquant('camo' + j) and pquant('digi' + j): node -e "const s=require('fs').readFileSync('design/review/fx.js','utf8')+
// ';module.exports.pq=pq;module.exports.P=PICTURES';const m={exports:{}};new Function('module',s)(m);m.exports.P.camo(0,0,5);
// m.exports.P.digicamo(0,0,5);console.log(m.exports.pq)"  (as floats)
const float CAMO_Q[3] = { 0.506922781f, 0.54856348f, 0.622340322f };
const float DIGI_Q[3] = { 0.496921092f, 0.551571488f, 0.634955168f };
const float CAMO_S[3][2] = { { 1.0f / 13.0f, 1.0f / 40.0f }, { 1.0f / 10.0f, 1.0f / 32.0f }, { 1.0f / 8.0f, 1.0f / 26.0f } }; // 1 / sx, 1 / sy
const float DIGI_S[3][2] = { { 1.0f / 5.0f, 1.0f / 4.0f }, { 1.0f / 4.0f, 1.0f / 3.5f }, { 1.0f / 3.0f, 1.0f / 3.0f } };
const uint8_t TARTAN_SETT[56] = { 0,0,0,0,0,0,0,0,0,0,0,0,1,1,1,0,0,1,1,1,1,1,1,1,1,1,1,2,1,1,1,1,1,1,1,1,1,1,0,0,1,1,1,0,0,0,0,0,0,0,0,0,0,0,0,3 }; // fx.js TARTAN
const float INV_2PI = 0.159154943f;

// The noise in integers: the ESP8266 has no float hardware but a fast 32-bit multiply, so pn2's
// smoothsteps and interpolation are done on 24-bit fractions (as precise as the floats they replace:
// the corners are ph2's own 24 bits). Coordinates come in as floats and are split into their whole
// part and fraction on the bits.
// x as floor(x) and its fraction in 1/2^24 (bits below that dropped); |x| is kept under 2^30
STRAND_HOT inline int32_t splitQ(F xf, uint32_t& f) {
    const uint32_t b = bitsOf(xf), m = (b & 0x7FFFFFu) | 0x800000u;
    const int32_t e = (int32_t)((b >> 23) & 255u) - 127;
    uint32_t ip;
    if (e < 0) { ip = 0; f = e < -25 ? 0u : m >> (uint32_t)(-1 - e); }        // |x| < 1: x * 2^24 = m * 2^(e + 1)
    else if (e < 23) { ip = m >> (uint32_t)(23 - e); f = (m << (uint32_t)(e + 1)) & 0xFFFFFFu; }
    else { ip = e < 30 ? m << (uint32_t)(e - 23) : 0x40000000u; f = 0; }
    if (!(b >> 31)) return (int32_t)ip;
    if (!f) return -(int32_t)ip;
    f = 0x1000000u - f;
    return -(int32_t)ip - 1;
}
// a * b / 2^24 (rounded down) for a < 2^28, b < 2^26, in 32-bit multiplies
STRAND_HOT inline uint32_t mulU(uint32_t a, uint32_t b) {
    const uint32_t ah = a >> 16, al = a & 0xFFFFu, bh = b >> 16, bl = b & 0xFFFFu;
    return (ah * bh << 8) + ((ah * bl + al * bh + ((al * bl) >> 16)) >> 8);
}
// the same with a signed (toward 0)
STRAND_HOT inline int32_t mulQ(int32_t a, uint32_t b) { return a < 0 ? -(int32_t)mulU((uint32_t)-a, b) : (int32_t)mulU((uint32_t)a, b); }
// f * f * (3 - 2 f) for a fraction f in 1/2^24
STRAND_HOT inline uint32_t smoothQ(uint32_t f) { return mulU(mulU(f, f), 0x3000000u - 2u * f); }
const float Q24_INV = 5.96046448e-8f; // 2^-24

// One noise call site's cache: the cell (i, j, salt) and its corners a, b - a, c - a, a - b - c + d;
// the row (y, as its bits) and its smoothstep w; A, B: the corners folded with w, so pn2 = A + B * u(x).
// All in 1/2^24.
struct PicNoise { int32_t i, j, s; uint32_t yb; int32_t w, a, ba, ca, abcd, A, B; };
void picNoiseReset(PicNoise* c, int count) {
    for (int k = 0; k < count; k++) { c[k].i = c[k].j = INT32_MIN; c[k].s = 0; c[k].yb = 0xFFFFFFFFu; }
}
// fx.js pn2(x, y, s), in 1/2^24
STRAND_HOT int32_t pnQ(PicNoise& c, F x, F y, int32_t s) {
    const uint32_t yb = bitsOf(y);
    bool fold = false;
    if (yb != c.yb || s != c.s) {
        uint32_t fy;
        const int32_t j = splitQ(y, fy);
        c.yb = yb; c.w = (int32_t)smoothQ(fy);
        if (j != c.j || s != c.s) { c.j = j; c.s = s; c.i = INT32_MIN; }
        fold = true;
    }
    uint32_t fx;
    const int32_t i = splitQ(x, fx);
    if (i != c.i) {
        c.i = i;
        const int32_t a = (int32_t)(ph2u(i, c.j, s) >> 8), b = (int32_t)(ph2u(i + 1, c.j, s) >> 8);
        const int32_t cc = (int32_t)(ph2u(i, c.j + 1, s) >> 8), d = (int32_t)(ph2u(i + 1, c.j + 1, s) >> 8);
        c.a = a; c.ba = b - a; c.ca = cc - a; c.abcd = a - b - cc + d;
        fold = true;
    }
    if (fold) { c.A = c.a + mulQ(c.ca, (uint32_t)c.w); c.B = c.ba + mulQ(c.abcd, (uint32_t)c.w); }
    return c.A + mulQ(c.B, smoothQ(fx));
}
// fx.js pfbm(x, y, s, oct), one cache per octave, in 1/2^24: the octaves summed in 1/2^27 (weights
// 1/2, 1/4, 1/8, 1/16 are shifts), over the weights' sum
const uint32_t PFBM_DIVQ[5] = { 0, 0, 1398101, 1198373, 1118481 }; // 2^24 / 12, / 14, / 15 (oct 2, 3, 4; oct 1 is a shift)
STRAND_HOT int32_t pfbmQ(PicNoise* c, F x, F y, int32_t s, int oct) {
    int32_t t = pnQ(c[0], x, y, s) << 3;
    for (int k = 1; k < oct; k++) { const F f = F(PFBM_F[k]); t += pnQ(c[k], x * f, y * f, s + k * 17) << (3 - k); }
    return oct == 1 ? t >> 3 : mulQ(t, PFBM_DIVQ[oct]);
}
// pfbm - .5, as a float
STRAND_HOT inline F pfbmC(PicNoise* c, F x, F y, int32_t s, int oct) { return F(pfbmQ(c, x, y, s, oct) - 0x800000) * Q24_INV; }
// a threshold as a fraction in 1/2^24: v > q for v < 2^24 is vQ > qQ
inline int32_t thrQ(float q) { return (int32_t)(q * 16777216.0f); }
// pfbmQ(.., 3) > thrQ(q) as a bound on the octaves' sum t (pfbmQ's t, before it is divided): the least t
// that is above. mulQ by a factor of 2^16 or more never goes down as t goes up, so it is t >= this.
int32_t pfbm3Min(float q) {
    const int32_t thr = thrQ(q);
    int32_t lo = 0, hi = 15 << 24; // t < 14 * 2^24 + a little
    while (lo < hi) { const int32_t m = lo + (hi - lo) / 2; if (mulQ(m, PFBM_DIVQ[3]) > thr) hi = m; else lo = m + 1; }
    return lo;
}
// pn2 in 1/2^24 is within these: the corners are 0 .. 2^24 - 1 and pnQ's three roundings are off by under 2 each
const int32_t PN_LO = -16, PN_HI = (1 << 24) + 16;
// pfbmQ(c, x, y, s, 3) > q, tMin = pfbm3Min(q): the octaves are added in turn, and the ones left are
// skipped as soon as they can't change the answer (whatever they are, they are within PN_LO..PN_HI).
// The same answer as the whole sum: a skipped octave only leaves its cache as it was, and the caches
// are keyed exactly.
STRAND_HOT inline bool pfbm3Above(PicNoise* c, F x, F y, int32_t s, int32_t tMin) {
    int32_t t = pnQ(c[0], x, y, s) * 8;
    if (t + 6 * PN_HI < tMin) return false;
    if (t + 6 * PN_LO >= tMin) return true;
    const F f1 = F(PFBM_F[1]);
    t += pnQ(c[1], x * f1, y * f1, s + 17) * 4;
    if (t + 2 * PN_HI < tMin) return false;
    if (t + 2 * PN_LO >= tMin) return true;
    const F f2 = F(PFBM_F[2]);
    return t + pnQ(c[2], x * f2, y * f2, s + 34) * 2 >= tMin;
}

// atan2(y, x), float, error ~1e-7 rad (y = x = 0 gives 0)
F fatan2(F y, F x) {
    const F ax = fabsF(x), ay = fabsF(y);
    if (!(ax > 0.0f) && !(ay > 0.0f)) return F(0.0f);
    const bool swap = ay > ax;
    F z = swap ? ax / ay : ay / ax, base = 0.0f; // 0..1
    if (z > 0.267949194f) { z = (z - 0.577350269f) / (1.0f + 0.577350269f * z); base = F(0.523598776f); } // atan(z) = pi/6 + atan((z - 1/sqrt3) / (1 + z/sqrt3))
    const F z2 = z * z;
    F r = base + z * (1.0f + z2 * (-0.333333333f + z2 * (0.2f + z2 * (-0.142857143f + z2 * (0.111111111f - z2 * 0.0909090909f)))));
    if (swap) r = F(1.57079633f) - r;
    if (x < 0.0f) r = F(PI_F) - r;
    return y < 0.0f ? -r : r;
}

// the cell neighbourhoods
struct PicCamo { PicNoise n[3][5]; int32_t tMin[3]; };  // layer j: the warp's 2 octaves, then the shape's 3; pfbm3Min of its threshold
struct PicDigi { int32_t X, Y, key, pad; PicNoise n[3][3]; };
struct PicAgate { PicNoise n[7]; };
struct PicGlass { int32_t gx, gy; float px[9], py[9]; int32_t id[9]; };
struct PicLeo { int32_t gx, gy; float px[9], py[9], R[9], iR2[9], cp[9], sp[9]; int32_t cx[9], cy[9]; PicNoise n[2]; };
struct PicTie { int32_t gx, gy; float px[9], py[9]; int8_t dir[9]; int32_t salt[9]; PicNoise n[9][2], w[4]; };
struct PicHead { uint8_t init, pad; uint16_t nMet, nStar, capMet, capStar, pad2; };
// Edge softness: the taps held (tap number, samples read of 3n, 0 free / 1 being read / 2 whole), then their keys
const int PIC_TAPS = 7;
struct PicSoft { int32_t k[PIC_TAPS]; uint16_t done[PIC_TAPS]; uint8_t used[PIC_TAPS], pad; };
// A tap's keys, light i's 3 together: 4 bits each (15 dark) when the pattern has no pairs of colors and
// 15 colors at most, two lights in 3 bytes; else 5 bits each (31 dark, 16 and up tartan's pairs) in a 16-bit word
inline bool picNib(uint8_t pat, int L) { return pat != OPT_tartan && L <= 15; }
inline size_t picTapBytes(bool nib, int n) { return align4(nib ? (size_t)((n + 1) / 2) * 3 : (size_t)n * 2); }
struct PicMet { float x; uint32_t a, b; };   // a: speed's random (24 bits), dir (bit 24: 1 = backward), color (bits 25-28); b: tail's random
struct PicStar { float age; uint32_t a, b; }; // a: life's random (24 bits), color (bits 24-27); b: peak's random's top 22 bits << 10 | light

inline uint32_t r24(float r) { return (uint32_t)(r * 16777216.0f); } // a Math.random() (24 bits, exact) back to its bits
inline F fromR24(uint32_t b) { return F((int32_t)(b & 0xFFFFFFu)) * 5.96046448e-8f; }

// One sample of the pattern: fx.js PICTURES[pattern](x, y, L)
struct PicSampler {
    uint8_t pat; int L; uint8_t* st;
    // in RAM (with the noise it inlines): Edge softness reads it about 9000 times a second
    STRAND_HOT __attribute__((noinline)) int32_t camo(F x, F y) {
        PicCamo& c = *(PicCamo*)st;
        // the warps' coordinates are the same for every layer (only the salt differs): worked out once.
        // 9 (v * 2^-24) is v (9 * 2^-24), rounded once either way; pfbmC(.., 2) is that of these two octaves
        const F x0 = x * (1.0f / 24.0f), y0 = y * (1.0f / 70.0f), f1 = F(PFBM_F[1]), x1 = x0 * f1, y1 = y0 * f1;
        // the layers paint over each other, so the highest one that shows decides: try them from the top
        for (int j = (L >= 4 ? 3 : L < 2 ? 1 : L - 1) - 1; j >= 0; j--) { // fx.js: layers j with j + 1 < max(L, 2)
            PicNoise* nw = c.n[j];
            const int32_t t = pnQ(nw[0], x0, y0, j + 51) * 8 + pnQ(nw[1], x1, y1, j + 51 + 17) * 4;
            const F w = F(mulQ(t, PFBM_DIVQ[2]) - 0x800000) * F(9.0f * Q24_INV);
            if (pfbm3Above(c.n[j] + 2, (x + w) * F(CAMO_S[j][0]), (y + w * 3.0f) * F(CAMO_S[j][1]), j + 1, c.tMin[j])) return j + 1;
        }
        return 0;
    }
    int32_t digicamo(F x, F y) {
        PicDigi& c = *(PicDigi*)st;
        const int32_t X = ifloor(x * (1.0f / 3.0f)), Y = ifloor(y * (1.0f / 6.0f));
        if (X == c.X && Y == c.Y) return c.key;
        int32_t k = 0;
        for (int j = (L >= 4 ? 3 : L < 2 ? 1 : L - 1) - 1; j >= 0; j--) { // fx.js: layers j with j + 1 < max(L, 2)
            const int32_t s = 11 + j;
            if (pfbmQ(c.n[j], F(X) * F(DIGI_S[j][0]) + ph2(X, Y, s) * 0.25f, F(Y) * F(DIGI_S[j][1]), s, 3) > thrQ(DIGI_Q[j])) { k = j + 1; break; }
        }
        c.X = X; c.Y = Y; c.key = k;
        return k;
    }
    int32_t agate(F x, F y) {
        PicAgate& c = *(PicAgate*)st;
        const F x60 = x * (1.0f / 60.0f), y200 = y * (1.0f / 200.0f);
        const F qx = F(pfbmQ(c.n, x60, y200, 21, 2)) * Q24_INV, qy = F(pfbmQ(c.n + 2, x60 + 5.2f, y200 + 1.3f, 22, 2)) * Q24_INV;
        if (L < 2) return 0;
        const int32_t m = 2 * L - 2;
        const int32_t b = (int32_t)(((uint32_t)pfbmQ(c.n + 4, x * (1.0f / 70.0f) + 1.6f * qx, y * (1.0f / 230.0f) + 1.6f * qy, 23, 3) * (uint32_t)(8 * m)) >> 24); // m <= 30
        const int32_t k = imod(b, m);
        return k < L ? k : m - k;
    }
    int32_t glass(F x, F yIn) {
        PicGlass& c = *(PicGlass*)st;
        const F y = yIn * (1.0f / 7.0f), g = 12.0f;
        const int32_t gx = ifloor(x * (1.0f / 12.0f)), gy = ifloor(y * (1.0f / 12.0f));
        if (gx != c.gx || gy != c.gy) {
            c.gx = gx; c.gy = gy;
            for (int k = 0; k < 9; k++) {
                const int32_t cx = gx + k / 3 - 1, cy = gy + k % 3 - 1;
                c.px[k] = raw((F(cx) + ph2(cx, cy, 31)) * g); c.py[k] = raw((F(cy) + ph2(cx, cy, 32)) * g);
                c.id[k] = (int32_t)(((uint64_t)ph2u(cx, cy, 33) * 1000000u) >> 32); // floor(ph2 * 1e6), exactly
            }
        }
        F d1 = 1e18f, d2 = 1e18f; int32_t id = 0;
        for (int k = 0; k < 9; k++) {
            const F dx = x - F(c.px[k]), dy = y - F(c.py[k]), d = dx * dx + dy * dy;
            if (d < d1) { d2 = d1; d1 = d; id = c.id[k]; } else if (d < d2) d2 = d;
        }
        const F r1 = fsqrt(d1) + 1.4f;
        return d2 < r1 * r1 ? -1 : id; // hypot2 - hypot1 < 1.4
    }
    int32_t leopard(F x, F yIn) {
        PicLeo& c = *(PicLeo*)st;
        const F y = yIn * 0.2f, g = 22.0f;
        const int32_t gx = ifloor(x * (1.0f / 22.0f)), gy = ifloor(y * (1.0f / 22.0f));
        if (gx != c.gx || gy != c.gy) {
            c.gx = gx; c.gy = gy;
            for (int k = 0; k < 9; k++) {
                const int32_t cx = gx + k / 3 - 1, cy = gy + k % 3 - 1;
                c.cx[k] = cx; c.cy[k] = cy;
                c.px[k] = raw((F(cx) + 0.2f + 0.6f * ph2(cx, cy, 41)) * g); c.py[k] = raw((F(cy) + 0.2f + 0.6f * ph2(cx, cy, 42)) * g);
                const F R = g * (0.3f + 0.1f * ph2(cx, cy, 43)), ph = ph2(cx, cy, 44) * 6.0f;
                c.R[k] = raw(R); c.iR2[k] = raw(1.0f / (R * R));
                c.sp[k] = raw(fsin(ph)); c.cp[k] = raw(fsin(ph + 1.57079633f));
            }
        }
        const F nz = 0.25f * pfbmC(c.n, x * (1.0f / 6.0f), y * (1.0f / 6.0f), 47, 2);
        F dx[9], dy[9], d2[9], q[9];
        int k0 = 0;
        for (int k = 0; k < 9; k++) {
            dx[k] = x - F(c.px[k]); dy[k] = y - F(c.py[k]); d2[k] = dx[k] * dx[k] + dy[k] * dy[k]; q[k] = d2[k] * F(c.iR2[k]);
            if (q[k] < q[k0]) k0 = k;
        }
        // r^2 = d^2 / (R (1 + .12 sin(2 an + ph) + nz))^2, with sin(2 an) = 2 dx dy / d^2, cos(2 an) = (dx^2 - dy^2) / d^2
        auto r2 = [&](int k) -> F {
            const F s = d2[k] > 0.0f ? (2.0f * dx[k] * dy[k] * F(c.cp[k]) + (dx[k] * dx[k] - dy[k] * dy[k]) * F(c.sp[k])) / d2[k] : F(c.sp[k]);
            const F den = F(c.R[k]) * (1.0f + 0.12f * s + nz);
            return d2[k] / (den * den);
        };
        F best = r2(k0); int bk = k0;
        const F lim = (1.13f + nz) * (1.13f + nz); // past this, the wobble can't bring a neighbour closer
        for (int k = 0; k < 9; k++) {
            if (k == k0 || q[k] > best * lim) continue;
            const F r = r2(k);
            if (r < best || (r == best && k < bk)) { best = r; bk = k; }
        }
        if (best < 0.3364f) return 1;
        if (!(best < 1.0f)) return 0;
        const int32_t gaps = 3 + (int32_t)(((uint64_t)ph2u(c.cx[bk], c.cy[bk], 45) * 3u) >> 32);
        const F u = (fatan2(dy[bk], dx[bk]) * INV_2PI + ph2(c.cx[bk], c.cy[bk], 46)) * F(gaps);
        return u - F(ifloor(u)) < 0.82f ? 2 : 0;
    }
    int32_t tartan(F x, F y) {
        const int32_t U = ifloor(x * 4.0f * 0.2f), V = ifloor(y * 0.2f);
        const int32_t a = TARTAN_SETT[imod(U, 56)], b = TARTAN_SETT[imod(V, 56)];
        return a == b ? a : PIC_PAIR + (a < b ? a : b) * 16 + (a < b ? b : a);
    }
    int32_t tiedye(F x, F yIn) {
        PicTie& c = *(PicTie*)st;
        const F y = yIn * (1.0f / 6.0f), g = 40.0f;
        const int32_t gx = ifloor(x * 0.025f), gy = ifloor(y * 0.025f);
        if (gx != c.gx || gy != c.gy) {
            c.gx = gx; c.gy = gy;
            for (int k = 0; k < 9; k++) {
                const int32_t cx = gx + k / 3 - 1, cy = gy + k % 3 - 1;
                c.px[k] = raw((F(cx) + ph2(cx, cy, 51)) * g); c.py[k] = raw((F(cy) + ph2(cx, cy, 52)) * g);
                c.dir[k] = ph2u(cx, cy, 53) < 0x80000000u ? 1 : -1;
                c.salt[k] = 55 + cx * 7 + cy * 13;
            }
        }
        const F x20 = x * 0.05f, y20 = y * 0.05f;
        F h2[9]; int k0 = 0;
        for (int k = 0; k < 9; k++) { const F dx = x - F(c.px[k]), dy = y - F(c.py[k]); h2[k] = dx * dx + dy * dy; if (h2[k] < h2[k0]) k0 = k; }
        auto d = [&](int k, F& h) -> F { h = fsqrt(h2[k]); return h + 10.0f * pfbmC(c.n[k], x20, y20, c.salt[k], 2); };
        F bh, bd = d(k0, bh); int bk = k0;
        const F reach = bd + 5.0001f, lim = reach * reach; // the noise moves a distance by under 5 each way
        for (int k = 0; k < 9; k++) {
            if (k == k0 || h2[k] > lim) continue;
            F h; const F dk = d(k, h);
            if (dk < bd || (dk == bd && k < bk)) { bd = dk; bk = k; bh = h; }
        }
        const F an = fatan2(y - F(c.py[bk]), x - F(c.px[bk]));
        const F w = 6.0f * pfbmC(c.w, x * (1.0f / 14.0f), y * (1.0f / 14.0f), 54, 4);
        return imod(ifloor((bh + w) * 0.2f + F((int32_t)c.dir[bk]) * an * INV_2PI * F(L)), L);
    }
    int32_t at(F x, F y) {
        switch (pat) {
        case OPT_digicamo: return digicamo(x, y);
        case OPT_agate: return agate(x, y);
        case OPT_glass: return glass(x, y);
        case OPT_leopard: return leopard(x, y);
        case OPT_tartan: return tartan(x, y);
        case OPT_tiedye: return tiedye(x, y);
        default: return camo(x, y);
        }
    }
};
// Edge softness: samples from .. to - 1 of a tap (sample p: sweep p / n, light p % n; the sweeps at -d, 0
// and +d lights) into its keys. In RAM, with camo: this loop is where the time goes.
struct PicTap {
    PicSampler* ps; uint8_t* key;
    int n, L; bool nib, tilt, camo;
    F kx, iz, caZ, sa4, off[3];
    F yA, yB; // the row's own terms: y / z, or with Tilt y saZ and y ca4
};
STRAND_HOT __attribute__((noinline)) void picTapRead(const PicTap& r, uint32_t from, uint32_t to) {
    const uint32_t n = (uint32_t)r.n;
    uint32_t sw = from / n, i = from - sw * n;
    uint16_t* const key16 = (uint16_t*)r.key;
    for (uint32_t p = from; p < to; p++) {
        const F xb = (F((int32_t)i) + r.off[sw] + 0.5f) * r.kx - 0.5f;
        F x, y;
        if (!r.tilt) { x = xb * r.iz; y = r.yA; }
        else { x = xb * 4.0f * r.caZ + r.yA; y = r.yB - xb * r.sa4; } // ((X ca + Y sa) / 4 / z, (-X sa + Y ca) / z)
        const int32_t q = r.camo ? r.ps->camo(x, y) : r.ps->at(x, y);
        if (r.nib) {
            const uint32_t c = q < 0 ? 15u : (uint32_t)(q < r.L ? q : q % r.L), b = (3u * i + sw) >> 1, sh = ((3u * i + sw) & 1u) << 2;
            r.key[b] = (uint8_t)((r.key[b] & ~(15u << sh)) | c << sh);
        } else {
            uint32_t c;
            if (q < 0) c = 31u;
            else if (q >= PIC_PAIR) { const int32_t pp = q - PIC_PAIR; c = 16u + (uint32_t)(((pp >> 4) & 3) << 2 | (pp & 3)); }
            else c = (uint32_t)(q < r.L ? q : q % r.L);
            const uint32_t sh = sw * 5u;
            key16[i] = (uint16_t)((key16[i] & ~(31u << sh)) | c << sh);
        }
        if (++i == n) { i = 0; sw++; }
    }
}
size_t picCacheBytes(uint8_t pat) {
    switch (pat) {
    case OPT_digicamo: return sizeof(PicDigi);
    case OPT_agate: return sizeof(PicAgate);
    case OPT_glass: return sizeof(PicGlass);
    case OPT_leopard: return sizeof(PicLeo);
    case OPT_tartan: return 0;
    case OPT_tiedye: return sizeof(PicTie);
    default: return sizeof(PicCamo);
    }
}
void picCacheReset(uint8_t pat, uint8_t* st) {
    switch (pat) {
    case OPT_digicamo: { PicDigi& c = *(PicDigi*)st; c.X = c.Y = INT32_MIN; picNoiseReset(&c.n[0][0], 9); break; }
    case OPT_agate: picNoiseReset(((PicAgate*)st)->n, 7); break;
    case OPT_glass: ((PicGlass*)st)->gx = INT32_MIN; break;
    case OPT_leopard: { PicLeo& c = *(PicLeo*)st; c.gx = INT32_MIN; picNoiseReset(c.n, 2); break; }
    case OPT_tartan: break;
    case OPT_tiedye: { PicTie& c = *(PicTie*)st; c.gx = INT32_MIN; picNoiseReset(&c.n[0][0], 18); picNoiseReset(c.w, 4); break; }
    default: { PicCamo& c = *(PicCamo*)st; picNoiseReset(&c.n[0][0], 15); for (int j = 0; j < 3; j++) c.tMin[j] = pfbm3Min(CAMO_Q[j]); break; }
    }
}
// Your own picture (pattern photo): the file it is read from and the two rows the frame blends, each in
// a slot of its own (rows are w x 3 bytes; with My colors each is turned, as it is read, into one palette
// index a pixel, 255 for dark, in the slot's first w bytes)
struct PicPhoto {
    const PicFiles* fs;   // the functions the file was opened with
    void* file;           // null: not open (none, not whole, or not readable): dark, and opened again now and then
    uint16_t w, h;        // the look's img (0 x 0: none)
    uint16_t retry;       // frames until the file is tried again
    int16_t row[2];       // the row in each slot, -1 for none
    uint8_t mine, nPal;   // Colors "mine": the palette as screen bytes (fx.js toS), to match pixels to
    uint8_t pal[STRAND_MAX_COLORS][3];
    char id[9];
};
const uint16_t PHOTO_RETRY = 50; // frames between tries to open a picture that is missing (it may still be on its way)
inline void keyPut(Color& c, int32_t k) { memcpy(&c.r, &k, 4); }
inline int32_t keyGet(const Color& c) { int32_t k; memcpy(&k, &c.r, 4); return k; }
} // namespace

size_t Engine::pictureBytes(const Config& cfg) const {
    const uint8_t pat = SEL(pattern);
    if (!n_) return 0;
    if (pat == OPT_photo) return align4(sizeof(PicHead)) + align4(sizeof(PicPhoto)) + (cfg.img[0] ? 2 * align4((size_t)cfg.imgW * 3) : 0);
    if (pat != OPT_meteors) return align4(sizeof(PicHead)) + align4(picCacheBytes(pat)) + (O(soft) > 0.0f ? align4(sizeof(PicSoft)) + PIC_TAPS * picTapBytes(picNib(pat, nC_), n_) : 0);
    // meteors and stars: far above how many can be about at once, never above 400 each
    const F sc = F((int32_t)n_) / 157.0f, size = O(size);
    const F life = (F((int32_t)n_) + 3.0f + 26.0f * size * sc) / (10.0f * size * sc); // the slowest meteor with the longest tail
    const uint16_t capMet = u16(fminF(F(400.0f), F(2.0f) * (O(rate) / 60.0f * sc * life) + 10.0f));
    const uint16_t capStar = O(stars) > 0.0f ? u16(fminF(F(400.0f), F(2.0f) * (O(stars) * sc * size) + 10.0f)) : 0;
    return align4(sizeof(PicHead)) + (size_t)capMet * sizeof(PicMet) + (size_t)capStar * sizeof(PicStar);
}

// ---- your own picture (fx.js picturePhoto)
// Light i shows column floor((i + 0.5) w / n) of the row at p = mod(t / dur, 1) h, blended from row
// floor(p) into the next (the last into row 0): its own colors (the bytes through the same table as hex
// colors), or with My colors each pixel's nearest palette color (squared distance on the screen bytes,
// ties to the earlier color) or dark when that is strictly nearer. Rows are read from the file only when
// the picture moves on to them, so most frames read nothing: at 30 s for 480 rows, 16 rows a second.
#define PHOTO_ST ((PicPhoto*)(xs_ + align4(sizeof(PicHead))))
#define PHOTO_ROW(slot) ((uint8_t*)PHOTO_ST + align4(sizeof(PicPhoto)) + (size_t)(slot) * align4((size_t)PHOTO_ST->w * 3))
void Engine::photoInit(const Config& cfg) {
    PicPhoto& P = *PHOTO_ST;
    memset(&P, 0, sizeof(P));
    P.row[0] = P.row[1] = -1;
    if (!cfg.img[0]) return;
    memcpy(P.id, cfg.img, 9);
    P.w = cfg.imgW; P.h = cfg.imgH;
    P.mine = SEL(colors) == OPT_mine;
    P.nPal = nC_;
    for (uint8_t k = 0; k < nC_; k++) { P.pal[k][0] = toS(C_[k].r); P.pal[k][1] = toS(C_[k].g); P.pal[k][2] = toS(C_[k].b); }
    photoOpen();
    if (!P.file) P.retry = PHOTO_RETRY - 1;
}
// Opens the picture's file, if it is there and whole: the header says "SPC1" and the look's size, and
// the file is as long as that size needs.
void Engine::photoOpen() {
    PicPhoto& P = *PHOTO_ST;
    if (P.file || !P.id[0] || !g_pics || !g_pics->open) return;
    uint32_t size = 0;
    void* f = g_pics->open(P.id, &size);
    if (!f) return;
    uint8_t hd[PIC_HEADER];
    if (size != PIC_HEADER + (uint32_t)P.w * P.h * 3u || !g_pics->read(f, 0, hd, PIC_HEADER) || hd[0] != 'S' || hd[1] != 'P' || hd[2] != 'C' || hd[3] != '1' ||
        (uint32_t)(hd[4] | hd[5] << 8) != P.w || (uint32_t)(hd[6] | hd[7] << 8) != P.h) { g_pics->close(f); return; }
    P.fs = g_pics; P.file = f;
    P.row[0] = P.row[1] = -1;
}
void Engine::photoClose() {
    PicPhoto& P = *PHOTO_ST;
    if (P.file && P.fs) P.fs->close(P.file);
    P.file = 0; P.row[0] = P.row[1] = -1;
}
// Reads row r into a slot (and with My colors matches its pixels to the palette). False: it could not be
// read, and the file is closed, to be opened again later (it may have been replaced or removed).
bool Engine::photoRow(uint8_t slot, int32_t r) {
    PicPhoto& P = *PHOTO_ST;
    uint8_t* b = PHOTO_ROW(slot);
    const uint32_t len = (uint32_t)P.w * 3u;
    P.row[slot] = -1;
    if (!P.fs->read(P.file, PIC_HEADER + (uint32_t)r * len, b, len)) { photoClose(); P.retry = PHOTO_RETRY - 1; return false; }
    if (P.mine) for (uint32_t x = 0; x < P.w; x++) {
        const int32_t R = b[x * 3], G = b[x * 3 + 1], B = b[x * 3 + 2];
        uint32_t bd = 0xFFFFFFFFu; uint8_t best = 0;
        for (uint8_t k = 0; k < P.nPal; k++) {
            const int32_t dr = P.pal[k][0] - R, dg = P.pal[k][1] - G, db = P.pal[k][2] - B;
            const uint32_t dd = (uint32_t)(dr * dr + dg * dg + db * db);
            if (dd < bd) { bd = dd; best = k; }
        }
        b[x] = (uint32_t)(R * R + G * G + B * B) < bd ? 255 : best; // x <= 3x: this pixel's bytes are already read
    }
    P.row[slot] = (int16_t)r;
    return true;
}
void Engine::fxPhoto(float tf, Color* v) {
    PicPhoto& P = *PHOTO_ST;
    if (!P.id[0]) return;
    if (!P.file) {
        if (P.retry) { P.retry--; return; }
        P.retry = PHOTO_RETRY - 1;
        photoOpen();
        if (!P.file) return;
    }
    const int32_t w = P.w, h = P.h;
    const F q = F(tf) / O(dur), p = (q - F(ifloor(q))) * F(h);
    int32_t r0 = ifloor(p);
    if (r0 > h - 1) r0 = h - 1;
    if (r0 < 0) r0 = 0;
    const F f = p - F(r0);
    const int32_t r1 = r0 + 1 < h ? r0 + 1 : 0;
    int s0 = P.row[0] == r0 ? 0 : P.row[1] == r0 ? 1 : -1;
    if (s0 < 0) { s0 = P.row[0] == r1 ? 1 : 0; if (!photoRow((uint8_t)s0, r0)) return; }
    int s1 = P.row[0] == r1 ? 0 : P.row[1] == r1 ? 1 : -1;
    if (s1 < 0) { s1 = 1 - s0; if (!photoRow((uint8_t)s1, r1)) return; }
    const uint8_t* a = PHOTO_ROW(s0);
    const uint8_t* b = PHOTO_ROW(s1);
    const uint32_t n2 = 2u * n_;
    const V3 dark = v3(0.0f, 0.0f, 0.0f);
    for (uint32_t i = 0; i < n_; i++) {
        const uint32_t x = ((2u * i + 1u) * (uint32_t)w) / n2;
        V3 ca, cb;
        if (P.mine) { ca = a[x] == 255 ? dark : ld(C_[a[x]]); cb = b[x] == 255 ? dark : ld(C_[b[x]]); }
        else {
            ca = v3(gammaLin(a[x * 3]), gammaLin(a[x * 3 + 1]), gammaLin(a[x * 3 + 2]));
            cb = v3(gammaLin(b[x * 3]), gammaLin(b[x * 3 + 1]), gammaLin(b[x * 3 + 2]));
        }
        const V3 c = mix3(ca, cb, f);
        v[i].r = raw(c.r); v[i].g = raw(c.g); v[i].b = raw(c.b);
    }
}
#undef PHOTO_ROW
#undef PHOTO_ST

void Engine::fxPicture(float tf, float dtf, Color* v) {
    const int n = n_, L = nC_;
    const uint8_t pat = SEL(pattern);
    if (pat == OPT_photo) { fxPhoto(tf, v); return; }
    PicHead& hd = *(PicHead*)xs_;
    uint8_t* st = xs_ + align4(sizeof(PicHead));
    const F t = tf, dt = dtf, size = O(size);

    if (pat == OPT_meteors) {
        // fx.js pictureMeteors: shooting stars with fading tails, over stars that glint for a moment
        PicMet* met = (PicMet*)st;
        if (!hd.init) {
            hd.init = 1; hd.nMet = hd.nStar = 0;
            const F sc = F(n) / 157.0f, life = (F(n) + 3.0f + 26.0f * size * sc) / (10.0f * size * sc);
            hd.capMet = u16(fminF(F(400.0f), F(2.0f) * (O(rate) / 60.0f * sc * life) + 10.0f));
            hd.capStar = O(stars) > 0.0f ? u16(fminF(F(400.0f), F(2.0f) * (O(stars) * sc * size) + 10.0f)) : 0;
        }
        PicStar* star = (PicStar*)(st + (size_t)hd.capMet * sizeof(PicMet));
        const F sc = F(n) / 157.0f, ssc = size * sc;
        if (F(rnd()) < 1.0f - fexp(-dt * O(rate) / 60.0f * sc)) {
            const bool fwd = F(rnd()) < 0.5f;
            const uint32_t rs = r24(rnd()), rt = r24(rnd()), c = rndIdx((uint32_t)L);
            PicMet m; m.x = fwd ? -2.0f : raw(F(n) + 1.0f); m.a = rs | (fwd ? 0u : 1u << 24) | c << 25; m.b = rt;
            pushKeepNewest(met, hd.nMet, hd.capMet, m);
        }
        if (O(stars) > 0.0f) {
            const F m = O(stars) * sc * dt;
            for (int k = 0; k < 5 && F(rnd()) < m - F(k); k++) {
                const uint32_t i = rndIdx((uint32_t)n), rl = r24(rnd()), rp = r24(rnd()), c = rndIdx((uint32_t)L);
                PicStar s; s.age = 0.0f; s.a = rl | c << 24; s.b = (rp >> 2) << 10 | i;
                pushKeepNewest(star, hd.nStar, hd.capStar, s);
            }
        }
        uint16_t keep = 0;
        for (uint16_t k = 0; k < hd.nStar; k++) {
            PicStar s = star[k];
            const F age = F(s.age) + dt, life = (0.3f + fromR24(s.a) * 0.7f) * size;
            s.age = raw(age);
            if (!(age < life)) continue;
            const F pk = 0.4f + 0.5f * (F((int32_t)(s.b >> 10)) * 2.38418579e-7f); // its 22 bits
            add(v, n, (int)(s.b & 1023u), ld(C_[(s.a >> 24) % (uint32_t)L]), perc(pk * fsin(F(PI_F) * age / life)));
            star[keep++] = s;
        }
        hd.nStar = keep;
        keep = 0;
        for (uint16_t k = 0; k < hd.nMet; k++) {
            PicMet m = met[k];
            const bool fwd = !(m.a & (1u << 24));
            const F dir = fwd ? F(1.0f) : F(-1.0f);
            const F sp = (10.0f + fromR24(m.a) * 25.0f) * ssc, tail = (8.0f + fromR24(m.b) * 18.0f) * ssc;
            const F x = F(m.x) + dir * sp * dt;
            m.x = raw(x);
            const V3 c = ld(C_[((m.a >> 25) & 15u) % (uint32_t)L]);
            for (int32_t q = 0; F(q) < tail; q++) {
                const int32_t i = iround(x - dir * F(q));
                if (i >= 0 && i < n) { const F w = 1.0f - F(q) / tail; add(v, n, i, c, perc(w * w)); }
            }
            if (fwd ? x - tail < F(n) : x + tail > 0.0f) met[keep++] = m;
        }
        hd.nMet = keep;
        return;
    }

    if (!hd.init) { hd.init = 1; picCacheReset(pat, st); }
    PicSampler ps; ps.pat = pat; ps.L = L; ps.st = st;
    // light i (plus dx lights) at row (plus dy), as picture x and y: fx.js at(i, dx, dy)
    const bool tilt = ON(tilt);
    const F z = size, iz = 1.0f / z, row = t * 20.0f, kx = F(157.0f) / F(n);
    F ca = 1.0f, sa = 0.0f;
    if (tilt) {
        const F deg = O(tilt), a = deg * 0.0174532925f;
        sa = fsin(a); ca = fsin(a + 1.57079633f);
        // where the sine or cosine is one half, fx.js's double is a hair off it (sin 30 deg 0.49999999999999994,
        // cos 60 deg 0.5000000000000001), which decides lights that land exactly on a block's edge: lean the same way
        if (fabsF(deg) == 30.0f) sa = deg > 0.0f ? F(0.49999997f) : F(-0.49999997f);
        if (fabsF(deg) == 60.0f) ca = F(0.50000006f);
    }
    const F caZ = ca * 0.25f * iz, saZ = sa * 0.25f * iz, ca4 = ca * iz, sa4 = sa * 4.0f * iz;
    auto sample = [&](int i, F dx, F dy) -> int32_t {
        const F xb = (F(i) + 0.5f) * kx - 0.5f + dx, Y = row + dy;
        if (!tilt) return ps.at(xb * iz, Y * iz);
        const F X = xb * 4.0f;
        return ps.at(X * caZ + Y * saZ, Y * ca4 - xb * sa4); // ((X ca + Y sa) / 4 / z, (-X sa + Y ca) / z)
    };
    const F e = O(soft);
    if (e > 0.0f) {
        // ---- Edge softness (fx.js pictureSoftFast)
        PicSoft& S = *(PicSoft*)(st + align4(picCacheBytes(pat)));
        uint8_t* const mem = (uint8_t*)&S + align4(sizeof(PicSoft));
        const bool nib = picNib(pat, L);
        const size_t tapB = picTapBytes(nib, n);
        const uint32_t whole = 3u * (uint32_t)n;
        const F H = fmaxF(F(1.5f) * e, F(1.0f)), W = F(7.5f) * e, d = e / 2.5f * F(n) / 157.0f;
        const F lo = row - W * 0.5f, hi = row + W * 0.5f, hH = H * 0.5f;
        const int32_t k0 = ifloor(lo / H + 0.5f), k1 = ifloor(hi / H + 0.5f);
        auto weight = [&](int32_t k) -> F { const F c = F(k) * H; return (fminF(c + hH, hi) - fmaxF(c - hH, lo)) / W; };
        auto find = [&](int32_t k) -> int { for (int j = 0; j < PIC_TAPS; j++) if (S.used[j] && S.k[j] == k) return j; return -1; };
        PicTap rd;
        rd.ps = &ps; rd.key = mem; rd.n = n; rd.L = L; rd.nib = nib; rd.tilt = tilt; rd.camo = pat == OPT_camo;
        rd.kx = kx; rd.iz = iz; rd.caZ = caZ; rd.sa4 = sa4; rd.off[0] = -d; rd.off[1] = 0.0f; rd.off[2] = d; rd.yA = rd.yB = 0.0f;
        // the middle key of light i, and setting it
        auto mid = [&](const uint8_t* key, int i) -> uint32_t {
            if (!nib) return ((uint32_t)((const uint16_t*)key)[i] >> 5) & 31u;
            const uint32_t x = 3u * (uint32_t)i + 1u;
            return (uint32_t)(key[x >> 1] >> ((x & 1u) << 2)) & 15u;
        };
        auto setMid = [&](uint8_t* key, int i, uint32_t c) {
            if (!nib) { uint16_t& w = ((uint16_t*)key)[i]; w = (uint16_t)((w & ~(31u << 5)) | c << 5); return; }
            const uint32_t x = 3u * (uint32_t)i + 1u, sh = (x & 1u) << 2;
            key[x >> 1] = (uint8_t)((key[x >> 1] & ~(15u << sh)) | c << sh);
        };
        // reads samples done..upto of tap slot j (3 sweeps: keys at i - d, i, i + d); Smallest patch on the middle keys once whole
        auto readTap = [&](int j, uint32_t upto) {
            uint8_t* key = mem + (size_t)j * tapB;
            const F y = F(S.k[j]) * H;
            rd.key = key;
            if (!tilt) rd.yA = y * iz; else { rd.yA = y * saZ; rd.yB = y * ca4; }
            picTapRead(rd, S.done[j], upto);
            S.done[j] = (uint16_t)upto;
            if (upto < whole) return;
            S.used[j] = 2;
            const F minRun = O(minRun);
            if (minRun > 1.0f) for (int i = 0; i < n;) {
                int jj = i;
                const uint32_t mi = mid(key, i);
                while (jj + 1 < n && mid(key, jj + 1) == mi) jj++;
                if (i > 0 && jj < n - 1 && F(jj - i + 1) < minRun && mid(key, i - 1) == mid(key, jj + 1)) {
                    const uint32_t c = mid(key, i - 1);
                    for (int q = i; q <= jj; q++) setMid(key, q, c);
                }
                i = jj + 1;
            }
        };
        auto take = [&](int32_t k) -> int { // a free slot (or one no tap near the window holds) for tap k
            for (int j = 0; j < PIC_TAPS; j++) if (!S.used[j]) { S.used[j] = 1; S.k[j] = k; S.done[j] = 0; return j; }
            return -1;
        };
        // the taps that carry weight: first..last. Others go, except the ones after them (read ahead)
        const F wMin = 1e-5f;
        int32_t first = k1 + 1, last = k0 - 1;
        for (int32_t k = k0; k <= k1; k++) if (weight(k) > wMin) { if (first > k1) first = k; last = k; }
        if (first > last) { first = k0; last = k0 - 1; }
        for (int j = 0; j < PIC_TAPS; j++) if (S.used[j] && (S.k[j] < first || S.k[j] > last + PIC_TAPS)) S.used[j] = 0;
        // ... whole
        int slot[PIC_TAPS]; uint32_t wq[PIC_TAPS]; int nT = 0;
        for (int32_t k = first; k <= last && nT < PIC_TAPS; k++) {
            const F w = weight(k);
            if (!(w > wMin)) continue;
            int j = find(k);
            if (j < 0) j = take(k);
            if (j < 0) continue; // (never: at most 6 carry weight)
            if (S.used[j] != 2) readTap(j, whole);
            slot[nT] = j; wq[nT] = (uint32_t)ifloor(w * 16384.0f + 0.5f); nT++;
        }
        // the palette, dark and tartan's pairs as 14-bit integers (scaled down when a color is above 1)
        F cmax = 1.0f;
        for (int c = 0; c < L; c++) cmax = fmaxF(cmax, fmaxF(F(C_[c].r), fmaxF(F(C_[c].g), F(C_[c].b))));
        const F sc = F(16384.0f) / cmax;
        uint32_t tab[32][3];
        memset(tab, 0, sizeof(tab)); // dark: 15 or 31
        auto put = [&](uint32_t cd, const V3& c) { tab[cd][0] = (uint32_t)ifloor(c.r * sc + 0.5f); tab[cd][1] = (uint32_t)ifloor(c.g * sc + 0.5f); tab[cd][2] = (uint32_t)ifloor(c.b * sc + 0.5f); };
        for (int c = 0; c < L; c++) put((uint32_t)c, ld(C_[c]));
        if (pat == OPT_tartan) for (int a = 0; a < 4; a++) for (int b = 0; b < 4; b++) put(16u + (uint32_t)(a << 2 | b), mix3(ld(C_[a % L]), ld(C_[b % L]), F(0.5f)));
        const F back = 1.0f / (F(3.0f) * sc * 16384.0f);
        if (nib) for (int i = 0; i < n; i += 2) { // two lights at a time: their 6 keys are 3 bytes
            uint32_t r0 = 0, g0 = 0, b0 = 0, r1 = 0, g1 = 0, b1 = 0;
            const size_t o = (size_t)(i >> 1) * 3;
            for (int q = 0; q < nT; q++) {
                const uint8_t* kp = mem + (size_t)slot[q] * tapB + o;
                const uint32_t kw = (uint32_t)kp[0] | (uint32_t)kp[1] << 8 | (uint32_t)kp[2] << 16, w = wq[q];
                const uint32_t* c0 = tab[kw & 15u]; const uint32_t* c1 = tab[(kw >> 4) & 15u]; const uint32_t* c2 = tab[(kw >> 8) & 15u];
                r0 += (c0[0] + c1[0] + c2[0]) * w; g0 += (c0[1] + c1[1] + c2[1]) * w; b0 += (c0[2] + c1[2] + c2[2]) * w;
                c0 = tab[(kw >> 12) & 15u]; c1 = tab[(kw >> 16) & 15u]; c2 = tab[kw >> 20];
                r1 += (c0[0] + c1[0] + c2[0]) * w; g1 += (c0[1] + c1[1] + c2[1]) * w; b1 += (c0[2] + c1[2] + c2[2]) * w;
            }
            v[i].r = raw(F((int32_t)r0) * back); v[i].g = raw(F((int32_t)g0) * back); v[i].b = raw(F((int32_t)b0) * back);
            if (i + 1 < n) { v[i + 1].r = raw(F((int32_t)r1) * back); v[i + 1].g = raw(F((int32_t)g1) * back); v[i + 1].b = raw(F((int32_t)b1) * back); }
        }
        else for (int i = 0; i < n; i++) {
            uint32_t r = 0, g = 0, b = 0;
            for (int q = 0; q < nT; q++) {
                const uint32_t kw = ((const uint16_t*)(mem + (size_t)slot[q] * tapB))[i], w = wq[q];
                const uint32_t* c0 = tab[kw & 31u]; const uint32_t* c1 = tab[(kw >> 5) & 31u]; const uint32_t* c2 = tab[(kw >> 10) & 31u];
                r += (c0[0] + c1[0] + c2[0]) * w; g += (c0[1] + c1[1] + c2[1]) * w; b += (c0[2] + c1[2] + c2[2]) * w;
            }
            v[i].r = raw(F((int32_t)r) * back); v[i].g = raw(F((int32_t)g) * back); v[i].b = raw(F((int32_t)b) * back);
        }
        // Read ahead into the free slots, the taps after the window in order, each slice a stretch of one
        // sweep. As much a frame as keeps every one of them whole by the frame the window reaches it, were
        // the frames ahead as long as this one, spread evenly over the frames until then (the earliest
        // deadline decides): about 3n samples every H rows, the same each frame, so no frame is slower than
        // the rest. (A tap whose share starts within a quarter of a frame after a frame is due by that one.)
        const F step = F(dtf) * 20.0f; // rows this frame
        if (step > 0.0f) {
            uint32_t need = 0, ahead = 0;
            int spare = 0;
            for (int j = 0; j < PIC_TAPS; j++) if (!S.used[j]) spare++;
            for (int32_t k = last + 1; k <= last + PIC_TAPS; k++) {
                const int j = find(k);
                if (j >= 0) ahead += whole - S.done[j];
                else if (spare > 0) { spare--; ahead += whole; }
                else break; // no slot for it yet
                const F f = (F(k) * H - hH - hi) / step - 0.25f; // frames after this one before it carries weight
                const uint32_t frames = f < 0.0f ? 1u : f > 4096.0f ? 4097u : (uint32_t)ifloor(f) + 1u;
                const uint32_t m = (ahead + frames - 1u) / frames;
                if (m > need) need = m;
            }
            for (int32_t k = last + 1; need > 0 && k <= last + PIC_TAPS; k++) {
                int j = find(k);
                if (j < 0) j = take(k);
                if (j < 0) break; // no slot free
                if (S.used[j] == 2) continue;
                const uint32_t left = whole - S.done[j], per = left < need ? left : need;
                readTap(j, S.done[j] + per);
                need -= per;
            }
        }
        return;
    }
    for (int i = 0; i < n; i++) keyPut(v[i], sample(i, F(0.0f), F(0.0f)));
    // Smallest patch: a short run with the same color on both sides takes that color
    const F minRun = O(minRun);
    if (minRun > 1.0f) for (int i = 0; i < n;) {
        int j = i;
        const int32_t ki = keyGet(v[i]);
        while (j + 1 < n && keyGet(v[j + 1]) == ki) j++;
        if (i > 0 && j < n - 1 && F(j - i + 1) < minRun) { const int32_t kl = keyGet(v[i - 1]); if (kl == keyGet(v[j + 1])) for (int k = i; k <= j; k++) keyPut(v[k], kl); }
        i = j + 1;
    }
    // the colors: a palette color, two half and half, or dark
    auto colorOf = [&](int32_t k, V3& c) -> bool {
        if (k < 0) return false;
        if (k >= PIC_PAIR) { const int32_t p = k - PIC_PAIR; c = mix3(ld(C_[(p >> 4) % L]), ld(C_[(p & 15) % L]), F(0.5f)); }
        else c = ld(C_[k % L]);
        return true;
    };
    for (int i = 0; i < n; i++) { V3 c; const int32_t k = keyGet(v[i]); v[i].r = 0.0f; if (colorOf(k, c)) { v[i].r = raw(c.r); v[i].g = raw(c.g); v[i].b = raw(c.b); } }
}
