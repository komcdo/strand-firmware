// ---------------------------------------------------------------- wander blends (fx.js wblends)
// Blends, plus settings that let the slide speed (pace), each light's place in the palette (regions)
// and the zigzag's depth (breathe, uneven), width (stretch) and place (slide) wander, with slow 2-D
// noise. With all of those at 0 it is Blends step for step, so it plays through fxBlends (after drawing
// the one more random number fx.js draws when it starts).
//
// With any of them on, the state block (xs_) holds WbSt, then a class for each of the table's 256
// colors (cls: the first entry with the same color, for fx.js's same(), which compares the table's
// float colors: the table here is bytes, and neighbors in a blend often round to the same bytes),
// then per light: its color index now and before (ci, pi), when it last changed (ct), and with the
// zigzags moving its smoothed place (ix). configure() hands each table entry to wblendsEntry().
namespace {
struct WbSt {
    float tp, wt;   // s.tp (the slide, mod 256), s.wt (real time)
    int32_t sd;     // s.sd
    uint8_t b1;     // s.b1: the first frame with the wander on
};
inline bool wbWander(const float* o, const uint8_t* oi) {
    return o[oi[K_pace]] != 0.0f || o[oi[K_regions]] != 0.0f || o[oi[K_breathe]] != 0.0f || o[oi[K_stretch]] != 0.0f || o[oi[K_slide]] != 0.0f || o[oi[K_uneven]] != 0.0f;
}
const size_t WB_CLS = 256;
} // namespace

size_t Engine::wblendsBytes() const {
    if (!wbWander(o_, oi_)) return 0;
    const bool moving = ON(stretch) || ON(slide);
    size_t perLight = (size_t)n_ * (moving ? 4u : 0u) + align4((size_t)n_ * 2) + (size_t)n_ * 4;
    if (perLight < 1024) perLight = 1024; // configure's scratch for the table's classes (wblendsEntry)
    return align4(sizeof(WbSt)) + WB_CLS + perLight;
}

// Table entry i (0..255) in screen values, from configure(). The colors are compared to 1/64 of a screen
// value (fx.js compares them as floats: this ignores float rounding between the two ports), by a hash
// kept in the per-light area until the last entry.
void Engine::wblendsEntry(uint32_t i, float r, float g, float b) {
    if (!xs_ || !wbWander(o_, oi_) || i >= 256) return;
    uint8_t* cls = xs_ + align4(sizeof(WbSt));
    uint32_t* hs = (uint32_t*)(cls + WB_CLS);
    auto q = [](float x) { const int32_t k = iround(F(x) * 64.0f); return k < 0 ? 0 : k; };
    hs[i] = hash32(q(r) * 16411 + q(g), hash32(q(b), 0x51ed27u));
    if (i < 255) return;
    for (uint32_t a = 0; a < 256; a++) {
        uint32_t k = 0;
        while (hs[k] != hs[a]) k++;
        cls[a] = (uint8_t)k;
    }
    memset(hs, 0, 1024);
}

