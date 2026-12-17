// ---------------------------------------------------------------- rblends (fx.js rblends: random start points)
// Every so often a color starts at a random light and spreads both ways. Each start point is a layer,
// newest on top, covering what is under it out to its spreading edge (and, with a band width, only back
// to its trailing edge). Under them all: one color (a ground layer), the colors sliding as in Blends,
// or dark. Mixing is in screen values; each light eases toward its color, as in Blends.
//
// State (xs_, zeroed by configure; set up on the first frame, drawing fx.js's random numbers there):
//   RbHead                    16 bytes: s.g (kept in [0, 1)), the next id, the layer count, capacity
//   RbLayer[cap]              32 bytes each, in fx.js's list order (the ground layer first when there is one)
//   key  int32 a light        this frame's color key (fx.js s.key), for Smallest patch
//   bl   uint16 x 3 a light   each light's eased screen color * 256 (fx.js s.bl), dithered like blends
//   own  uint16 a light       the id of the top layer covering it last frame (fx.js s.own; 0xFFFF = none)
//   ate, kp, chg  a byte each  fx.js s.ate and s.kp, and whether the top layer changed this frame (s.own2 != s.own)
// The frame's own colors (fx.js s.px) are worked out in the output buffer itself, then eased into bl.
// Layer ids are 16 bits: they are only compared for being equal, frame to frame.
// Capacity: fx.js keeps at most 80 layers (81 while a new one is being drawn). Layers that live a
// limited time get room for twice as many as they can reach on average, plus 10 (and the ground), never more than 81;
// if that ever runs out the oldest is dropped, as fx.js does at 80.
namespace {
struct RbLayer { float c, a, R, ph, al, sp, rv; uint16_t id; uint8_t k, fl; }; // fl: 1 ground, 2 seen
struct RbHead { float g; uint16_t nid, nL, cap; uint8_t init, b0; uint32_t pad; }; // b0: the first frame snaps
static_assert(sizeof(RbLayer) == 32 && sizeof(RbHead) == 16, "rblends layout");
const uint16_t RB_MAX = 81;
uint16_t rbCap(float rate, float life, float fade) {
    if (!(life < INF)) return RB_MAX;
    const F want = F(2.0f) * F(rate) / 60.0f * (F(life) + F(fade) + 0.1f) + 11.0f; // and the ground layer
    return want >= F(RB_MAX) ? RB_MAX : (uint16_t)ifloor(want) + 1;
}
}

size_t Engine::rblendsBytes() const {
    const size_t cap = rbCap(o_[oi_[K_rate]], o_[oi_[K_life]], o_[oi_[K_fade]]);
    return sizeof(RbHead) + cap * sizeof(RbLayer) + (size_t)n_ * (4 + 6 + 2 + 3);
}

