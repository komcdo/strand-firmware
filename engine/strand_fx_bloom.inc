// ---------------------------------------------------------------- bloom (fx.js bloom)
// Patches of color fly like murmuration's flocks; a burst is a new patch that grows out of one light,
// the oldest shrink away when there are too many. Each light shows the patches covering it, newest on
// top (or mixed), and a light no patch covers eases toward the nearest patch's color (GAP_EASE).
//
// Port notes:
//  * The patch list is a fixed array in xs_. fx.js keeps a shrinking patch until its width is below -n
//    (it can still be the nearest edge for an uncovered light), (W + n) / W * Shrink seconds: half a
//    minute at the defaults, hours at the extremes, so its list has no limit. Here it holds count live
//    patches (there are never more: a burst past count retires the oldest) and room for the shrinking
//    ones: twice what the bursts and lifetimes make on average, plus 12, the whole list at most
//    max(count + 16, 128) patches (96 bytes each). Measured in fx.js over 10 minutes: defaults peak at
//    31 patches (room for 41), the approved looks at 27 and 24 (31 and 32), rate 60 at 63 (90). A burst that finds the list
//    full drops the shrinking patch that has shrunk the most; that one can still tint a gap a little,
//    and it no longer takes its random numbers in the steering, so from then on the look plays its own
//    way rather than fx.js's (as it would with any other random sequence).
//  * Speed: each frame every patch gets the lights its color can reach as a whole-number range, so a
//    light visits only the patches that cover it. The scores (which patch's edge is nearest) are worked
//    out only for lights not mostly covered, the only ones that use them, and with crisp edges only on
//    the first frame (after it, nothing reads them). They are worked out in the order of each patch's
//    best score (at its middle), stopping at the first that can't come within ln(1e-4) of the best so
//    far: its weight, exp(score - best), would be under fx.js's 1e-4 cutoff, and so would every later
//    one's (crisp: the first that can't beat the best). Summed in that order instead of fx.js's.
//  * The gap weights, exp(score - best), are kept as exp(score - ref), ref a best score from a light
//    before (within 30 of this one's, so they stay in float range; the sum divides it out). A patch
//    weighed at the light before, on the same side of its middle (and, wrapped, of the strand's far
//    point from it) has a score exactly ie lower or higher, so its weight is the last one times
//    exp(-ie) or exp(ie), with no exp() but where its run of lights starts. Off from fx.js by a few
//    float roundings a step (the bloom/* cases stay within 1e-4 of it on linear light, bloom/mix aside).
//  * Each patch's color (fx.js colOf) is worked out once a frame.
//  * fx.js's f.boost is undefined for a patch until its first update, so a burst on the very first
//    frame sees none of the starting patches (shown() compares with NaN): -1e30 stands in for it.
//  * The rest of the per-light state: the gap color (3 floats), the color it holds (a byte), and the
//    smallest-patch scratch (key, keep) and memory (ate). fx.js's s.gok is per light but every light is
//    set on the first frame, so it is one flag.
namespace {
struct BloomPatch {
    float p, W, w, age, u, sv, ev, pk, boost, hid; // fx.js f.p, f.W, f.w, f.age, f.u, f.sv, f.ev, f.pk, f.boost, f.hid
    float sc, R, ie, ies, a;                       // this frame: score (f.dd), w + boost, 1 / edge, 1 / soft edge, best score (at its middle)
    float c[3];                                    // this frame: its color (fx.js colOf)
    float E, qn, qp;                               // this frame: its gap weight at light ei (see above), exp(-ie) and exp(ie) (0: not yet)
    int16_t lo, hi;                                // this frame: lights its color can reach (unwrapped, a little wide)
    int16_t ei;
    uint8_t k, flags;                              // palette color; BP_DIE, BP_SEEN
    uint16_t ord;                                  // this frame: P[ord] of the list sorted by best score, highest first (a list in this field of every patch)
};
const uint8_t BP_DIE = 1, BP_SEEN = 2;
const float BLOOM_D = 0.833333333f; // fx.js d = step / .06 (the steering's 1/20 s step)
// a float as an int that orders the same way (for sorting without float compares)
inline int32_t bloomKey(F x) { const uint32_t u = bitsOf(x); return (int32_t)u < 0 ? (int32_t)(0x80000000u - u) : (int32_t)u; }
struct BloomState { float acc; uint16_t nP, capP; uint8_t nk, init, gok, pad; };
inline int32_t bloomCount(F count) { const int32_t c = count != 0.0f ? iround(count) : 12; return c < 2 ? 2 : c; } // fx.js Math.max(2, Math.round(o.count || 12))
// fx.js size: Patch size, or Auto (How many patches along the strand, never smaller than Smallest patch)
inline F bloomSize(F size, F minRun, int n, int32_t cap) { return size > 0.0f ? size : fmaxF(F(1.0f), fmaxF(minRun > 1.0f ? minRun + 1.0f : F(0.0f), F(n) / F(cap) * 1.2f)); }
// the patch list's length (see above): births a second (bursts, and with a life, the patches it ends)
// times how long a shrinking patch of the average width lasts, twice over, plus 12
#define BO(k) F(o[oi[K_##k]])
uint16_t bloomCap(const float* o, const uint8_t* oi, int n) {
    const int32_t cap = bloomCount(BO(count));
    const F minRun = BO(minRun), life = BO(life);
    const F wMin = fmaxF(F(0.5f), minRun > 1.0f ? minRun / 2.0f : F(0.0f));
    const F Wm = fmaxF(wMin, bloomSize(BO(size), minRun, n, cap) / 2.0f * (1.0f - BO(sizeVar) * 0.5f));
    const F births = BO(rate) / 60.0f + (life > 0.0f ? F(cap) / (BO(grow) + life) : F(0.0f));
    const F extra = fminF(F(2.0f) * births * (1.0f + F(n) / Wm) * BO(shrink) + 12.0f, F(4096.0f));
    const int32_t most = cap + 16 > 128 ? cap + 16 : 128, want = cap + iround(extra);
    return (uint16_t)(want < most ? want : most);
}
#undef BO
}