void Engine::fxWblends(float tf, float dtf, Color* v) {
    const bool wander = wbWander(o_, oi_);
    if (!wInit_) {
        // as blends, and then s.sd
        const F sh = ON(start) ? fmodF(O(start) * 256.0f - 8.0f, F(256.0f)) : F(rnd()) * 256.0f;
        const int32_t si = ifloor(sh);
        wShI_ = (uint8_t)si; wShF_ = raw(sh - F(si));
        const int32_t sd = (int32_t)rndIdx(997);
        w0_ = true; wInit_ = true;
        if (wander) { WbSt& s0 = *(WbSt*)xs_; s0.sd = sd; s0.tp = 0.0f; s0.wt = 0.0f; s0.b1 = 1; }
    }
    if (!wander) { fxBlends(tf, dtf, v); return; }

    const int n = n_;
    WbSt& st = *(WbSt*)xs_;
    const uint8_t* cls = xs_ + align4(sizeof(WbSt));
    const bool moving = ON(stretch) || ON(slide);
    uint8_t* p8 = (uint8_t*)(cls + WB_CLS);
    float* ixA = moving ? (float*)p8 : 0;             // s.ix
    uint8_t* ciA = p8 + (moving ? (size_t)n * 4 : 0); // s.ci, then s.pi
    uint8_t* piA = ciA + n;
    float* ctA = (float*)(ciA + align4((size_t)n * 2)); // s.ct
    const F t = tf, dt = dtf, spd = F(spd_);
    const int32_t sd = st.sd;
    const F W = O(rwidth), dep = O(ripple), invW = 1.0f / W;
    const F pace = O(pace), regions = O(regions), breathe = O(breathe), stretch = O(stretch), slide = O(slide), uneven = O(uneven);

    // s.bsh, as blends keeps it (whole and fraction), at a pace that wanders
    F inc = 23.4375f * dt;
    if (pace != 0.0f) { WnFbm pn; pn.init(F(1.3f), 711 + sd, 2); inc = inc * (1.0f + 2.6f * pace * pn.sn(t * 0.12f)); }
    {
        F sf = F(wShF_) + inc;
        const int32_t carry = ifloor(sf);
        sf = sf - F(carry);
        if (sf >= 1.0f) sf = F(0.0f);
        wShF_ = raw(sf);
        wShI_ = (uint8_t)imod((int32_t)wShI_ + carry, 256);
    }
    const F bsh = F((int32_t)wShI_) + F(wShF_);
    F k = w0_ ? F(1.0f) : 1.0f - fpow(lagLeft(O(soft)), dt / spd / 0.06f);
    w0_ = false;
    if (k < 0.0f) k = F(0.0f);
    const bool snap = !(k < 1.0f);
    uint32_t kq = 0;
    if (!snap) { STRAND_CONV(); kq = (uint32_t)raw(k * 4294967296.0f); }
    F pq = 0.0f;
    if (ON(rmove)) { VNoise nz; nz.init(621); pq = F(ifloor(O(rmove) * W * 6.0f * (nz.at(t * 0.04f) - 0.5f) * 256.0f)) + 4.0f * W * 256.0f; }
    if (slide != 0.0f) {
        WnFbm sn; sn.init(F(7.7f), 751 + sd, 2);
        st.tp = raw(fmodF(F(st.tp) + dt * 256.0f * invW * 6.0f * slide * sn.sn(t * 0.05f), F(256.0f)));
    }
    st.wt = raw(F(st.wt) + dt / spd);
    const F wt = st.wt, kz = 1.0f - fexp(-dt / spd / 0.2f);
    const bool b1 = st.b1 != 0;
    WnPsn nStretch, nSlide, nBreathe, nRegions; // sn() gives the noise times what fx.js multiplies it by
    WnRow nUneven;
    if (stretch != 0.0f) nStretch.init(t * 0.05f, 741 + sd, F(1.0f) / 55.0f, -1.6f * stretch);
    if (slide != 0.0f) nSlide.init(t * 0.04f, 752 + sd, F(1.0f) / 70.0f, 256.0f * 0.6f * slide);
    if (breathe != 0.0f) nBreathe.init(t * 0.06f, 731 + sd, F(0.02f), F(1.3f), F(0.6f));
    if (regions != 0.0f) nRegions.init(t * 0.1f, 721 + sd, F(1.0f) / 45.0f, 220.0f * regions);
    if (uneven != 0.0f) nUneven.init(t * 0.09f, 761 + sd);
    const F pqW = fmodF(pq * invW, F(256.0f)), tp = st.tp, aW = 256.0f * invW;
    const F hB0 = dep * (1.0f - breathe), hB1 = dep * breathe; // breathe: h = dep * (1 + breathe * (c - 1))
    F a = 0.0f; // the stretched zigzags' running place, mod 256
    F b3 = bsh; // bsh + 3 * i, mod 256
    // a whole number >= 0: floor is the conversion's truncation
    auto trunc = [](F x) -> int32_t { STRAND_CONV(); return (int32_t)raw(x); };
    F uh = 1.0f; int32_t uNext = 0; // uneven: its factor for the zigzag of light i, worked out once a zigzag (from light uNext - 1 on)
    const bool oStr = stretch != 0.0f, oSli = slide != 0.0f, oBre = breathe != 0.0f, oUnv = uneven != 0.0f, oReg = regions != 0.0f, dep1 = dep == 1.0f;
    for (int i = 0; i < n; i++) {
        // where light i sits on the zigzags, in 1/256 of a zigzag
        F P; int32_t p0;
        if (oStr) {
            a = a + aW * fexp2(nStretch.sn()); // fx.js 256 / (W * 2^(1.6 * stretch * sn))
            while (a >= 256.0f) a = a - 256.0f;
            P = a + pqW;
        } else {
            const F x = F((i + 1) * 256) + pq, Pr = x * invW; // fx.js x / W (x >= 0)
            if (!moving) {
                // only its whole part counts: exactly floor(x / W), mod 256
                p0 = trunc(Pr);
                if (F(p0 + 1) * W <= x) p0++; else if (F(p0) * W > x) p0--;
                p0 &= 255;
            }
            P = Pr - 256.0f * F(trunc(Pr * 0.00390625f));
        }
        if (oSli) P = P + tp + nSlide.sn();
        F h = dep;
        if (oBre) h = hB0 + hB1 * clampF(nBreathe.sn(), F(0.08f), F(1.4f));
        if (oUnv) {
            if (i + 1 >= uNext) {
                const int32_t g = ifloor(F(i + 1) * invW);
                uNext = -ifloor(-(F(g + 1) * W)); uh = 1.0f + uneven * (0.15f + 1.3f * nUneven.at(F(g) * 1.37f) - 1.0f); // pfbm with 1 octave is pn2
            }
            h = h * uh;
        }
        if (moving) { P = wrap256(P); p0 = trunc(P); if (p0 > 255) p0 = 255; }
        const F z0 = F((int32_t)quadwave8((uint32_t)p0));
        const F zig = moving ? z0 + (F((int32_t)quadwave8((uint32_t)(p0 + 1 == 256 ? 0 : p0 + 1))) - z0) * (P - F(p0)) : z0;
        const F q = !(oBre || oUnv) || h == dep ? (dep1 ? zig : moving ? dep * zig : F(trunc(dep * zig + 0.5f))) : h * zig;
        const F off = oReg ? nRegions.sn() : F(0.0f);
        F at = wrap256(b3 + q + off);
        b3 = b3 + 3.0f; if (b3 >= 256.0f) b3 = b3 - 256.0f;
        // with the zigzags moving, a light follows its place over ~0.2 s (so a grazed edge isn't crossed and back)
        if (moving) {
            const F ixo = ixA[i];
            F d = at - ixo; // both in 0..256: the nearer way round, -128..128
            if (d >= 128.0f) d = d - 256.0f; else if (d < -128.0f) d = d + 256.0f;
            if (!b1) { at = ixo + d * kz; if (at >= 256.0f) at = at - 256.0f; else if (at < 0.0f) at = at + 256.0f; }
            ixA[i] = raw(at);
        }
        int32_t ix = trunc(at);
        if (ix > 255) ix = 255;
        // a light that has just changed color can't go straight back to the color it left for 0.15 s
        if (b1) { ciA[i] = piA[i] = (uint8_t)ix; ctA[i] = -1.0f; }
        else if (cls[ix] == cls[ciA[i]]) ciA[i] = (uint8_t)ix;
        else if (cls[ix] == cls[piA[i]] && wt - F(ctA[i]) < 0.15f) ix = ciA[i];
        else { piA[i] = ciA[i]; ciA[i] = (uint8_t)ix; ctA[i] = raw(wt); }
        // ease toward the table's color, in screen values * 256 (as blends)
        const uint8_t* tg = img_ + (uint32_t)ix * 3;
        const uint32_t hh = hash32(i, (int32_t)(frame_ ^ 0x3c6ef372u));
        const uint32_t dith[3] = { hh, (hh << 11) | (hh >> 21), (hh << 22) | (hh >> 10) };
        float* out = &v[i].r;
        for (int c = 0; c < 3; c++) {
            const int32_t cq = (int32_t)tg[c] << 8;
            uint16_t& w = bl_[i * 3 + c];
            int32_t nw = cq;
            if (!snap) nw = (int32_t)w + (int32_t)(((int64_t)(cq - (int32_t)w) * kq + dith[c]) >> 32);
            w = (uint16_t)nw;
            out[c] = raw(gammaLin16((uint32_t)nw));
        }
    }
    st.b1 = 0;
}
