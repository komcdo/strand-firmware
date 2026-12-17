// ---------------------------------------------------------------- noise along the strand (wander, wander blends)
namespace {
// fx.js pn2 along a row: y is fixed for the frame and x moves slowly along the strand, so the four
// corner hashes of a cell are worked out once per cell (and folded with the row's y ease into A + B * u).
struct WnRow {
    int32_t s, j, ci; F w, A, B;
    void init(F y, int32_t salt) {
        s = salt; j = ifloor(y);
        const F fy = y - F(j);
        w = fy * fy * (3.0f - 2.0f * fy);
        ci = -2147483647 - 1;
    }
    STRAND_OUTLINE F at(F x) {
        const int32_t i = ifloor(x);
        if (i != ci) {
            ci = i;
            const F a = ph2(i, j, s), b = ph2(i + 1, j, s), c = ph2(i, j + 1, s), d = ph2(i + 1, j + 1, s);
            A = a + (c - a) * w; B = (b - a) + (a - b - c + d) * w;
        }
        const F fx = x - F(i);
        return A + B * (fx * fx * (3.0f - 2.0f * fx));
    }
};
// fx.js psn (pfbm, 2 octaves) at x = i * dx for i = 0, 1, 2, ... in turn, y fixed. Within a cell each
// octave is a cubic in x (A + B * u, u the cell's ease), so while neither octave changes cell psn is one
// cubic in i, stepped by forward differences: three adds a light. When an octave enters a new cell (an
// integer count of lights, worked out on entering), both are worked out afresh at that light. sn()
// returns psn * scale + offset (the caller's constants, folded into the cubic).
struct WnPsn {
    struct Oct { int32_t ci, left; F A, B, dx, w; int32_t j, s; };
    Oct o[2]; F p, d1, d2, d3, sc, off; int32_t i;
    void init(F y, int32_t salt, F step, F scale = F(1.0f), F offset = F(0.0f)) {
        sc = scale; off = offset;
        for (int k = 0; k < 2; k++) {
            Oct& q = o[k];
            const F yy = y * F(PFBM_F[k]);
            q.s = salt + k * 17; q.j = ifloor(yy);
            const F fy = yy - F(q.j);
            q.w = fy * fy * (3.0f - 2.0f * fy);
            q.dx = step * F(PFBM_F[k]); q.ci = -2147483647 - 1;
        }
        i = 0; refresh();
    }
    STRAND_OUTLINE void refresh() {
        p = d1 = d2 = 0.0f; d3 = 0.0f;
        const F kk[2] = { F(1.33333333f), F(0.666666667f) }; // psn = 2 * (.5 a + .25 b) / .75 - 1
        for (int k = 0; k < 2; k++) {
            Oct& q = o[k];
            const F x = F(i) * q.dx;
            const int32_t c = ifloor(x);
            if (c != q.ci) {
                q.ci = c;
                const F a = ph2(c, q.j, q.s), b = ph2(c + 1, q.j, q.s), cc = ph2(c, q.j + 1, q.s), d = ph2(c + 1, q.j + 1, q.s);
                q.A = a + (cc - a) * q.w; q.B = (b - a) + (a - b - cc + d) * q.w;
            }
            // lights until x reaches the next cell (at least 1)
            const int32_t m = q.dx > 0.0f ? ifloor((F(c + 1) - x) / q.dx) : 2147483647;
            q.left = m < 1 ? 1 : m + (F(i + m) * q.dx < F(c + 1) ? 1 : 0);
            // u(z) = 3z^2 - 2z^3 and its first three differences for a step h, at z
            const F z = x - F(c), h = q.dx, z2 = z * z, h2 = h * h, h3 = h2 * h, kS = kk[k] * sc, kB = kS * q.B;
            p = p + kS * (q.A + q.B * (z2 * (3.0f - 2.0f * z)));
            d1 = d1 + kB * (6.0f * z * h + 3.0f * h2 - 6.0f * z2 * h - 6.0f * z * h2 - 2.0f * h3);
            d2 = d2 + kB * (6.0f * h2 - 12.0f * z * h2 - 12.0f * h3);
            d3 = d3 + kB * (-12.0f * h3);
        }
        p = p + (off - sc);
    }
    // psn at the next light
    F sn() {
        if (o[0].left <= 0 || o[1].left <= 0) refresh();
        const F v = p;
        p = p + d1; d1 = d1 + d2; d2 = d2 + d3;
        o[0].left--; o[1].left--; i++;
        return v;
    }
};
// x mod 256 for x a few times 256 at most either way
STRAND_HOT inline F wrap256(F x) {
    while (x >= 256.0f) x = x - 256.0f;
    while (x < 0.0f) x = x + 256.0f;
    return x;
}
// fx.js pfbm (1 or 2 octaves) along a row
struct WnFbm {
    WnRow r[2]; int oct;
    void init(F y, int32_t salt, int octaves) {
        oct = octaves;
        for (int k = 0; k < oct; k++) r[k].init(y * F(PFBM_F[k]), salt + k * 17);
    }
    F at(F x) {
        F t = 0.5f * r[0].at(x);
        if (oct > 1) t = t + 0.25f * r[1].at(x * F(PFBM_F[1]));
        return t * F(PFBM_INV[oct]);
    }
    F sn(F x) { return (at(x) - 0.5f) * 2.0f; } // fx.js psn
};
// wander's state, at the start of xs_: then the two color orders (s.pa, s.pb) and each light's eased
// color (s.wb) as uint16 (1 = 32768), dithered like blends
struct WanderSt {
    float base, T, swT, swX; // s.base, s.T, the swap's age and the light it spreads from
    int32_t sd;              // s.seed
    uint8_t init, w0, sw;    // set up; first frame (snap); a swap is spreading
};
} // namespace