void Engine::fxRblends(float, float dtf, Color* v) {
    const int n = n_, L = nC_;
    const F dt = dtf, nF = F(n), LF = F(L);
    RbHead* h = (RbHead*)xs_;
    if (!h->init) h->cap = rbCap(o_[oi_[K_rate]], o_[oi_[K_life]], o_[oi_[K_fade]]);
    const uint16_t cap = h->cap;
    RbLayer* Ls = (RbLayer*)(xs_ + sizeof(RbHead));
    int32_t* key = (int32_t*)(Ls + cap);
    uint16_t* bl = (uint16_t*)(key + n);
    uint16_t* own = bl + (size_t)n * 3;
    uint8_t* ate = (uint8_t*)(own + n);
    uint8_t* kp = ate + n;
    uint8_t* chg = kp + n;

    const bool one = SEL(send) != OPT_all, slow = SEL(ease) == OPT_slow;
    const uint8_t under = SEL(under), pick = SEL(pick);
    const F sgn = SEL(way) == OPT_in ? F(1.0f) : F(-1.0f);
    const F W = O(width), fe = O(front), cyc = O(flow) / 10.9f, invLen = 1.0f / O(len), hold = O(hold);
    const bool band = W < INF, lives = O(life) < INF, perm = !band && !lives, soft = fe > 0.0f;
    const F invFe = soft ? 1.0f / fe : F(0.0f);
    const bool holdStep = hold >= 1.0f;
    const F invHold = holdStep ? F(0.0f) : 1.0f / (1.0f - hold), hold2 = hold / 2.0f;
    V3 C[STRAND_MAX_COLORS];
    for (int j = 0; j < L; j++) C[j] = toScr(C_[j]);

    if (!h->init) {
        h->init = 1; h->g = rnd(); h->nid = 1; h->nL = 0;
        for (int i = 0; i < n; i++) own[i] = 0xFFFF;
        if (under == OPT_color) {
            RbLayer& g = Ls[h->nL++];
            memset(&g, 0, sizeof g);
            g.R = INF; g.k = (uint8_t)rndIdx((uint32_t)L); g.ph = rnd(); g.al = 1.0f; g.fl = 1; g.id = 0;
        }
        h->b0 = 1;
    }
    F g = F(h->g) + cyc * dt;
    g = g - F(ifloor(g));
    h->g = raw(g);

    // fx.js palAt: the palette at ph (in loops), blended per Hold, and the index of the color it is past
    auto palAt = [&](F ph, V3& out) -> int32_t {
        const F x = (ph - F(ifloor(ph))) * LF;
        const int32_t xi = ifloor(x), a = xi >= L ? xi - L : xi;
        const F f0 = x - F(xi);
        const F f = holdStep ? (f0 < 0.5f ? F(0.0f) : F(1.0f)) : clampF((f0 - hold2) * invHold, F(0.0f), F(1.0f));
        out = mix3(C[a], C[a + 1 < L ? a + 1 : 0], f);
        return a;
    };
    // fx.js cov: how much layer r covers light i (its edge softened over Edge softness, its fade)
    auto cov = [&](const RbLayer& r, F fi) -> F {
        if (r.fl & 1) return F(1.0f);
        const F d = fabsF(fi - F(r.c)), R = F(r.R);
        F m = soft ? clampF((R - d) * invFe + 0.5f, F(0.0f), F(1.0f)) : d <= R ? F(1.0f) : F(0.0f);
        if (band && m > 0.0f) m = fminF(m, soft ? clampF((d - (R - W)) * invFe + 0.5f, F(0.0f), F(1.0f)) : d >= R - W ? F(1.0f) : F(0.0f));
        return m * F(r.al);
    };
    auto phAt = [&](const RbLayer& r, F fi) -> F { return F(r.ph) + F(r.a) * cyc + sgn * fabsF(fi - F(r.c)) * invLen; };
    V3 tmp;

    // grow, age and fade the layers
    const F reach = O(reach), spread = O(spread), life = O(life), fade = O(fade);
    for (int j = 0; j < h->nL; j++) {
        RbLayer& r = Ls[j];
        if (r.fl & 1) continue;
        const F a = F(r.a) + dt;
        r.a = raw(a);
        const F lim = reach * F(r.rv), R = spread >= INF ? F(INF) : a * spread * F(r.sp);
        r.R = raw(lim >= INF ? R : slow ? lim * (1.0f - fexp(-R / lim)) : fminF(R, lim));
        if (lives) r.al = raw(clampF(1.0f - (a - life) / fade, F(0.0f), F(1.0f)));
    }
    // a new start point
    if (O(rate) > 0.0f && F(rnd()) < dt * O(rate) / 60.0f) {
        const F c = clampF(nF / 2.0f + (F(rnd()) - 0.5f) * nF * O(place), F(0.0f), nF - 1.0f);
        int32_t ku = -1;
        { // fx.js kAt(Math.round(c))
            const F fi = F(iround(c));
            bool found = false;
            for (int j = h->nL - 1; j >= 0; j--) {
                const RbLayer& r = Ls[j];
                if (cov(r, fi) >= 0.5f) { ku = one || (r.fl & 1) ? (int32_t)r.k : palAt(phAt(r, fi), tmp); found = true; break; }
            }
            if (!found) ku = under == OPT_blends ? palAt(g - fi * invLen, tmp) : -1;
        }
        int32_t k;
        if (pick == OPT_next) k = (ku + 1) % L;
        else if (pick == OPT_diff && L > 1 && ku >= 0) k = (ku + 1 + (int32_t)rndIdx((uint32_t)(L - 1))) % L;
        else k = (int32_t)rndIdx((uint32_t)L);
        const F ph = pick == OPT_any && !one ? F(rnd()) : (F(k) + 0.5f) / LF;
        const F sp = 1.0f - O(speedVar) * F(rnd()), rv = 1.0f - O(reachVar) * F(rnd());
        if (h->nL >= cap) { // out of room: the oldest goes (fx.js's own limit, at 80)
            const int at = Ls[0].fl & 1 ? 1 : 0;
            memmove(Ls + at, Ls + at + 1, sizeof(RbLayer) * (h->nL - at - 1));
            h->nL--;
        }
        RbLayer& r = Ls[h->nL++];
        r.id = h->nid++; r.c = raw(c); r.a = 0.0f; r.R = 0.0f; r.k = (uint8_t)k; r.ph = raw(ph); r.al = 1.0f;
        r.sp = raw(sp); r.rv = raw(rv); r.fl = 0;
    }

    // draw, top layer first, so each light stops once it is covered. The frame's colors go in v for now.
    const F kEase = h->b0 ? F(1.0f) : 1.0f - fpow(lagLeft(O(soft)), dt / 0.06f);
    const bool first = h->b0;
    h->b0 = 0;
    for (int j = 0; j < h->nL; j++) Ls[j].fl &= 1;
    const int nL = h->nL;
    // the lights each layer can reach this frame (a light or two to spare; the ground and the endless ones
    // reach every light), so a light only works out the layers that can cover it
    int16_t lo[RB_MAX], hi[RB_MAX];
    for (int j = 0; j < nL; j++) {
        const RbLayer& r = Ls[j];
        lo[j] = 0; hi[j] = (int16_t)(n - 1);
        if (r.fl & 1) continue;
        if (!(F(r.al) > 0.0f)) { lo[j] = 1; hi[j] = 0; continue; }
        const F B = F(r.R) + fe * 0.5f + 2.0f;
        if (!(B < nF)) continue;
        const int32_t a = ifloor(F(r.c) - B), b = ifloor(F(r.c) + B) + 1;
        lo[j] = (int16_t)(a < 0 ? 0 : a); hi[j] = (int16_t)(b > n - 1 ? n - 1 : b);
    }
    for (int i = 0; i < n; i++) {
        const F fi = F(i);
        V3 px = v3(0.0f, 0.0f, 0.0f);
        F T = 1.0f;
        uint16_t top = 0xFFFF;
        int32_t kk = -2;
        for (int j = nL - 1; j >= 0 && T > 1e-3f; j--) {
            if (i < lo[j] || i > hi[j]) continue;
            RbLayer& r = Ls[j];
            const F m = cov(r, fi);
            if (m <= 0.0f) continue;
            if (top == 0xFFFF) top = r.id;
            const bool plain = one || (r.fl & 1);
            V3 c;
            int32_t ka = r.k;
            if (plain) c = C[r.k]; else ka = palAt(phAt(r, fi), c);
            if (kk == -2 && m >= 0.5f) { kk = ka; kp[i] = !(r.fl & 1) && F(r.a) < 1.0f ? 1 : 0; }
            const F tm = T * m;
            if (tm > 1e-3f) r.fl |= 2;
            px.r = px.r + tm * c.r; px.g = px.g + tm * c.g; px.b = px.b + tm * c.b;
            T = T * (1.0f - m);
        }
        // under it all: the colors sliding by (worked out once, for both)
        const bool slide = under == OPT_blends && (kk == -2 || T > 1e-3f);
        const int32_t ga = slide ? palAt(g - fi * invLen, tmp) : -1;
        if (kk == -2) { kk = ga; kp[i] = 0; }
        if (T > 1e-3f && slide) { px.r = px.r + T * tmp.r; px.g = px.g + T * tmp.g; px.b = px.b + T * tmp.b; }
        key[i] = kk;
        chg[i] = top != own[i];
        own[i] = top;
        v[i].r = raw(px.r); v[i].g = raw(px.g); v[i].b = raw(px.b);
    }
    const F mr = O(minRun);
    eatSpecks(&v[0].r, n, key, kp, mr > 1.0f ? -ifloor(-mr) : 0, ate); // ceil: the same test on whole run lengths
    // ease each light toward its color (screen * 256, dithered like blends); Edge softness 0: a passing edge switches it at once
    const bool snapAll = first || !(kEase < 1.0f);
    uint32_t kq = 0;
    if (!snapAll) { const F kc = fmaxF(kEase, F(0.0f)); STRAND_CONV(); kq = (uint32_t)raw(kc * 4294967296.0f); }
    for (int i = 0; i < n; i++) {
        const bool snap = snapAll || (!soft && chg[i]);
        const uint32_t hh = hash32(i, (int32_t)(frame_ ^ 0x165667b1u));
        const uint32_t dith[3] = { hh, (hh << 11) | (hh >> 21), (hh << 22) | (hh >> 10) };
        float* out = &v[i].r;
        for (int q = 0; q < 3; q++) {
            STRAND_CONV();
            const int32_t cq = (int32_t)raw(clampF(F(out[q]) * 256.0f + 0.5f, F(0.0f), F(65535.0f)));
            uint16_t& w = bl[i * 3 + q];
            int32_t nw = cq;
            if (!snap) nw = (int32_t)w + (int32_t)(((int64_t)(cq - (int32_t)w) * kq + dith[q]) >> 32);
            w = (uint16_t)nw;
            out[q] = raw(gammaLin16((uint32_t)nw));
        }
    }
    // drop the layers that are gone for good: faded out, a band rolled off both ends, or (when colors only
    // grow and never fade) hidden under newer ones
    int m = 0;
    for (int j = 0; j < nL; j++) {
        const RbLayer& r = Ls[j];
        bool keep;
        if (r.fl & 1) keep = !perm || (r.fl & 2);
        else keep = r.al > 0.0f && !(band && F(r.R) - W - fe > fmaxF(F(r.c), nF - 1.0f - F(r.c))) && (!perm || (r.fl & 2) || j == nL - 1);
        if (keep) Ls[m++] = r;
    }
    if (m > RB_MAX - 1) { // fx.js splice: the oldest past 80 go (never the ground)
        const int at = m && (Ls[0].fl & 1) ? 1 : 0, cut = m - (RB_MAX - 1);
        memmove(Ls + at, Ls + at + cut, sizeof(RbLayer) * (m - at - cut));
        m -= cut;
    }
    h->nL = (uint16_t)m;
}
