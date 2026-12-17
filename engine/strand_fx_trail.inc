// ---------------------------------------------------------------- trail
// Each comet's own pass (fx.js s.cm[h]): where it is, how long this pass is (the strand plus 20, plus
// its random wait) and its color. Kept in xs_, 12 bytes a comet.
// A comet's place is kept as two floats (hi + lo, about 48 bits), so it moves as fx.js's double does:
// a float alone drifts by ~1e-5 of a light over a few hundred frames, enough to land the head on the
// other light now and then. Per comet per frame only, so the extra adds cost nothing that shows.
namespace {
struct Comet { float x, xl, len; uint8_t ci; };
struct TrailState { uint32_t init; Comet cm[1]; };
// s + e = a + b exactly (Knuth)
inline void twoSum(F a, F b, F& s, F& e) { s = a + b; const F bb = s - a, av = s - bb; const F ea = a - av, eb = b - bb; e = ea + eb; }
// h + l = a, each half the bits (Dekker), so products of halves are exact
inline void splitF2(F a, F& h, F& l) { const F c = a * 4097.0f; const F d = c - a; h = c - d; l = a - h; }
// p + e = a * b exactly (written a step at a time, so nothing is fused into a multiply-add)
inline void twoProd(F a, F b, F& p, F& e) {
    p = a * b;
    F ah, al, bh, bl; splitF2(a, ah, al); splitF2(b, bh, bl);
    const F hh = ah * bh, hl = ah * bl, lh = al * bh, ll = al * bl;
    F r = hh - p; r = r + hl; r = r + lh; e = r + ll;
}
// (hi, lo) += (a, b)
inline void addFF(F& hi, F& lo, F a, F b) { F s, e; twoSum(hi, a, s, e); e = e + (lo + b); hi = s + e; lo = e - (hi - s); }
}
void Engine::fxTrail(float tf, float dtf, Color* v) {
    const int n = n_;
    const F t = tf, dt = dtf, sp = O(speed), rate = 2.3f / O(tail), sparkle = O(sparkle);
    const int32_t heads = iround(O(heads)), hs = iround(O(headSize));
    const F skip = sparkle * 0.33f, k0 = 1.0f - sparkle * 0.5f, dtRate = -dt * rate;
    uint16_t* b = tb_;
    for (int i = 0; i < n; i++) {
        if (F(rnd()) < skip) continue;
        const F e = dtRate * (k0 + sparkle * F(rnd()));
        F k = fexp(e);
        STRAND_CONV();
        const uint32_t K = (uint32_t)raw(k * 65536.0f);
        uint32_t h = hash32(i, (int32_t)frame_); // dither, so slow fades still reach zero
        uint16_t* q = b + i * 3;
        q[0] = (uint16_t)((q[0] * K + (h & 0xFFFF)) >> 16);
        q[1] = (uint16_t)((q[1] * K + (h >> 16)) >> 16);
        q[2] = (uint16_t)((q[2] * K + ((h >> 8) & 0xFFFF)) >> 16);
    }
    // Each comet runs the strand plus 20 lights (for its tail to clear), then starts again; Random
    // spacing adds a random wait before each new pass (fx.js s.cm[h]: x, len, ci; its lap is unused)
    const int32_t period = n + 20;
    const F periodF = F(period);
    const uint8_t dir = SEL(dir);
    const bool bounce = ON(bounce), whiteHead = ON(whiteHead);
    const F headSpread = O(headSpread), peakVar = O(peakVar), spreadP = headSpread * periodF;
    const bool speedVar = ON(speedVar), pv = ON(peakVar), keep = ON(keep), sizeVar = ON(sizeVar);
    const F svL2 = speedVar ? varyL2(O(speedVar)) : F(0.0f), headSize = O(headSize), szVar = O(sizeVar);
    const F perHead = periodF / F(heads);
    TrailState* ts = (TrailState*)xs_;
    if (!ts->init) {
        // first frame: each comet where it would be at t, a random color each (as fx.js's first frame)
        ts->init = 1;
        for (int32_t h = 0; h < heads; h++) {
            Comet& cm = ts->cm[h];
            // mod(t * sp + h * period / heads + hash(h, 11) * headSpread * period, period), near double
            F hi, lo, a, e;
            twoProd(t, sp, hi, lo);
            addFF(hi, lo, F(h) * perHead, F(0.0f));
            const uint32_t hh = hash32(h, 11);
            twoProd(F((int32_t)(hh >> 8)) * 5.96046448e-8f, spreadP, a, e); addFF(hi, lo, a, e);         // hash's top 24 bits
            twoProd(F((int32_t)(hh & 255u)) * 2.32830644e-10f, spreadP, a, e); addFF(hi, lo, a, e);       // and its last 8
            const F k = F(ifloor(hi / periodF));
            if (k != 0.0f) { twoProd(k, periodF, a, e); addFF(hi, lo, -a, -e); }
            if (hi < 0.0f) addFF(hi, lo, periodF, F(0.0f));
            if (hi >= periodF) addFF(hi, lo, -periodF, F(0.0f));
            cm.x = raw(hi); cm.xl = raw(lo);
            cm.len = raw(periodF);
            cm.ci = rndPick();
        }
    }
    for (int32_t h = 0; h < heads; h++) {
        const F offs = F(h) * perHead + hashF(h, 11) * spreadP;
        // Speed variety and Brightness variety, per comet
        const F sph = speedVar ? sp * vary(hashF(h, 13), svL2) : sp;
        const F put = pv ? (1.0f - peakVar * hashF(h, 505)) * 32768.0f : F(32768.0f);
        Comet& cm = ts->cm[h];
        F cx = F(cm.x), cl = F(cm.xl), len = F(cm.len);
        { F a, e; twoProd(dt, sph, a, e); addFF(cx, cl, a, e); }
        while (cx >= len) {
            addFF(cx, cl, -len, F(0.0f));
            len = periodF * (1.0f + 2.0f * headSpread * F(rnd()));
            if (!keep) cm.ci = rndPick();
        }
        cm.x = raw(cx); cm.xl = raw(cl); cm.len = raw(len);
        F x = cx;
        if (x >= periodF && !bounce) continue; // waiting before its next pass
        const bool back = dir == OPT_rev || (dir == OPT_both && (h & 1));
        if (bounce) { F span = F(n - 1), q = fmodF(t * sph + offs * 2.0f, span * 2.0f); x = q < span ? q : span * 2.0f - q; }
        if (back) x = F(n - 1) - x;
        const Color& c = C_[cm.ci];
        const int32_t i = ifloor(x);
        // Head size variety: per comet, from hash(h, 506)
        const int32_t hz = sizeVar ? sizeOf(headSize, szVar, hashF(h, 506)) : hs;
        for (int32_t j = hz - 1; j >= 0; j--) {
            int32_t at = back ? i + j : i - j;
            if (at < 0 || at >= n) continue;
            const Color& cc = j == 0 && whiteHead ? WHITE : c;
            const float ch[3] = { cc.r, cc.g, cc.b };
            for (int q = 0; q < 3; q++) {
                F s = clampF(F(ch[q]) * put + 0.5f, F(0.0f), F(65535.0f));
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
size_t Engine::trailBytes() const {
    const int32_t heads = iround(O(heads));
    return sizeof(TrailState) + (size_t)(heads > 1 ? heads - 1 : 0) * sizeof(Comet);
}