size_t Engine::wanderBytes() const { return align4(sizeof(WanderSt)) + align4(2u * nC_) + align4((size_t)n_ * 6); }

// Wander Blends: the palette is laid along the strand and drifts, but not as one block (fx.js wander).
// The drift speed wanders with Restlessness, slow 2-D noise bends the palette, Scramble lets each light
// drift in and out of phase, and now and then two colors trade places, the change spreading out from one
// light. Each light eases toward its color over Smoothing.
void Engine::fxWander(float dtf, Color* v) {
    const int n = n_, L = nC_;
    WanderSt& st = *(WanderSt*)xs_;
    uint8_t* pa = xs_ + align4(sizeof(WanderSt));
    uint8_t* pb = pa + L;
    uint16_t* wb = (uint16_t*)(xs_ + align4(sizeof(WanderSt)) + align4(2u * L));
    const F dt = dtf, R = O(restless);
    if (!st.init) {
        st.base = ON(start) ? o_[oi_[K_start]] : rnd();
        st.sd = (int32_t)rndIdx(997);
        st.T = 0.0f; st.w0 = 1; st.sw = 0; st.init = 1;
        for (int j = 0; j < L; j++) pa[j] = pb[j] = (uint8_t)j;
    }
    st.T = raw(F(st.T) + dt);
    const F T = st.T;
    const int32_t sd = st.sd;
    // drift speed: 1x runs through the palette about every 11 s; Restlessness swings it by up to +-2x
    WnFbm spN; spN.init(F(1.7f), 701 + sd, 2);
    const F sp = O(drift) / 11.0f * (1.0f + R * 2.0f * (spN.at(T * 0.045f) - 0.5f) * 2.0f);
    st.base = raw(fmodF(F(st.base) + sp * dt, F(1.0f)));
    // color swaps spread out from a random light at about 12 lights a second, each light fading in 2 s
    const F vel = 12.0f * F(n) / 157.0f, fade = 2.0f;
    if (st.sw) {
        st.swT = raw(F(st.swT) + dt);
        if (F(st.swT) > F(n) / vel + fade) { for (int j = 0; j < L; j++) pa[j] = pb[j]; st.sw = 0; }
    } else if (o_[oi_[K_swapEvery]] < INF && L > 1 && F(rnd()) < dt / O(swapEvery)) {
        const uint32_t a = rndIdx((uint32_t)L);
        uint32_t z = rndIdx((uint32_t)L - 1u);
        if (z >= a) z++;
        for (int j = 0; j < L; j++) pb[j] = pa[j];
        pb[a] = pa[z]; pb[z] = pa[a];
        st.swX = raw(F(rnd()) * F(n)); st.swT = 0.0f; st.sw = 1;
    }
    // uneven weights travel with their colors: the bands of each order
    Bands bA, bB;
    if (cw_) {
        float wA[STRAND_MAX_COLORS], wB[STRAND_MAX_COLORS];
        for (int j = 0; j < L; j++) { wA[j] = w_[pa[j]]; wB[j] = w_[pb[j]]; }
        bA.init(wA, L, F(cwT_));
        if (st.sw) bB.init(wB, L, F(cwT_));
    }
    const F blend = O(blend), LF = F(L), invB = 1.0f / fmaxF(F(0.001f), blend), offB = 0.5f - 0.5f * invB;
    const bool sharp = blend < 1.0f;
    // the palette in 16-bit units (1 = 32768) plus the 0.5 that rounds them, for the easing below (mixes keep it)
    V3 cs[STRAND_MAX_COLORS];
    for (int j = 0; j < L; j++) cs[j] = v3(F(C_[j].r) * 32768.0f + 0.5f, F(C_[j].g) * 32768.0f + 0.5f, F(C_[j].b) * 32768.0f + 0.5f);
    // color at place f: weighted, f is in 0..1; even, any f (the palette repeats every 1)
    auto colorAt = [&](const uint8_t* perm, const Bands& bands, F f) -> V3 {
        int32_t a; F fr;
        if (cw_) { bands.at(f, a, fr); if (a >= L) a -= L; }
        else { const F pos = f * LF; a = ifloor(pos); fr = pos - F(a); a %= L; if (a < 0) a += L; }
        int32_t b = a + 1; if (b >= L) b -= L;
        if (sharp) fr = clampF(fr * invB + offB, F(0.0f), F(1.0f)); // fx.js soften: (fr - .5) * invB + .5
        return mix3(cs[perm[a]], cs[perm[b]], fr);
    };
    // the palette repeats every 85 lights at Color length 1x; the bends are about half that wide
    const F stretch = O(stretch), per = 1.0f / (85.0f * stretch), ws = 1.0f / (40.0f * stretch), amp = R * 1.8f, sc = O(scramble) * 0.3f;
    const F kk = st.w0 || !(o_[oi_[K_smooth]] > 0.0f) ? F(1.0f) : 1.0f - fexp(-dt / O(smooth));
    st.w0 = 0;
    const bool snap = !(kk < 1.0f);
    uint32_t kq = 0;
    if (!snap) { STRAND_CONV(); kq = (uint32_t)raw(kk * 4294967296.0f); }
    WnPsn bend; if (amp != 0.0f) bend.init(T * 0.09f, 702 + sd, ws, amp);
    // scramble: fx.js sc * (vnoise(T * .12 + hash(i, 703 + sd) * 50, 704 + i) - .5) * 2, with the hashes kept as 24-bit ints
    const F base = st.base - sc, ts = T * 0.12f, swT = st.swT, swX = st.swX, invVel = 1.0f / vel;
    const F sc2 = sc * 2.0f * 5.96046448e-8f, h50 = 50.0f * 5.96046448e-8f;
    const bool bendOn = amp != 0.0f, scOn = sc != 0.0f;
    F fi = 0.0f; // i, as a float
    for (int i = 0; i < n; i++, fi = fi + 1.0f) {
        F f = base + fi * per;
        if (bendOn) f = f + bend.sn(); // amp * psn
        if (scOn) {
            const F x = ts + F((int32_t)(hash32(i, 703 + sd) >> 8)) * h50;
            const int32_t xi = ifloor(x);
            const F fx = x - F(xi);
            const int32_t ha = (int32_t)(hash32(xi, 704 + i) >> 8), hb = (int32_t)(hash32(xi + 1, 704 + i) >> 8);
            f = f + sc2 * (F(ha) + F(hb - ha) * (fx * fx * (3.0f - (fx + fx))));
        } else f = f + sc; // (base has sc taken off)
        if (cw_) { f = f - F(ifloor(f)); if (f >= 1.0f) f = F(0.0f); } // mod 1
        V3 c = colorAt(pa, bA, f);
        if (st.sw) {
            const F e = clampF((swT - fabsF(fi - swX) * invVel) * 0.5f, F(0.0f), F(1.0f)); // fade 2 s
            if (e > 0.0f) c = mix3(c, colorAt(pb, bB, f), e * e * (3.0f - 2.0f * e));
        }
        const uint32_t h = hash32(i, (int32_t)(frame_ ^ 0x27d4eb2fu));
        const uint32_t dith[3] = { h, (h << 11) | (h >> 21), (h << 22) | (h >> 10) };
        const F ch[3] = { c.r, c.g, c.b };
        float* out = &v[i].r;
        for (int q = 0; q < 3; q++) {
            STRAND_CONV();
            const int32_t cq = (int32_t)raw(fminF(ch[q], F(65535.0f))); // colors are >= 0; cs has the 0.5
            uint16_t& w = wb[i * 3 + q];
            int32_t nw = cq;
            if (!snap) nw = (int32_t)w + (int32_t)(((int64_t)(cq - (int32_t)w) * kq + dith[q]) >> 32);
            w = (uint16_t)nw;
            out[q] = raw(F(out[q]) + F(nw) * 3.05175781e-5f);
        }
    }
}
