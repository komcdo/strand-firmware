// ---------------------------------------------------------------- eyes
void Engine::fxEyes(float tf, float dtf, Color* v) {
    const int n = n_;
    const F t = tf, dt = dtf, count = O(count);
    const int32_t sz = iround(O(size)), gap = iround(O(gap));
    const bool forever = o_[oi_[K_life]] >= INF;
    float* pk = ON(peakVar) ? (float*)(eyes_ + capEyes_) : 0; // each eye's peak (Brightness variety), allocated after the list
    // A new pair only goes where it keeps at least one pair's width of dark between it and every other
    // pair (fading ones too): a start x in 0..n - W with |x - e.x| >= 2W for every eye e, the r-th such
    // place for r = floor(Math.random() * how many there are). With no such place, none appears yet.
    const int32_t W = 2 * sz + gap;
    int32_t x = -1;
    if (nEyes_ < capEyes_ && F(rnd()) < dt * 1.2f * count) {
        const int32_t slots = n - W + 1 > 0 ? n - W + 1 : 0;
        // the places taken, one bit each (xs_, eyesBytes())
        uint32_t* taken = (uint32_t*)xs_;
        const int32_t words = (slots + 31) >> 5;
        for (int32_t k = 0; k < words; k++) taken[k] = 0;
        for (uint16_t j = 0; j < nEyes_; j++) {
            const int32_t ex = eyes_[j].x;
            int32_t lo = ex - 2 * W + 1, hi = ex + 2 * W; // [lo, hi)
            if (lo < 0) lo = 0;
            if (hi > slots) hi = slots;
            for (int32_t k = lo; k < hi; k++) taken[k >> 5] |= 1u << (k & 31);
        }
        int32_t m = 0;
        for (int32_t k = 0; k < words; k++) m += __builtin_popcount(k == words - 1 && (slots & 31) ? ~taken[k] & ((1u << (slots & 31)) - 1u) : ~taken[k]);
        if (m) {
            int32_t r = (int32_t)rndIdx((uint32_t)m);
            for (int32_t k = 0; k < slots; k++) if (!((taken[k >> 5] >> (k & 31)) & 1u) && r-- == 0) { x = k; break; }
        }
        if (!slots && !nEyes_) x = 0; // a strand shorter than one pair still gets one
    }
    if (x >= 0) {
        Eye e;
        e.x = (int16_t)x;
        e.life = forever ? INF : raw(O(life) * (0.6f + 0.8f * F(rnd())));
        e.t0 = tf;
        e.p = rnd();
        e.c = rndPick();
        if (pk) pk[nEyes_] = raw(1.0f - O(peakVar) * F(rnd()));
        e.z = (uint8_t)(ON(sizeVar) ? sizeOf(F(sz), O(sizeVar), F(rnd())) : sz); // Size variety: one more draw, only when it is on
        eyes_[nEyes_++] = e;
    }
    uint16_t m = 0;
    for (uint16_t j = 0; j < nEyes_; j++) if (t - F(eyes_[j].t0) < F(eyes_[j].life)) { if (pk) pk[m] = pk[j]; eyes_[m++] = eyes_[j]; }
    nEyes_ = m;
    const F per = O(blinkEvery), fadeIn = O(fadeIn), invFade = 1.0f / fadeIn, blinkLen = fminF(O(blinkLen), per / 3.0f);
    const F invOut = O(fadeOut) > 0.0f ? 1.0f / O(fadeOut) : invFade; // Fade-out time, 0 = the same as fading in
    const bool blinks = per < INF;
    for (uint16_t j = 0; j < nEyes_; j++) {
        const Eye& e = eyes_[j];
        const F a = t - F(e.t0);
        const bool blinking = blinks && a > fadeIn && fmodF(a + F(e.p) * per, per) < blinkLen;
        if (blinking) continue; // env 0 adds nothing
        F env = clampF(fminF(a * invFade, (F(e.life) - a) * invOut), F(0.0f), F(1.0f));
        if (pk) env = env * F(pk[j]);
        const V3 c = ld(C_[e.c]);
        const int32_t ez = e.z;
        for (int32_t q = 0; q < ez; q++) { add(v, n, e.x + q, c, env); add(v, n, e.x + ez + gap + q, c, env); }
    }
}
// the places a new pair could take, a bit each, worked out when one may appear (the eye list itself is
// allocated by configure)
size_t Engine::eyesBytes() const { return ((size_t)n_ + 31) / 32 * 4; }