size_t Engine::bloomBytes() const {
    const size_t N = n_;
    return align4(sizeof(BloomState)) + (size_t)bloomCap(o_, oi_, n_) * sizeof(BloomPatch) + N * 12 + N * 4 + align4(N * 3);
}

void Engine::fxBloom(float tf, float dtf, Color* v) {
    const int n = n_, L = nC_;
    const F t = tf, dt = dtf, nF = F(n);
    BloomState& S = *(BloomState*)xs_;
    BloomPatch* P = (BloomPatch*)(xs_ + align4(sizeof(BloomState)));
    const int32_t cap = bloomCount(O(count));
    const uint16_t capP = bloomCap(o_, oi_, n);
    float* gm = (float*)(P + capP);
    int32_t* key = (int32_t*)(gm + (size_t)n * 3);
    int8_t* gk = (int8_t*)(key + n);
    uint8_t* kp = (uint8_t*)(gk + n);
    uint8_t* ate = kp + n;

    const F minRun = O(minRun), sizeVar = O(sizeVar), speedVar = O(speedVar), edgeVar = O(edgeVar), peakVar = O(peakVar);
    const F grow = O(grow), hold = O(hold);
    const bool mr = minRun > 1.0f, wrap = SEL(ends) == OPT_wrap;
    const F size = bloomSize(O(size), minRun, n, cap);
    const F wMin = fmaxF(F(0.5f), mr ? minRun / 2.0f : F(0.0f));
    // fx.js mk(p, k, full): five random numbers, in this order
    auto mk = [&](F p, uint8_t k, bool full) -> BloomPatch {
        BloomPatch f;
        memset(&f, 0, sizeof f);
        const F W = fmaxF(wMin, size / 2.0f * (1.0f - sizeVar * F(rnd())));
        f.p = raw(p); f.k = k; f.W = raw(W); f.w = full ? raw(W) : 0.0f; f.age = full ? raw(grow + hold) : 0.0f;
        f.u = raw((F(rnd()) - 0.5f) * 0.6f);
        f.sv = raw(1.0f - speedVar * F(rnd()));
        f.ev = raw(1.0f - edgeVar * 0.85f * F(rnd()));
        f.pk = raw(1.0f - peakVar * F(rnd()));
        f.boost = -1e30f; // undefined until its first update (see above)
        return f;
    };
    if (!S.init) {
        S.init = 1; S.acc = 0.0f; S.nP = 0; S.nk = 0; S.gok = 0; S.capP = capP;
        for (int i = 0; i < n; i++) gk[i] = -1;
        const uint32_t k0 = rndIdx((uint32_t)L);
        const int32_t m0 = iround(F(cap) * 0.8f), m = m0 > 2 ? m0 : 2;
        for (int32_t j = 0; j < m; j++) P[S.nP++] = mk((F(j) + 0.5f) / F(m) * nF, (uint8_t)((k0 + (uint32_t)j) % (uint32_t)L), true);
    }
    uint16_t nP = S.nP;

    // steering, in fixed 1/20 s steps
    {
        const F STEP = WALK_STEP, wander = O(wander), together = O(together), turnP = STEP * O(turn) / 60.0f;
        const bool tog = together != 0.0f;
        F acc = fminF(F(S.acc) + dt, F(0.5f));
        while (acc >= STEP) {
            acc -= STEP;
            F mu = 0.0f;
            if (tog && nP) { F sum = 0.0f; for (int j = 0; j < nP; j++) sum = sum + F(P[j].u); mu = sum / F(nP); }
            int turned = 0;
            for (int j = 0; j < nP; j++) {
                BloomPatch& f = P[j];
                F u = clampF(F(f.u) + (F(rnd()) - 0.5f) * 0.1f * wander * F(BLOOM_D), F(-0.7f), F(0.7f));
                if (tog) u = u + (mu - u) * fminF(F(1.0f), together * 0.15f * F(BLOOM_D));
                if (F(rnd()) < turnP) { u = -u; turned = u > 0.0f ? 1 : u < 0.0f ? -1 : 0; }
                f.u = raw(u);
            }
            // when one turns, each still heading the other way follows it, more often the more they fly together
            if (turned && tog) for (int j = 0; j < nP; j++) {
                BloomPatch& f = P[j];
                const int sg = f.u > 0.0f ? 1 : f.u < 0.0f ? -1 : 0;
                if (sg == -turned && F(rnd()) < together * 0.5f) f.u = -f.u;
            }
        }
        S.acc = raw(acc);
    }

    // bursts: Bursts a minute, plus half a burst a second for each patch short of How many patches
    {
        int32_t live = 0;
        for (int j = 0; j < nP; j++) if (!(P[j].flags & BP_DIE)) live++;
        const int32_t shortN = cap - live > 0 ? cap - live : 0;
        if (F(rnd()) < 1.0f - fexp(-dt * (O(rate) / 60.0f + F(shortN) * 0.5f))) {
            const F p = clampF(nF / 2.0f + (F(rnd()) - 0.5f) * nF * O(place), F(0.0f), nF - 1.0f);
            BloomPatch nf = mk(p, 0, false);
            int32_t k;
            const uint8_t pick = SEL(pick);
            if (pick == OPT_next) { S.nk = (uint8_t)((S.nk + 1) % L); k = S.nk; }
            else {
                k = rndPick();
                if (pick == OPT_diff && L > 1) {
                    // not the color showing where it bursts, nor (3+ colors) the colors where its edges will reach
                    auto shown = [&](F x) -> int32_t {
                        for (int j = nP - 1; j >= 0; j--) {
                            const BloomPatch& f = P[j];
                            if (f.flags & BP_DIE) continue;
                            F dd = fabsF(x - F(f.p));
                            if (wrap) dd = fminF(dd, nF - dd);
                            if (dd <= F(f.w) + F(f.boost)) return f.k;
                        }
                        return -1;
                    };
                    const int32_t here = shown(p);
                    int32_t s0 = -1, s1 = -1;
                    if (L > 2) { s0 = shown(clampF(p - F(nf.W), F(0.0f), nF - 1.0f)); s1 = shown(clampF(p + F(nf.W), F(0.0f), nF - 1.0f)); }
                    for (int tries = 0; tries < 8 && (k == here || k == s0 || k == s1); tries++) k = rndPick();
                    if (k == here) k = (k + 1) % L;
                }
            }
            nf.k = (uint8_t)k;
            if (nP >= S.capP) {
                // full: drop the shrinking patch that has shrunk the most (see above)
                int drop = -1;
                for (int j = 0; j < nP; j++) if ((P[j].flags & BP_DIE) && (drop < 0 || P[j].w < P[drop].w)) drop = j;
                if (drop < 0) drop = 0; // can't happen: there are never more than count live patches
                memmove(P + drop, P + drop + 1, sizeof(BloomPatch) * (size_t)(nP - 1 - drop));
                nP--;
            }
            P[nP++] = nf;
            // too many: the oldest (the last of equals, as fx.js's reduce) shrinks away
            int32_t lv = 0, old = -1;
            for (int j = 0; j < nP; j++) {
                if (P[j].flags & BP_DIE) continue;
                lv++;
                if (old < 0 || !(P[old].age > P[j].age)) old = j;
            }
            if (lv > cap && old >= 0) P[old].flags |= BP_DIE;
        }
    }

    // age, move, grow and shrink
    {
        const F sp = nF / 40.0f / 0.06f * 0.5f * O(flow), life = O(life), shrink = O(shrink), push = O(push);
        const F hold5 = fmaxF(F(0.05f), hold), n1 = nF - 1.0f;
        const uint8_t gs = SEL(growShape);
        const bool lives = life > 0.0f;
        for (int j = 0; j < nP; j++) {
            BloomPatch& f = P[j];
            const F age = F(f.age) + dt; f.age = raw(age);
            bool die = (f.flags & BP_DIE) != 0;
            if (lives && age > grow + life && !die) { die = true; f.w = raw(fminF(F(f.w), F(f.W))); }
            if (!die && f.hid > 1.0f && age > grow) die = true; // hidden under newer patches for a second: make room
            if (die) f.flags |= BP_DIE;
            F p = F(f.p) + F(f.u) * F(f.sv) * sp * dt;
            if (wrap) p = fmodF(p, nF);
            else if (p < 0.0f) { p = -p; f.u = raw(fabsF(F(f.u))); }
            else if (p > n1) { p = 2.0f * n1 - p; f.u = raw(-fabsF(F(f.u))); }
            f.p = raw(p);
            const F g = fminF(F(1.0f), age / grow), e = ease(g, gs), W = F(f.W);
            f.w = raw(die ? F(f.w) - W * dt / shrink : W * e);
            f.boost = die ? 0.0f : raw(push * W * e * fmaxF(F(0.0f), 1.0f - fmaxF(F(0.0f), age - grow) / hold5));
        }
        // gone once it can't win any light
        uint16_t m = 0;
        for (int j = 0; j < nP; j++) if (!(P[j].flags & BP_DIE) || P[j].w > -nF) { if (m != j) P[m] = P[j]; m++; }
        nP = m; S.nP = nP;
    }

    // a patch's color (fx.js colOf), with the flash of a growing patch
    const F flash = O(flash);
    auto colOf = [&](const BloomPatch& f) -> V3 {
        const V3 c = ld(C_[f.k]);
        const F age = F(f.age);
        if (!(flash != 0.0f && age < grow)) return scale3(c, F(f.pk)); // fx.js's sum with fl = 0, exactly
        const F fl = flash * (1.0f - fminF(F(1.0f), age / grow)), kk = F(f.pk) * (1.0f + fl * 0.5f), f7 = fl * 0.7f;
        return v3((c.r + (1.0f - c.r) * f7) * kk, (c.g + (1.0f - c.g) * f7) * kk, (c.b + (1.0f - c.b) * f7) * kk);
    };
    // each patch's reach and color this frame
    const F edge = O(edge);
    const bool crisp = !(edge > 0.0f), top = SEL(overlap) != OPT_mix;
    for (int j = 0; j < nP; j++) {
        BloomPatch& f = P[j];
        f.flags &= (uint8_t)~BP_SEEN;
        const V3 c = colOf(f);
        f.c[0] = raw(c.r); f.c[1] = raw(c.g); f.c[2] = raw(c.b);
        f.qn = 0.0f; f.ei = INT16_MIN;
        const F R = F(f.w) + F(f.boost), e = edge * F(f.ev);
        f.R = raw(R);
        f.ie = crisp ? 1.0f : raw(1.0f / e);
        const F es = fminF(e, 2.0f * fmaxF(R, F(0.0f)));
        f.ies = es > 0.0f ? raw(1.0f / es) : 0.0f;
        // m > 0 only where dd <= R (crisp) or dd < R + es / 2, and not for a shrinking patch at width 0 or below
        const bool can = (!(f.flags & BP_DIE) || f.w > 0.0f) && (crisp || es > 0.0f);
        const F rr = crisp ? R : R + es * 0.5f, pp = F(f.p);
        if (!can || rr < 0.0f) { f.lo = 1; f.hi = 0; continue; }
        const F a = fmaxF(F(-30000.0f), pp - rr), b = fminF(F(30000.0f), pp + rr);
        f.lo = (int16_t)(ifloor(a) - 1); f.hi = (int16_t)(ifloor(b) + 1);
    }
    // the score order (see above): every patch's best score, sorted highest first, as ints that order as the floats do
    const bool scores = !crisp || !S.gok;
    if (scores) {
        for (int j = 0; j < nP; j++) {
            BloomPatch& f = P[j];
            f.a = crisp ? f.R : raw(F(f.R) * F(f.ie));
            int k = j;
            const int32_t ka = bloomKey(F(f.a));
            while (k > 0 && bloomKey(F(P[P[k - 1].ord].a)) < ka) { P[k].ord = P[k - 1].ord; k--; }
            P[k].ord = (uint16_t)j;
        }
    }

    // draw
    const F ge = 1.0f - fexp(-dt / 0.8f), gap = O(gap), sparkle = O(sparkle); // GAP_EASE
    const bool gok = S.gok != 0;
    const F half = nF * 0.5f;
    F ref = 0.0f;    // the gap weights are kept as exp(score - ref) (see above)
    int refFrom = -1; // ... since this light
    for (int i = 0; i < n; i++) {
        const F fi = F(i);
        F pr = 0.0f, pg = 0.0f, pb = 0.0f, T = 1.0f, E = 1.0f, sm = 0.0f, dw = 0.0f;
        int dom = -1;
        for (int j = nP - 1; j >= 0; j--) {
            BloomPatch& f = P[j];
            if (!((i >= f.lo && i <= f.hi) || (wrap && ((i + n >= f.lo && i + n <= f.hi) || (i - n >= f.lo && i - n <= f.hi))))) continue;
            F dd = fabsF(fi - F(f.p));
            if (wrap) dd = fminF(dd, nF - dd);
            const F R = F(f.R);
            F m = crisp ? (dd <= R ? F(1.0f) : F(0.0f)) : clampF((R - dd) * F(f.ies) + 0.5f, F(0.0f), F(1.0f));
            if (f.flags & BP_DIE) m = m * clampF(F(f.w) / (F(f.W) * 0.6f), F(0.0f), F(1.0f)); // a shrinking patch fades as it goes
            if (!(m > 0.0f)) continue;
            const V3 c = v3(F(f.c[0]), F(f.c[1]), F(f.c[2]));
            if (top) {
                if (T <= 1e-3f) continue;
                if (E == 1.0f) E = 1.0f - m;
                const F tm = T * m;
                if (tm > 0.05f) f.flags |= BP_SEEN;
                if (tm > dw) { dw = tm; dom = j; }
                pr = pr + tm * c.r; pg = pg + tm * c.g; pb = pb + tm * c.b;
                T = T * (1.0f - m);
            } else {
                if (m > 0.05f) f.flags |= BP_SEEN;
                if (m > dw) { dw = m; dom = j; }
                pr = pr + m * c.r; pg = pg + m * c.g; pb = pb + m * c.b;
                sm = sm + m;
                if (1.0f - m < E) E = 1.0f - m;
            }
        }
        if (!top && sm > 0.0f) { const F cv = fminF(F(1.0f), sm), k = cv / sm; pr = pr * k; pg = pg * k; pb = pb * k; T = 1.0f - cv; }
        // the gap color: while the light is mostly covered, the color covering it
        float* g = gm + (size_t)i * 3;
        const F cv = 1.0f - T;
        int best = -1;
        if (cv > 0.5f && dom >= 0) { const F k = 1.0f / cv; g[0] = raw(pr * k); g[1] = raw(pg * k); g[2] = raw(pb * k); }
        else if (scores) {
            // uncovered: the patches' scores (how far inside its edge the light is, in edge widths); the best
            // is the newest of the highest, as fx.js's walk from the newest finds it
            F mx = 0.0f, lim = 0.0f;
            const F cut = crisp ? F(0.0f) : F(9.3f);
            int kEnd = 0;
            for (; kEnd < nP; kEnd++) {
                const int j = P[kEnd].ord;
                BloomPatch& f = P[j];
                if (best >= 0 && F(f.a) < lim) break; // nor any after it (see above)
                F dd = fabsF(fi - F(f.p));
                if (wrap) dd = fminF(dd, nF - dd);
                const F sc = crisp ? F(f.R) - dd : (F(f.R) - dd) * F(f.ie);
                f.sc = raw(sc);
                if (best < 0 || sc > mx || (sc == mx && j > best)) { mx = sc; best = j; lim = mx - cut; }
            }
            if (best >= 0 && (!gok || !crisp)) {
                // ease toward the nearest edge's patch, softly mixed with the next nearest
                F r = 0.0f, g2 = 0.0f, b = 0.0f, tw = 0.0f;
                if (crisp) { const BloomPatch& f = P[best]; r = F(f.c[0]); g2 = F(f.c[1]); b = F(f.c[2]); tw = 1.0f; }
                else {
                    if (refFrom < 0 || fabsF(mx - ref) > 30.0f) { ref = mx; refFrom = i; }
                    const bool chain = refFrom < i;
                    for (int k = kEnd - 1; k >= 0; k--) {
                        BloomPatch& f = P[P[k].ord];
                        if (F(f.sc) - mx < -9.2103404f) continue; // exp(score - best) < 1e-4: fx.js leaves it out
                        // a patch weighed at the last light too, on the same side of its middle (and of the
                        // strand's far point from it, wrapped): its score moved by -ie or +ie exactly
                        int dir = 0;
                        if (chain && f.ei == i - 1) {
                            const F u = fi - F(f.p), u1 = u - 1.0f;
                            if (!wrap) dir = u1 >= 0.0f ? 1 : u <= 0.0f ? -1 : 0;
                            else dir = u1 >= 0.0f ? (u <= half ? 1 : u1 >= half ? -1 : 0) : u <= 0.0f ? (u1 >= -half ? -1 : u <= -half ? 1 : 0) : 0;
                        }
                        F w;
                        if (dir) {
                            if (f.qn == 0.0f) { const F q = fexp(-F(f.ie)); f.qn = raw(q); f.qp = raw(1.0f / q); }
                            w = F(f.E) * F(dir > 0 ? f.qn : f.qp);
                        } else w = fexp(F(f.sc) - ref);
                        f.E = raw(w); f.ei = (int16_t)i;
                        r = r + F(f.c[0]) * w; g2 = g2 + F(f.c[1]) * w; b = b + F(f.c[2]) * w; tw = tw + w;
                    }
                }
                const F a = gok ? ge : F(1.0f), itw = 1.0f / tw;
                g[0] = raw(F(g[0]) + (r * itw - F(g[0])) * a);
                g[1] = raw(F(g[1]) + (g2 * itw - F(g[1])) * a);
                g[2] = raw(F(g[2]) + (b * itw - F(g[2])) * a);
            }
        }
        // the light's color for Smallest patch: the patch mostly covering it, else the one its gap color eases toward
        if (cv > 0.5f && dom >= 0) gk[i] = (int8_t)P[dom].k;
        else if (best >= 0 && (!crisp || gk[i] < 0)) gk[i] = (int8_t)P[best].k;
        key[i] = gk[i];
        kp[i] = cv > 0.5f && dom >= 0 && F(P[dom].age) < grow ? 1 : 0;
        if (T > 1e-3f) { pr = pr + T * F(g[0]); pg = pg + T * F(g[1]); pb = pb + T * F(g[2]); }
        F k = 1.0f;
        if (gap != 0.0f) k = k * (1.0f - gap * clampF(E * 2.0f, F(0.0f), F(1.0f)));
        if (sparkle != 0.0f) {
            // fx.js vnoise(t * 2.5 + hash(i, 641) * 97, 642)
            const F x = t * 2.5f + hashF(i, 641) * 97.0f;
            const int32_t x0 = ifloor(x);
            const F fr = x - F(x0), e = fr * fr * (3.0f - 2.0f * fr), a = hashF(x0, 642), vn = a + (hashF(x0 + 1, 642) - a) * e;
            k = k * (1.0f - sparkle * 0.8f * clampF(vn * 1.8f - 0.8f, F(0.0f), F(1.0f)));
        }
        v[i].r = raw(pr * k); v[i].g = raw(pg * k); v[i].b = raw(pb * k);
    }
    S.gok = 1;
    eatSpecks(&v[0].r, n, key, kp, iround(O(minRun)), ate);
    for (int j = 0; j < nP; j++) { BloomPatch& f = P[j]; f.hid = f.flags & BP_SEEN ? 0.0f : raw(F(f.hid) + dt); }
}
