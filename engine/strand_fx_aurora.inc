// ---------------------------------------------------------------- aurora
namespace {
// fx.js pn2(x, y, s) along a row: y is the same for every light, so its cell and easing are worked out
// once, and x moves slowly, so the four corner hashes (and the cell's line, A + B * u) are kept until x
// crosses into the next cell (two hashes carry over when it steps right). pn2's value, summed in another order.
struct PNRow {
    int32_t s, j, i; F w, hb, hd, A, B; bool have; // in the cell: A + B * u, u the eased way across it
    void init(F y, int32_t salt) { s = salt; j = ifloor(y); const F fy = y - F(j); w = fy * fy * (3.0f - 2.0f * fy); have = false; i = 0; hb = hd = A = B = 0.0f; }
    __attribute__((noinline)) F at(F x) {
        const int32_t ii = ifloor(x);
        if (!have || ii != i) {
            F ha, hc;
            if (have && ii == i + 1) { ha = hb; hc = hd; } else { ha = ph2(ii, j, s); hc = ph2(ii, j + 1, s); }
            hb = ph2(ii + 1, j, s); hd = ph2(ii + 1, j + 1, s);
            A = ha + (hc - ha) * w; B = (hb - ha) + (ha - hb - hc + hd) * w;
            i = ii; have = true;
        }
        const F fx = x - F(ii);
        return A + B * (fx * fx * (3.0f - 2.0f * fx));
    }
};
}
void Engine::fxAurora(float tf, Color* v) {
    const int n = n_, L = nC_;
    const F t = tf, drift = O(drift), ripple = O(ripple), contrast = O(contrast), wobble = O(wobble), crest = O(crest), blend = O(blend);
    const F inv = 1.0f / F(n) / O(scale);
    const bool square = crest == 2.0f, narrow = blend < 1.0f; // the designed crest; Color blending below 1
    const F bl = fmaxF(F(0.001f), blend);
    const F a2 = t * 0.03f * drift, a3 = t * 0.6f * ripple, a4 = t * 0.2f * ripple;
    // Wobble: 2-octave noise (fx.js pfbm(u * 1.6, t * .035 * drift, 617, 2)) bends the bands about
    const bool wob = wobble != 0.0f;
    const F kWob = wobble * 1.6f;
    PNRow w0, w1;
    if (wob) { const F y = t * 0.035f * drift; w0.init(y, 617); w1.init(y * F(PFBM_F[1]), 617 + 17); }
    // Wave randomness: value noise pushes the bands about (nb), shifts the brightness waves (ph) and dims patches
    const F chaos = O(chaos), n1 = t * 0.04f * drift, n2 = t * 0.1f * ripple, n3 = t * 0.07f * ripple;
    const bool rough = chaos != 0.0f;
    VNoise nz1, nz2, nz3;
    if (rough) { nz1.init(611); nz2.init(612); nz3.init(613); }
    // Drift randomness: the steady slide (a2) gives way to two layers of slow noise whose slopes swing
    // both ways (dr), plus a moving noise that makes some stretches run ahead of others (per light).
    // At 0 the slide is a2, as it was.
    const F dv = O(driftVar), td = t * drift, d3 = td * 0.03f;
    const bool roam = dv != 0.0f;
    F dr = a2;
    VNoise nz6;
    if (roam) {
        VNoise nz4, nz5;
        nz4.init(614); nz5.init(615); nz6.init(616);
        dr = (1.0f - dv) * d3 + dv * (1.5f * (nz4.at(td * 0.02f) - 0.5f) + 0.6f * (nz5.at(td * 0.05f) - 0.5f));
    }
    Bands bands; // fx.js bandPos: uneven weights widen and narrow the color bands
    if (cw_) bands.init(w_, L, F(cwT_));
    for (int i = 0; i < n; i++) {
        F u = F(i) * inv;
        F x = u * 1.2f + dr;
        if (wob) { const F xw = u * 1.6f; x = x + kWob * ((0.5f * w0.at(xw) + 0.25f * w1.at(xw * F(PFBM_F[1]))) * F(PFBM_INV[2]) - 0.5f); }
        if (roam) x = x + dv * 0.3f * (nz6.at(u * 3.0f + d3) - 0.5f);
        F ph = 0.0f, patch = 1.0f;
        if (rough) {
            x = x + chaos * 0.5f * (nz1.at(u * 4.0f + n1) - 0.5f);
            ph = chaos * 8.0f * (nz2.at(u * 6.0f + n2) - 0.5f);
            patch = 1.0f - chaos * 0.7f * nz3.at(u * 3.0f + n3);
        }
        const F f = x - F(ifloor(x));
        int32_t kk; F fr;
        if (cw_) bands.at(f, kk, fr);
        else { const F pos = f * F(L); kk = ifloor(pos); fr = pos - F(kk); }
        // Color blending below 1 narrows the blend between neighbors to the middle of the band
        if (narrow) fr = clampF((fr - 0.5f) / bl + 0.5f, F(0.0f), F(1.0f));
        V3 c = mix3(ld(C_[kk % L]), ld(C_[(kk + 1) % L]), fr);
        F s = rough ? (0.5f + 0.5f * fsin(u * 11.0f - a3 + 2.0f * fsin(u * 3.0f + a4) + ph)) * patch
                    : 0.5f + 0.5f * fsin(u * 11.0f - a3 + 2.0f * fsin(u * 3.0f + a4));
        add(v, n, i, c, 1.0f - contrast + contrast * (square ? s * s : fpowCold(s, crest)));
    }
}
