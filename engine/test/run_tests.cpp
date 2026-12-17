// Host tests for the strand engine. Plain C++, no framework.
//   golden      every case in build/golden.txt (made by golden.js from fx.js) frame by frame: looks
//               (each also played as a stack of one, which must match bit for bit) and layered stacks
//   stack       layers: which lights, compositing by hand, limits (layers, budget), what a layer costs,
//               and every allocation failing in turn (fewer layers, never a crash, no leak)
//   invariants  every effect and overlay at every setting's min, max, 0 and Forever (and every
//               option of every select): no NaN/inf, no negative light, nothing absurd, no crash
//   config      the setter API, driven the way a usermod walks the look's JSON
//   background  the background layer: old base looks bit for bit, room 0 touches nothing, no jumps
//   photo       your own pictures (Picture's pattern photo) from the test's files: missing, not whole,
//               the wrong size or unreadable plays dark (and is tried again), files are always closed
//   ram         sizeof(Engine), the heap each effect allocates at 157 and 300 lights, and what whole
//               stacks cost at 157 lights with the controller's (32-bit) object sizes
// Usage: run_tests [golden.txt] [-v] [-case NAME] [-only PREFIX,PREFIX...]
#define STRAND_SPEC_TABLES
#define STRAND_SPEC_NAMES
#include "../strand_engine.h"
#include "build/sizes32.h"
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <map>
#include <sstream>
#include <string>
#include <vector>

using namespace strand;
using namespace strand::spec;

static int g_fail = 0, g_checks = 0;
static bool g_verbose = false;
static const char* g_only = 0; // -case NAME: per-frame errors for one case
static const char* g_prefix = 0; // -only P1,P2: golden cases whose names start with one of these, and nothing else
static bool wanted(const std::string& name) {
    if (!g_prefix) return true;
    for (const char* p = g_prefix; *p;) {
        const char* e = strchr(p, ',');
        const size_t len = e ? (size_t)(e - p) : strlen(p);
        if (len && name.compare(0, len, p, len) == 0) return true;
        if (!e) break;
        p = e + 1;
    }
    return false;
}
#define CHECK(cond, ...) do { g_checks++; if (!(cond)) { g_fail++; printf("  FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

// ------------------------------------------------------------------ heap
// The engine under test allocates here (Makefile: -Dmalloc=strand_test_malloc -Dfree=strand_test_free).
static size_t g_live = 0, g_peak = 0;   // bytes the engine holds now, and the most it held
static long g_blocks = 0, g_calls = 0;
static long g_failAt = -1;              // the allocation (counted by g_calls) that fails; -1: none
static bool g_failOn = false;           // and every one after it: the heap is full
extern "C" void* strand_test_malloc(size_t n) {
    const long call = g_calls++;
    if (g_failAt >= 0 && (call == g_failAt || (g_failOn && call > g_failAt))) return 0;
    size_t* p = (size_t*)malloc(n + 16);
    if (!p) return 0;
    p[0] = n; g_live += n; g_blocks++;
    if (g_live > g_peak) g_peak = g_live;
    return p + 2;
}
extern "C" void strand_test_free(void* q) {
    if (!q) return;
    size_t* p = (size_t*)q - 2;
    g_live -= p[0]; g_blocks--;
    free(p);
}

// ------------------------------------------------------------------ files
// The pictures the engine reads (PicFiles), as the controller's file system would hold them: by id, in
// memory. golden.txt gives each case's pictures ("pic <id> <hex>"). Handles are counted, and a read can
// be made to fail.
static std::map<std::string, std::vector<uint8_t>> g_files;
static int g_openFiles = 0, g_opens = 0;
static long g_reads = 0;
static bool g_readFails = false;
struct TestFile { std::string id; };
static void* tfOpen(const char* id, uint32_t* size) {
    auto it = g_files.find(id);
    if (it == g_files.end()) return 0;
    *size = (uint32_t)it->second.size();
    g_openFiles++; g_opens++;
    return new TestFile{ id };
}
static bool tfRead(void* h, uint32_t pos, uint8_t* buf, uint32_t len) {
    g_reads++;
    auto it = g_files.find(((TestFile*)h)->id);
    if (g_readFails || it == g_files.end() || (uint64_t)pos + len > it->second.size()) return false;
    memcpy(buf, it->second.data() + pos, len);
    return true;
}
static void tfClose(void* h) { g_openFiles--; delete (TestFile*)h; }
static const PicFiles TEST_FILES = { tfOpen, tfRead, tfClose };
static std::vector<uint8_t> unhex(const std::string& h) {
    std::vector<uint8_t> b(h.size() / 2);
    for (size_t i = 0; i < b.size(); i++) b[i] = (uint8_t)strtoul(h.substr(i * 2, 2).c_str(), 0, 16);
    return b;
}

// ------------------------------------------------------------------ golden
static bool applyLine(Config& c, const std::string& cmd, std::istringstream& ss, std::string& err) {
    std::string a, b;
    bool ok = true;
    if (cmd == "fx") { ss >> a; ok = c.setFx(a.c_str()); }
    else if (cmd == "over") { ss >> a; ok = c.setOverlay(a.c_str()); }
    else if (cmd == "C") { ss >> a; ok = c.addColor(a.c_str()); }
    else if (cmd == "seq") { float n; ss >> a >> n; ok = c.addPatternStep(a.c_str(), n); }
    else if (cmd == "base") { ss >> a; ok = c.setBase(a.c_str()); }
    else if (cmd == "bg") { ss >> a; ok = c.addBackground(a.c_str()) || c.nBg == STRAND_MAX_BG; } // past the sixth: dropped, as in fx.js
    else if (cmd == "num") { float v; ss >> a >> v; ok = c.setNumber(a.c_str(), v); }
    else if (cmd == "bool") { int v; ss >> a >> v; ok = c.setBool(a.c_str(), v != 0); }
    else if (cmd == "str") { ss >> a >> b; ok = c.setString(a.c_str(), b.c_str()); }
    else if (cmd == "glint") { ss >> a; ok = c.addGlintColor(a.c_str()); }
    else if (cmd == "w") { float v; ss >> v; ok = c.addWeight(v); }
    else if (cmd == "pos") { float v; ss >> v; ok = c.addPosition(v); }
    else if (cmd == "speed") { float v; ss >> v; c.setSpeed(v); }
    else if (cmd == "img") { int w, h; ss >> a >> w >> h; ok = c.setImage(a.c_str(), w, h); }
    else if (cmd == "pic") { ss >> a >> b; g_files[a] = unhex(b); }
    else return true;
    if (!ok) err = cmd + " " + a + " rejected";
    return ok;
}

static int g_compact = 0;
struct GoldenStat { int cases = 0, failed = 0; double worst = 0, worstBig = 0; std::string worstCase, worstBigCase; };

struct LayerSpec { Config cfg; std::vector<Range> at; float lvl = 1; };

static void runGolden(const char* path) {
    printf("== golden (fx.js frame by frame)\n");
    std::ifstream in(path);
    if (!in) { printf("  FAIL cannot open %s (run make golden)\n", path); g_fail++; return; }
    std::string line, name;
    std::map<std::string, GoldenStat> byFx;
    int cases = 0, stacks = 0, asOne = 0;
    while (std::getline(in, line)) {
        if (line.compare(0, 5, "case ") != 0) continue;
        name = line.substr(5);
        if (!wanted(name)) continue;
        // a plain look is one layer; "layers K" starts a stack, and each "layer" line the next layer
        std::vector<LayerSpec> layers(1);
        int n = 0, nLayers = 0; double tol = 3e-3, tolBig = 3e-3, outliers = 0; uint32_t seed = 1; int frames = 0;
        long compared = 0, over = 0, lit = 0; double worstBig = 0;
        std::string err;
        while (std::getline(in, line)) {
            std::istringstream ss(line);
            std::string cmd; ss >> cmd;
            if (cmd == "n") ss >> n;
            else if (cmd == "tol") ss >> tol;
            else if (cmd == "tolbig") ss >> tolBig;
            else if (cmd == "outliers") ss >> outliers;
            else if (cmd == "seed") ss >> seed;
            else if (cmd == "layers") { ss >> nLayers; layers.clear(); }
            else if (cmd == "layer") layers.emplace_back();
            else if (cmd == "at") { Range r; ss >> r.first >> r.last; layers.back().at.push_back(r); }
            else if (cmd == "lvl") ss >> layers.back().lvl;
            else if (cmd == "frames") { ss >> frames; break; }
            else if (!applyLine(layers.back().cfg, cmd, ss, err)) {}
        }
        const bool isStack = nLayers > 0;
        if (isStack && (int)layers.size() != nLayers) err += " (layer count)";
        Engine e; e.seed(seed);
        bool ok = isStack || e.configure(layers[0].cfg, (uint16_t)n);
        // the stack: the case's layers, or the plain look as a stack of one (which must play exactly as the engine alone)
        // st draws into this test's buffer; own keeps its frame itself, as the controller does (plain or compact)
        Stack st, own; st.begin((uint16_t)n, 0, true); own.begin((uint16_t)n);
        for (size_t k = 0; k < layers.size(); k++) {
            const bool added = st.add(layers[k].cfg, layers[k].at.data(), (uint8_t)layers[k].at.size(), layers[k].lvl);
            if (added != (k < LAYER_MAX)) { ok = false; err += " (add)"; }
            own.add(layers[k].cfg, layers[k].at.data(), (uint8_t)layers[k].at.size(), layers[k].lvl);
        }
        for (uint8_t k = 0; k < st.layers(); k++) { st.seed(k, seed + k); own.seed(k, seed + k); }
        own.prepare();
        if (own.layers() != st.layers()) { ok = false; err += " (own frame: layers)"; }
        if (own.compact()) g_compact++;
        std::vector<Color> out(n), viaStack(n), viaOwn(n);
        bool sameAsOne = true, sameOwn = true;
        double worst = 0; int worstFrame = -1, worstIdx = -1; float worstGot = 0, worstWant = 0;
        for (int f = 0; f < frames; f++) {
            std::getline(in, line);
            std::istringstream ss(line);
            std::string tag; float t = 0, dt = 0; int chk;
            if (isStack) {
                float ts[LAYER_MAX] = { 0 }, dts[LAYER_MAX] = { 0 };
                ss >> tag >> chk;
                for (int k = 0; k < nLayers; k++) { float a, b; ss >> a >> b; if (k < LAYER_MAX) { ts[k] = a; dts[k] = b; } }
                st.renderAt(ts, dts, out.data());
                own.frameAt(ts, dts);
            } else {
                ss >> tag >> t >> dt >> chk;
                e.render(t, dt, out.data());
                st.renderAt(&t, &dt, viaStack.data());
                if (n && memcmp(out.data(), viaStack.data(), sizeof(Color) * n)) sameAsOne = false;
                own.frameAt(&t, &dt);
            }
            // the stack's own frame: the same light bit for bit when it is plain, to a half float's 11 bits a layer when compact
            own.read(0, (uint16_t)n, viaOwn.data());
            if (!own.compact()) { if (n && memcmp(out.data(), viaOwn.data(), sizeof(Color) * n)) sameOwn = false; }
            else for (int i = 0; i < n * 3; i++) {
                const float a = (&out[i / 3].r)[i % 3], b = (&viaOwn[i / 3].r)[i % 3];
                if (!(std::fabs((double)a - b) <= 2e-3 * std::fabs((double)a) + 1e-6)) sameOwn = false;
            }
            if (!chk) continue;
            std::getline(in, line);
            const char* p = line.c_str();
            double frameWorst = 0; int frameIdx = -1;
            for (int i = 0; i < n * 3; i++) {
                char* end;
                float want = strtof(p, &end); p = end;
                float got = (&out[i / 3].r)[i % 3];
                double d = got != got ? 1e9 : std::fabs((double)got - want);
                compared++;
                if (want > 1e-4f) lit++;
                if (d > (t > 100 ? tolBig : tol)) over++;
                if (t > 100) { worstBig = std::max(worstBig, d); continue; }
                if (d > worst) { worst = d; worstFrame = f; worstIdx = i; worstGot = got; worstWant = want; }
                if (d > frameWorst) { frameWorst = d; frameIdx = i; }
            }
            if (g_only && name == g_only) printf("    frame %3d t=%-10g max err %.3g at light %d\n", f, t, frameWorst, frameIdx / 3);
        }
        std::getline(in, line); // end
        cases++;
        if (isStack) stacks++;
        else { asOne++; if (!sameAsOne) { ok = false; err += " (as a stack of one it plays differently from the engine alone)"; } }
        if (!sameOwn) { ok = false; err += own.compact() ? " (the stack's own compact frame differs)" : " (the stack's own frame differs)"; }
        std::string fx = name.substr(0, name.find('/'));
        GoldenStat& st2 = byFx[fx];
        st2.cases++;
        const long allowed = (long)(outliers * compared);
        bool pass = ok && err.empty() && over <= allowed;
        if (lit < compared / 100 && name.compare(0, 5, "none/") != 0) { pass = false; err += " (fx.js output is almost all dark: the case tests nothing)"; }
        if (!pass) st2.failed++;
        if (worst > st2.worst) { st2.worst = worst; st2.worstCase = name; }
        if (worstBig > st2.worstBig) { st2.worstBig = worstBig; st2.worstBigCase = name; }
        if (!pass) {
            g_fail++;
            printf("  FAIL %-28s %ld/%ld values past tol (allowed %ld); max err %.3g (t<=100: tol %.0e, frame %d light %d ch %d got %.6f want %.6f), t>100 %.3g (tol %.0e) %s\n",
                name.c_str(), over, compared, allowed, worst, tol, worstFrame, worstIdx / 3, worstIdx % 3, worstGot, worstWant, worstBig, tolBig, err.c_str());
        } else if (g_verbose || over || tol != 3e-3 || tolBig != tol)
            printf("  ok   %-28s max err %.2g (tol %.2g), at t>100 %.2g (tol %.2g); %ld/%ld values past tol (allowed %ld)\n", name.c_str(), worst, tol, worstBig, tolBig, over, compared, allowed);
        g_checks++;
    }
    printf("  %d cases: %d looks (each also as a stack of one, bit for bit) and %d stacks; each also with the stack's own frame (%d of them compact)\n", cases, asOne, stacks, g_compact);
    CHECK(g_openFiles == 0, "golden: %d picture files left open", g_openFiles);
    g_files.clear();
    printf("  max abs error per effect (linear light), t <= 100 s and t > 100 s:\n");
    printf("  %-12s %5s %6s %10s %-26s %10s %s\n", "effect", "cases", "failed", "t<=100", "worst case", "t>100", "worst case");
    for (auto& kv : byFx) printf("  %-12s %5d %6d %10.2g %-26s %10.2g %s\n", kv.first.c_str(), kv.second.cases, kv.second.failed, kv.second.worst, kv.second.worstCase.c_str(), kv.second.worstBig, kv.second.worstBigCase.c_str());
}

// ------------------------------------------------------------------ stack
static Config mk(const char* fx, std::initializer_list<const char*> colors = { "FF3500", "0063FF", "48F000" }) {
    Config c; c.clear(); c.setFx(fx);
    for (const char* h : colors) c.addColor(h);
    return c;
}
// Stacks a household would build, at any strand length (ranges are given for 157 lights and scaled).
static const char* const SCENES[] = {
    "twinkle alone (a v3 look)", "twinkle over blends + 1-light solid", "two twinkles", "twinkle on half over twinkle",
    "blends + twinkle + fireflies", "blends, twinkle, chase on 41, 1-light solid", "wander, twinkle, fireflies, trail+glints",
    "four twinkles", "blends + 1-light twinkle + 5-light twinkle",
};
static const int N_SCENES = sizeof(SCENES) / sizeof(SCENES[0]);
static std::vector<LayerSpec> scene(int id, int n) {
    std::vector<LayerSpec> L;
    auto add = [&](const Config& c, std::initializer_list<Range> at = {}, float lvl = 1) {
        L.emplace_back(); L.back().cfg = c; L.back().lvl = lvl;
        for (Range r : at) L.back().at.push_back({ r.first * n / 157, r.last * n / 157 });
    };
    Config blends = mk("blends", { "FF3500", "0063FF", "48F000", "FF9700", "FFC500" });
    for (float p : { 0.1f, 0.3f, 0.5f, 0.7f, 0.9f }) blends.addPosition(p);
    blends.setBase("FFCB84"); blends.setNumber("soft", 0.5f);
    Config tw = mk("twinkle"), tw2 = mk("twinkle", { "FFFFFF", "9FD0FF" });
    tw2.setSpeed(1.7f);
    Config flies = mk("fireflies", { "D8FF4A" }), chase = mk("chase", { "FF0000", "FFF3E4" }), wander = mk("wander", { "FF3500", "0063FF", "48F000", "FF9700", "FFC500" });
    Config trail = mk("trail"); trail.setOverlay("glints");
    switch (id) {
    case 0: add(tw); break;
    case 1: add(blends); add(tw2); add(mk("solid", { "FF0000" }), { { 121, 121 } }); break;
    case 2: add(tw); add(tw2); break;
    case 3: add(tw); add(tw2, { { 0, 78 } }); break;
    case 4: add(blends); add(tw2); add(flies); break;
    case 5: add(blends); add(tw2); add(chase, { { 40, 80 } }); add(mk("solid", { "FF0000" }), { { 121, 121 } }); break;
    case 6: add(wander); add(tw2); add(flies); add(trail); break;
    case 7: add(tw); add(tw2); add(tw, {}, 0.6f); add(tw2); break;
    default: add(blends); add(tw2, { { 121, 121 } }); add(tw, { { 30, 34 } }); break;
    }
    return L;
}
// builds st from the layers, with its own frame as on the controller; returns how many layers play
static int build(Stack& st, const std::vector<LayerSpec>& L, uint16_t n, size_t budget = 0) {
    st.begin(n, budget);
    for (auto& l : L) st.add(l.cfg, l.at.data(), (uint8_t)l.at.size(), l.lvl);
    st.prepare();
    return st.layers();
}
static void frameOf(Stack& st, float dt, std::vector<Color>& out) { st.frame(dt); st.read(0, (uint16_t)out.size(), out.data()); }
static bool finiteFrame(const std::vector<Color>& v) {
    for (auto& c : v) if (!std::isfinite(c.r) || !std::isfinite(c.g) || !std::isfinite(c.b) || c.r < -1e-5f || c.g < -1e-5f || c.b < -1e-5f) return false;
    return true;
}

static void runStack() {
    printf("== stack\n");
    const size_t live0 = g_live; const long blocks0 = g_blocks;
    const uint16_t N = 20;
    std::vector<Color> out(N), want(N);
    auto near = [](const Color& c, float r, float g, float b) { return std::fabs(c.r - r) < 1e-6f && std::fabs(c.g - g) < 1e-6f && std::fabs(c.b - b) < 1e-6f; };
    const float T0[LAYER_MAX] = { 0.5f, 0.5f, 0.5f, 0.5f }, D0[LAYER_MAX] = { 0.03f, 0.03f, 0.03f, 0.03f };

    // which lights a layer covers: a white solid layer on 20 lights
    struct AtCase { const char* what; std::vector<Range> at; const char* lit; } ats[] = {
        { "no at: every light", {}, "####################" },
        { "one range", { { 3, 5 } }, "...###.............." },
        { "written backwards", { { 5, 3 } }, "...###.............." },
        { "one light", { { 7, 7 } }, ".......#............" },
        { "clamped to the strand", { { -4, 2 }, { 18, 40 } }, "###...............##" },
        { "overlapping and touching: merged", { { 0, 4 }, { 3, 8 }, { 9, 9 } }, "##########.........." },
        { "any order: sorted", { { 12, 14 }, { 2, 3 }, { 7, 7 } }, "..##...#....###....." },
        { "past the end: no light", { { 30, 40 } }, "...................." },
        { "before the start: no light", { { -9, -1 } }, "...................." },
        { "only the first 8 ranges", { { 0, 0 }, { 2, 2 }, { 4, 4 }, { 6, 6 }, { 8, 8 }, { 10, 10 }, { 12, 12 }, { 14, 14 }, { 16, 16 }, { 18, 18 } }, "#.#.#.#.#.#.#.#....." },
    };
    for (auto& a : ats) {
        Stack st; st.begin(N);
        const Config white = mk("solid", { "FFFFFF" });
        CHECK(st.add(white, a.at.data(), (uint8_t)a.at.size(), 1), "%s: add", a.what);
        st.renderAt(T0, D0, out.data());
        std::string got; int count = 0;
        for (auto& c : out) { const bool on = !memcmp(&c, &white.C[0], sizeof(Color)); got += on ? '#' : (c.r == 0 && c.g == 0 && c.b == 0) ? '.' : '?'; count += on; }
        CHECK(got == a.lit, "%s: lit %s, want %s", a.what, got.c_str(), a.lit);
        CHECK(st.lights(0) == count, "%s: lights() %d, lit %d", a.what, st.lights(0), count);
        CHECK(st.layerBytes(0) == 0 && g_live == live0, "%s: a plain solid layer must not allocate", a.what);
    }

    // a layer's effect runs as if its lights were a strand of their own: light k of it lands on the k-th covered light
    {
        const Config grad = mk("gradient", { "FF0000", "00FF00", "0000FF" });
        Engine lone; lone.configure(grad, 6);
        std::vector<Color> six(6);
        lone.render(0.5f, 0.03f, six.data());
        const int where[6] = { 2, 3, 7, 12, 13, 14 };
        const Range at[3] = { { 12, 14 }, { 2, 3 }, { 7, 7 } };
        Stack st; st.begin(N); st.add(grad, at, 3, 1);
        st.renderAt(T0, D0, out.data());
        std::fill(want.begin(), want.end(), Color{ 0, 0, 0 });
        for (int k = 0; k < 6; k++) want[where[k]] = six[k];
        CHECK(!memcmp(out.data(), want.data(), sizeof(Color) * N), "gradient on three ranges is not the 6-light gradient on those lights");
        CHECK(st.lights(0) == 6, "lights() %d, want 6", st.lights(0));
        // bottom layer on one range (rendered straight into the output), at half level
        const Range one = { 4, 9 };
        Stack sd; sd.begin(N); sd.add(grad, &one, 1, 0.5f);
        sd.renderAt(T0, D0, out.data());
        std::fill(want.begin(), want.end(), Color{ 0, 0, 0 });
        for (int k = 0; k < 6; k++) want[4 + k] = Color{ six[k].r * 0.5f, six[k].g * 0.5f, six[k].b * 0.5f };
        CHECK(!memcmp(out.data(), want.data(), sizeof(Color) * N), "bottom layer on one range at level .5");
        // the same layer above a dark one (through the scratch buffer) gives the same light
        Stack su; su.begin(N); su.add(mk("none"), 0, 0, 1); su.add(grad, &one, 1, 0.5f);
        su.renderAt(T0, D0, want.data());
        bool same = true;
        for (int i = 0; i < N; i++) if (!near(out[i], want[i].r, want[i].g, want[i].b)) same = false;
        CHECK(same, "upper layer over a dark one differs from the same layer at the bottom");
    }

    // compositing, by hand: out = out * (1 - min(1, max(p) * 1.5)) + p, p = the layer's light times its level
    {
        const Range r01 = { 0, 1 }, r11 = { 1, 1 }, r33 = { 3, 3 }, r22 = { 2, 2 };
        Stack st; st.begin(4);
        st.add(mk("solid", { "FF0000" }), 0, 0, 1);
        st.add(mk("solid", { "0000FF" }), &r01, 1, 0.5f);   // p (0,0,.5), cover .75
        st.add(mk("solid", { "00FF00" }), &r11, 1, 0.1f);   // p (0,.1,0), cover .15
        st.add(mk("solid", { "000000" }), &r33, 1, 1);      // dark: the red under it shows
        std::vector<Color> o4(4);
        st.renderAt(T0, D0, o4.data());
        CHECK(near(o4[0], 0.25f, 0, 0.5f), "light 0 (%g %g %g), want .25 0 .5", o4[0].r, o4[0].g, o4[0].b);
        CHECK(near(o4[1], 0.2125f, 0.1f, 0.425f), "light 1 (%g %g %g), want .2125 .1 .425", o4[1].r, o4[1].g, o4[1].b);
        CHECK(near(o4[2], 1, 0, 0) && near(o4[3], 1, 0, 0), "lights 2 and 3 must stay red");
        CHECK(st.layers() == 4 && st.asked() == 4, "layers %d asked %d", st.layers(), st.asked());
        // level: above 1 is 1 (covers it whole), below 0 is 0 (nothing), NaN is 1
        Stack sl; sl.begin(4);
        sl.add(mk("solid", { "FFFFFF" }), 0, 0, 0.2f);
        sl.add(mk("solid", { "FF0000" }), &r01, 1, 0.2f);   // p (.2,0,0), cover .3 over (.2,.2,.2)
        sl.add(mk("solid", { "0000FF" }), &r22, 1, 7.0f);
        sl.add(mk("solid", { "00FF00" }), &r33, 1, -1.0f);
        sl.renderAt(T0, D0, o4.data());
        CHECK(near(o4[0], 0.34f, 0.14f, 0.14f) && near(o4[1], 0.34f, 0.14f, 0.14f), "level .2 red over level .2 white: (%g %g %g), want .34 .14 .14", o4[0].r, o4[0].g, o4[0].b);
        CHECK(near(o4[2], 0, 0, 1), "level 7 must count as 1");
        CHECK(near(o4[3], 0.2f, 0.2f, 0.2f), "level -1 must count as 0");
        Stack sn; sn.begin(4); sn.add(mk("solid", { "FFFFFF" }), 0, 0, NAN);
        sn.renderAt(T0, D0, o4.data());
        CHECK(near(o4[0], 1, 1, 1), "a level that is not a number must count as 1");
    }

    // a dark upper layer changes nothing under it
    {
        const Config tw = mk("twinkle");
        Stack a, b; a.begin(N); a.add(tw, 0, 0, 1);
        b.begin(N); b.add(tw, 0, 0, 1); b.add(mk("none"), 0, 0, 1); b.add(mk("solid", { "FFFFFF" }), 0, 0, 0);
        bool same = true;
        for (int f = 0; f < 30; f++) { a.render(1.0f / 30, out.data()); b.render(1.0f / 30, want.data()); if (memcmp(out.data(), want.data(), sizeof(Color) * N)) same = false; }
        CHECK(same, "dark layers on top changed the look under them");
    }

    // each layer its own clock: render(dt) is renderAt with every layer's own t and dt
    {
        Config slow = mk("chase", { "FF0000", "FFF3E4" }), fast = mk("twinkle");
        slow.setSpeed(0.5f); fast.setSpeed(2.5f);
        const Range top = { 10, 19 };
        Stack a, b; a.begin(N); b.begin(N);
        for (Stack* st : { &a, &b }) { st->add(slow, 0, 0, 1); st->add(fast, &top, 1, 1); }
        float t[LAYER_MAX] = { 0 }, d[LAYER_MAX] = { 0 };
        bool same = true;
        for (int f = 0; f < 40; f++) {
            const float dt = f % 2 ? 0.02f : 0.045f;
            d[0] = dt * 0.5f; d[1] = dt * 2.5f; t[0] += d[0]; t[1] += d[1];
            a.render(dt, out.data()); b.renderAt(t, d, want.data());
            if (memcmp(out.data(), want.data(), sizeof(Color) * N)) same = false;
        }
        CHECK(same, "render(dt) does not run each layer at its own speed");
        // restart(): the clocks go back to 0 (chase depends on its clock only)
        Stack c; c.begin(N); c.add(slow, 0, 0, 1);
        std::vector<Color> first(N);
        c.render(0.04f, first.data());
        for (int f = 0; f < 50; f++) c.render(0.04f, out.data());
        c.restart(); c.render(0.04f, out.data());
        CHECK(!memcmp(out.data(), first.data(), sizeof(Color) * N), "restart() must put the clocks back to 0");
    }

    // limits: four layers; the fifth is refused and counted
    {
        Stack st; st.begin(N);
        bool ok5[6];
        for (int k = 0; k < 6; k++) ok5[k] = st.add(mk(k % 2 ? "twinkle" : "solid"), 0, 0, 1);
        CHECK(ok5[0] && ok5[1] && ok5[2] && ok5[3] && !ok5[4] && !ok5[5], "four layers must be taken and the rest refused");
        CHECK(st.layers() == LAYER_MAX && st.asked() == 6, "layers %d asked %d, want %d and 6", st.layers(), st.asked(), (int)LAYER_MAX);
        st.render(0.03f, out.data());
        CHECK(finiteFrame(out), "four layers render");
        st.begin(N);
        CHECK(st.layers() == 0 && st.asked() == 0 && g_live == live0, "begin() must drop every layer and its memory");
        st.render(0.03f, out.data());
        CHECK(near(out[0], 0, 0, 0) && near(out[N - 1], 0, 0, 0), "an empty stack is dark");
    }

    // what is on the heap is what stateBytes() says, for every scene, and all of it comes back
    for (int id = 0; id < N_SCENES; id++) {
        {
            Stack st;
            const auto L = scene(id, 157);
            const int taken = build(st, L, 157);
            CHECK(taken == (int)L.size() && st.layers() == L.size(), "%s: %d of %zu layers", SCENES[id], taken, L.size());
            CHECK(st.stateBytes() == g_live - live0, "%s: stateBytes() %zu, on the heap %zu", SCENES[id], st.stateBytes(), g_live - live0);
            std::vector<Color> o(157);
            bool fin = true;
            for (int f = 0; f < 60; f++) { frameOf(st, 1.0f / 30, o); fin = fin && finiteFrame(o); }
            CHECK(fin, "%s: bad light", SCENES[id]);
            CHECK(st.stateBytes() == g_live - live0, "%s: the heap grew while rendering", SCENES[id]);
        }
        CHECK(g_live == live0 && g_blocks == blocks0, "%s: %zu bytes in %ld blocks left behind", SCENES[id], g_live - live0, g_blocks - blocks0);
    }

    // a layer on one light or a few costs its engine object and little else
    {
        const Config tw = mk("twinkle");
        Stack st; st.begin(157); st.add(tw, 0, 0, 1);
        const size_t one = st.stateBytes();
        CHECK(!st.compact() && st.frameBytes() == 157 * sizeof(Color), "a plain look keeps a plain frame and no scratch (%zu bytes)", st.frameBytes());
        const Range r1 = { 121, 121 }, r5 = { 30, 34 };
        st.add(tw, &r1, 1, 1);
        const size_t two = st.stateBytes();
        st.add(tw, &r5, 1, 1);
        const size_t three = st.stateBytes();
        CHECK(two - one < sizeof(Engine) + 200, "a one-light twinkle layer costs %zu bytes besides its %zu-byte engine", two - one - sizeof(Engine), sizeof(Engine));
        CHECK(three - two < sizeof(Engine) + 200, "a five-light twinkle layer costs %zu bytes besides its engine", three - two - sizeof(Engine));
        CHECK(!st.compact() && st.frameBytes() == (157 + 5) * sizeof(Color), "frame %zu bytes, want the plain frame and a scratch for the largest upper layer (%zu)", st.frameBytes(), (157 + 5) * sizeof(Color));
        st.prepare();
        CHECK(st.stateBytes() == three && g_live - live0 == three, "what prepare() takes (%zu) is what was counted (%zu)", g_live - live0, three);
        printf("  twinkle on 157 lights %zu bytes with its frame; one more on 1 light +%zu, on 5 lights +%zu (engine object %zu of each, on this host)\n", one, two - one, three - two, sizeof(Engine));
        // big layers over each other: the compact frame (6 bytes a light) and one scratch, less than a plain frame and a scratch
        Stack big; big.begin(157); big.add(tw, 0, 0, 1); big.add(tw, 0, 0, 1);
        CHECK(big.compact() && big.frameBytes() == 157 * 6 + 157 * sizeof(Color), "two whole-strand layers: frame %zu bytes, want compact (%zu)", big.frameBytes(), 157 * 6 + 157 * sizeof(Color));
        // into the caller's buffer: the scratch alone
        Stack out2; out2.begin(157, 0, true); out2.add(tw, 0, 0, 1); out2.add(tw, 0, 0, 1);
        CHECK(!out2.compact() && out2.frameBytes() == 157 * sizeof(Color), "caller's frame: %zu bytes of scratch", out2.frameBytes());
        // one layer with an effect among solid ones (it not drawing straight into the frame): no frame, its scratch
        // alone, and each light laid together as it is read, bit for bit what the caller's frame gets
        {
            const Config sol = mk("solid", { "FEFEFF" }), sol2 = mk("solid", { "2040FF" });
            const Range two[2] = { { 10, 60 }, { 90, 150 } }, mid = { 40, 100 };
            for (int v = 0; v < 3; v++) {
                const size_t before = g_live;
                Stack lz, ref; lz.begin(157); ref.begin(157, 0, true);
                for (Stack* s : { &lz, &ref }) {
                    if (s == &ref) { lz.prepare(); CHECK(lz.stateBytes() == g_live - before, "lazy %d: stateBytes() %zu, on the heap %zu", v, lz.stateBytes(), g_live - before); }
                    if (v == 0) { s->add(sol, 0, 0, 1); s->add(tw, 0, 0, 1); }
                    else if (v == 1) { s->add(sol, 0, 0, 0.4f); s->add(tw, two, 2, 0.7f); s->add(sol2, &mid, 1, 0.5f); }
                    else { s->add(tw, two, 2, 1); s->add(sol2, &mid, 1, 1); }   // the effect at the bottom, on two runs
                    s->seed(v == 2 ? 0 : 1, 77);
                }
                const uint16_t m = v == 0 ? 157 : 112;
                CHECK(!lz.compact() && lz.frameBytes() == (size_t)m * sizeof(Color), "lazy %d: frame %zu bytes, want the effect layer's scratch alone (%zu)", v, lz.frameBytes(), (size_t)m * sizeof(Color));
                std::vector<Color> a(157), b(157);
                bool same = true;
                for (int f = 0; f < 40; f++) { frameOf(lz, 1.0f / 30, a); ref.render(1.0f / 30, b.data()); if (memcmp(a.data(), b.data(), sizeof(Color) * 157)) same = false; }
                uint8_t px[157 * 3], want[157 * 3];
                lz.rgb8(0, 157, 0.8f, px); toRGB8(b.data(), 157, 0.8f, want);
                CHECK(same && !memcmp(px, want, sizeof px), "lazy %d: the lights differ from the caller's frame", v);
            }
        }
    }

    // the compact frame holds light as 16-bit floats: any level to 1 part in 2000, bytes the same
    {
        const float levels[] = { 0.0f, 1.2e-7f, 3e-6f, 1e-4f, 0.0123f, 0.5f, 1.0f, 1.7f, 30.0f };
        Color c; uint8_t got[3], want[3];
        bool ok = true;
        for (float a : levels) for (float b : levels) {
            Config solid = mk("solid", { "FFFFFF" });
            solid.C[0].r = a; solid.C[0].g = b; solid.C[0].b = a * 0.37f;
            Stack st; st.begin(3); st.add(solid, 0, 0, 1); // solid layers alone: a compact frame and nothing else
            st.frame(0.03f); st.read(1, 1, &c);
            const Color w = solid.C[0];
            if (!st.compact() || std::fabs(c.r - w.r) > w.r / 2000 + 4e-8f || std::fabs(c.g - w.g) > w.g / 2000 + 4e-8f || std::fabs(c.b - w.b) > w.b / 2000 + 4e-8f) ok = false;
            st.rgb8(1, 1, 1, got); toRGB8(&w, 1, 1, want);
            for (int q = 0; q < 3; q++) if (std::abs(got[q] - want[q]) > 1) ok = false;
            st.read(2, 5, &c); // past the end: dark
        }
        CHECK(ok, "the compact frame lost light");
        Stack none; none.begin(4);
        uint8_t px[12]; memset(px, 7, sizeof px);
        none.rgb8(0, 4, 1, px);
        bool dark = true; for (uint8_t v : px) if (v) dark = false;
        CHECK(dark, "a stack with no frame yet must read dark");
    }

    // budget: the bottom layer always plays; a layer that would pass the budget and every layer above it do not
    {
        const auto L = scene(7, 157); // four twinkles
        Stack full; build(full, L, 157);
        size_t upTo[LAYER_MAX + 1] = { 0 };
        { Stack st; st.begin(157); for (size_t k = 0; k < L.size(); k++) { st.add(L[k].cfg, 0, 0, L[k].lvl); upTo[k + 1] = st.stateBytes(); } }
        struct { size_t budget; int want; } cases[] = { { 1, 1 }, { upTo[1], 1 }, { upTo[2] - 1, 1 }, { upTo[2], 2 }, { upTo[3], 3 }, { upTo[4] - 1, 3 }, { upTo[4], 4 }, { 0, 4 } };
        for (auto& c : cases) {
            Stack st;
            const int taken = build(st, L, 157, c.budget);
            CHECK(taken == c.want && st.layers() == c.want && st.asked() == 4, "budget %zu: %d layers (asked %d), want %d", c.budget, st.layers(), st.asked(), c.want);
            CHECK(!c.budget || c.want == 1 || (st.stateBytes() <= c.budget && g_live - live0 - full.stateBytes() <= c.budget), "budget %zu: holds %zu", c.budget, st.stateBytes());
            std::vector<Color> o(157); frameOf(st, 0.03f, o);
            CHECK(finiteFrame(o), "budget %zu: bad light", c.budget);
        }
        // a small layer above one that did not fit is not played either: the stack is a run of layers from the bottom
        Stack st; st.begin(157, upTo[1] + 8);
        st.add(L[0].cfg, 0, 0, 1);
        const bool second = st.add(L[1].cfg, 0, 0, 1), third = st.add(mk("solid"), 0, 0, 1);
        CHECK(!second && !third && st.layers() == 1 && st.asked() == 3, "layers above one that did not fit must wait (layers %d, asked %d)", st.layers(), st.asked());
        // a bottom budget holds the bottom layer to it as well: past it, nothing plays (dark), and nothing is left on the heap
        for (size_t bb : { upTo[1] - 1, upTo[1] }) {
            const size_t before = g_live;
            Stack sb; sb.begin(157, 0, false, bb);
            const bool first = sb.add(L[0].cfg, 0, 0, 1), next = sb.add(L[1].cfg, 0, 0, 1);
            const bool fits = bb >= upTo[1];
            CHECK(first == fits && next == fits && sb.layers() == (fits ? 2 : 0) && sb.asked() == 2, "bottom budget %zu: layers %d (asked %d)", bb, sb.layers(), sb.asked());
            std::vector<Color> o(157); frameOf(sb, 0.03f, o);
            bool dark = true; for (auto& c : o) if (c.r != 0 || c.g != 0 || c.b != 0) dark = false;
            CHECK(fits || (dark && sb.stateBytes() == 0 && g_live == before), "bottom budget %zu: a stack with no layer must be dark and hold nothing (%zu)", bb, g_live - before);
        }
    }

    // out of memory: every allocation of a build fails in turn (alone, then with every later one).
    // The stack must come out as a run of layers from the bottom, play exactly as that run does, and leak nothing.
    {
        long sweeps = 0;
        for (int id : { 1, 6 }) {
            const auto L = scene(id, 157);
            const long c0 = g_calls;
            { Stack st; build(st, L, 157); }
            const long allocs = g_calls - c0;
            for (int mode = 0; mode < 2; mode++) for (long a = 0; a < allocs; a++) {
                bool ok = true;
                {
                    Stack st;
                    g_failOn = mode == 1; g_failAt = g_calls + a;
                    const int taken = build(st, L, 157);
                    g_failAt = -1; g_failOn = false;
                    ok = ok && st.asked() == L.size() && taken < (int)L.size();
                    Stack ref;
                    build(ref, std::vector<LayerSpec>(L.begin(), L.begin() + taken), 157);
                    std::vector<Color> o(157), w(157);
                    for (int f = 0; f < 4 && ok; f++) { frameOf(st, 1.0f / 30, o); frameOf(ref, 1.0f / 30, w); ok = finiteFrame(o) && !memcmp(o.data(), w.data(), sizeof(Color) * 157); }
                    ok = ok && (st.stateBytes() + ref.stateBytes() == g_live - live0 || (!taken && mode == 1)); // (no frame at all when nothing could be taken)
                }
                ok = ok && g_live == live0 && g_blocks == blocks0;
                CHECK(ok, "%s: allocation %ld of %ld failing (%s)", SCENES[id], a, allocs, mode ? "and all after it" : "alone");
                sweeps++;
            }
        }
        // the engine alone: configure() reports it and render() stays dark
        const auto L = scene(6, 157);
        for (auto& l : L) for (long a = 0; a < 2; a++) {
            { const long c0 = g_calls; Engine probe; probe.configure(l.cfg, 157); if (g_calls - c0 <= a) continue; } // twinkle allocates once
            Engine e;
            g_failAt = g_calls + a;
            const bool ok = e.configure(l.cfg, 157);
            g_failAt = -1;
            std::vector<Color> o(157, Color{ 9, 9, 9 });
            e.render(1, 0.03f, o.data());
            bool dark = true;
            for (auto& c : o) if (c.r != 0 || c.g != 0 || c.b != 0) dark = false;
            CHECK(!ok && dark, "engine with allocation %ld failing: configure %d, dark %d", a, ok, dark);
            CHECK(e.configure(l.cfg, 157), "engine must configure again once there is memory");
            e.render(1, 0.03f, o.data());
            CHECK(finiteFrame(o), "engine after a failed configure");
        }
        CHECK(g_live == live0 && g_blocks == blocks0, "left on the heap: %zu bytes in %ld blocks", g_live - live0, g_blocks - blocks0);
        printf("  out of memory: %ld builds with an allocation failing, none crashed, leaked or played a layer out of turn\n", sweeps);
    }
    printf("  %d scenes, heap in step with stateBytes()\n", N_SCENES);
}

// ------------------------------------------------------------------ invariants
static const char* PAL[] = { "FF3500", "0063FF", "48F000", "FF9700!", "FFC500*0.5" };
static void baseLook(Config& c, uint8_t fx, uint8_t over) {
    c.clear();
    c.fx = fx; c.over = over;
    for (const char* h : PAL) c.addColor(h);
    c.addPatternStep("FF0000", 4); c.addPatternStep("FFF3E4!", 3); c.addPatternStep("off", 2);
    c.setBase("102040");
}
static bool runLook(const Config& c, uint16_t n, const char* what, double& peak) {
    Engine e; e.seed(777);
    if (!e.configure(c, n)) { printf("  FAIL %s: configure failed (out of memory?)\n", what); g_fail++; return false; }
    std::vector<Color> out(n ? n : 1);
    float t = 0;
    struct Step { int frames; float dt; } steps[] = { { 45, 1.0f / 30 }, { 3, 5.0f }, { 3, 0.0f }, { 20, 1.0f / 60 } };
    bool ok = true;
    auto check = [&](float tt) {
        for (int i = 0; i < n && ok; i++) for (int ch = 0; ch < 3; ch++) {
            float x = (&out[i].r)[ch];
            if (!std::isfinite(x) || x < -1e-5f || x > 64.0f) { printf("  FAIL %s n=%d t=%g light %d: %g\n", what, n, tt, i, x); g_fail++; ok = false; break; }
            if (x > peak) peak = x;
        }
    };
    for (auto& s : steps) for (int k = 0; k < s.frames && ok; k++) { t += s.dt; e.render(t, s.dt, out.data()); check(t); }
    // a long-running controller: large t
    for (int k = 0; k < 4 && ok; k++) { float tt = 86400.0f + k / 30.0f; e.render(tt, 1.0f / 30, out.data()); check(tt); }
    g_checks++;
    return ok;
}
static void sweepRows(uint8_t fx, uint8_t over, uint32_t r0, uint32_t r1, const uint16_t* ns, int nn, int& runs, double& peak) {
    for (uint32_t r = r0; r < r1; r++) {
        const Row& row = ROWS[r];
        std::vector<float> vals;
        uint8_t type = rowType(row), fl = rowFlags(row);
        if (type == TYPE_RANGE) {
            vals = { row.min, row.max, (row.min + row.max) / 2 };
            if (fl & FLAG_ZERO) vals.push_back(0);
            if (fl & FLAG_INF) vals.push_back(INF);
        } else if (type == TYPE_CHECK) vals = { 0, 1 };
        else for (uint32_t i = OPT_LIST_BEGIN[rowOptList(row)]; i < OPT_LIST_BEGIN[rowOptList(row) + 1]; i++) vals.push_back((float)OPT_LIST[i]);
        for (float v : vals) for (int k = 0; k < nn; k++) {
            Config c; baseLook(c, fx, over);
            c.set(rowKey(row), v);
            // let the extremes show: bursts on for burst settings, flicker colors already in the palette
            if (fx == FX_twinkle && rowKey(row) != K_burst) c.set(K_burst, 0.3f);
            if (over == OVER_glints && rowKey(row) != K_glintBurst) c.set(K_glintBurst, 0.3f);
            char what[128];
            snprintf(what, sizeof what, "%s%s%s %s=%g", FX_NAME[fx], over ? "+" : "", over ? OVER_NAME[over] : "", KEY_NAME[rowKey(row)], v);
            runLook(c, ns[k], what, peak);
            runs++;
        }
    }
}
static void runInvariants() {
    printf("== invariants (every setting at min, max, middle, 0, Forever; every option)\n");
    int runs = 0; double peak = 0;
    const uint16_t ns[] = { 157, 300 };
    for (uint8_t fx = 0; fx < FX_COUNT; fx++) sweepRows(fx, OVER_none, FX_ROWS[fx], FX_ROWS[fx + 1], ns, 2, runs, peak);
    for (uint8_t ov = 1; ov < OVER_COUNT; ov++) sweepRows(FX_spread, ov, OVER_ROWS[ov], OVER_ROWS[ov + 1], ns, 2, runs, peak);
    // the background's settings, over one base color (baseLook) and over effects that fill the strand
    for (uint8_t fx : { (uint8_t)FX_spread, (uint8_t)FX_none, (uint8_t)FX_wander, (uint8_t)FX_twinkle }) sweepRows(fx, OVER_none, BG_ROWS[0], BG_ROWS[1], ns, 2, runs, peak);
    // every movement with 1, 2 and 6 background colors, with and without room, on odd strand lengths
    for (uint8_t mv : { (uint8_t)OPT_still, (uint8_t)OPT_drift, (uint8_t)OPT_breathe, (uint8_t)OPT_aurora }) for (int nb : { 1, 2, 6 }) for (float room : { 0.0f, 0.37f, 0.9f })
        for (uint8_t fx : { (uint8_t)FX_none, (uint8_t)FX_spread, (uint8_t)FX_aurora }) for (uint16_t n : { 0, 1, 2, 3, 7, 16, 17, 45, 157, 1000 }) for (float sp : { 0.05f, 20.0f }) {
            Config c; baseLook(c, fx, OVER_none);
            static const char* bgs[] = { "FF0000", "00FF40*0.5", "2040FF", "FFC500", "00E4FF", "AF00FF" };
            for (int i = 0; i < nb; i++) c.addBackground(bgs[i]);
            c.set(K_bgMove, mv); c.set(K_bgRoom, room); c.set(K_bgSpeed, sp);
            char what[96]; snprintf(what, sizeof what, "%s bg %s x%d room %g speed %g", FX_NAME[fx], OPT_NAME[mv], nb, room, sp);
            runLook(c, n, what, peak); runs++;
        }
    // every effect with every overlay, and odd strand lengths
    const uint16_t odd[] = { 0, 1, 2, 3, 45, 157, 1000 };
    for (uint8_t fx = 0; fx < FX_COUNT; fx++) for (uint8_t ov = 0; ov < OVER_COUNT; ov++) for (uint16_t n : odd) {
        Config c; baseLook(c, fx, ov);
        if (ov == OVER_glints) c.set(K_glintBurst, 0.5f);
        char what[96]; snprintf(what, sizeof what, "%s+%s defaults", FX_NAME[fx], OVER_NAME[ov]);
        runLook(c, n, what, peak); runs++;
        // uneven palette weights (one clamps to 0.001), glints in palette colors
        for (float w : { 5.0f, 1.0f, 3.0f, 0.0f, 2.0f }) c.addWeight(w);
        if (ov == OVER_glints) c.set(K_glintColor, OPT_palette);
        snprintf(what, sizeof what, "%s+%s weighted", FX_NAME[fx], OVER_NAME[ov]);
        runLook(c, n, what, peak); runs++;
    }
    // empty look: no colors, no pattern
    for (uint8_t fx = 0; fx < FX_COUNT; fx++) { Config c; c.clear(); c.fx = fx; runLook(c, 157, FX_NAME[fx], peak); runs++; }
    printf("  %d runs, brightest light seen %.2f\n", runs, peak);
}

// ------------------------------------------------------------------ config
static bool near(float a, float b, float tol = 1e-5f) { return std::fabs(a - b) <= tol * (1 + std::fabs(b)); }
static void runConfig() {
    printf("== config (setters, defaults, clamping, colors)\n");
    // {"fx":"twinkle","over":"glints","C":["FF3500","00FF00*0.4","FF8000!"],"seq":[["FF0000",4],["off",1]],"base":"000000",
    //  "o":{"stepSet":true,"density":0.6,"burstSides":"fwd","hold":1e9,"glintColor":"gold","glint":["FFF3E4"],"bogus":1}}
    Config c;
    CHECK(c.setFx("twinkle"), "fx");
    CHECK(c.setOverlay("glints"), "over");
    CHECK(c.addColor("FF3500"), "C0");
    CHECK(c.addColor("00FF00*0.4"), "C1");
    CHECK(c.addColor("#FF8000!"), "C2");
    CHECK(c.addPatternStep("FF0000", 4), "seq0");
    CHECK(c.addPatternStep("off", 1), "seq1");
    CHECK(c.setBase("000000"), "base");
    CHECK(c.setBool("stepSet", true), "stepSet");
    CHECK(c.setNumber("density", 0.6f), "density");
    CHECK(c.setString("burstSides", "fwd"), "burstSides");
    CHECK(c.setNumber("hold", 1e9f), "hold");
    CHECK(c.setString("glintColor", "gold"), "glintColor");
    CHECK(c.addGlintColor("FFF3E4"), "glint");
    CHECK(!c.setNumber("bogus", 1), "unknown key must be rejected");
    CHECK(!c.setNumber("density", NAN), "NaN must be rejected");
    CHECK(!c.setString("dir", "sideways"), "unknown option reports false");
    CHECK(!c.setFx("lasers") && c.fx == FX_twinkle, "unknown fx rejected and fx kept");
    CHECK(!c.addColor("zz0000"), "bad hex rejected");

    CHECK(c.nC == 3 && c.nSeq == 2 && c.hasBase && c.nGlint == 1, "counts");
    {
        // "bg":["0A1A40","off","#102040*0.5","zz"] and then more than fit
        Config b;
        CHECK(b.addBackground("0A1A40") && b.addBackground("off") && b.addBackground("#102040*0.5") && b.nBg == 2, "bg colors, off skipped");
        CHECK(!b.addBackground("zz0000") && b.nBg == 2, "bad bg hex rejected");
        CHECK(near(b.bg[1].b, std::pow(0x40 / 255.0f, 2.2f) * 0.5f), "bg dim level");
        for (int i = 2; i < STRAND_MAX_BG; i++) CHECK(b.addBackground("FF0000"), "bg %d", i);
        CHECK(!b.addBackground("FF0000") && b.nBg == STRAND_MAX_BG, "bg past %d colors", STRAND_MAX_BG);
        b.clear(); CHECK(b.nBg == 0, "clear drops bg");
        b.setFx("spread");
        CHECK(b.get(K_bgMove) == OPT_still && near(b.get(K_bgSpeed), 1) && b.get(K_bgRoom) == 0, "background defaults");
        CHECK(b.setString("bgMove", "aurora") && b.get(K_bgMove) == OPT_aurora, "bgMove");
        b.setNumber("bgRoom", 5); CHECK(near(b.get(K_bgRoom), 0.9f), "bgRoom clamped");
        b.setNumber("bgSpeed", 0); CHECK(near(b.get(K_bgSpeed), 0.05f), "bgSpeed clamped");
    }
    CHECK(near(c.C[0].r, 1) && near(c.C[0].g, std::pow(0x35 / 255.0f, 2.2f)) && c.C[0].b == 0, "FF3500 linear");
    CHECK(near(c.C[1].g, 0.4f) && c.C[1].r == 0 && !(c.cFlags[1] & COLOR_FLICKER), "dim level");
    CHECK((c.cFlags[2] & COLOR_FLICKER) && near(c.C[2].g, std::pow(0x80 / 255.0f, 2.2f)), "flicker flag and '#'");
    CHECK((c.seqFlags[1] & COLOR_OFF) && c.seqN[0] == 4 && c.seqN[1] == 1, "pattern steps");
    Color col; uint8_t f;
    CHECK(parseColor("CEDAFF*0.55", col, f) && near(col.b, 0.55f) && near(col.r, std::pow(0xCE / 255.0f, 2.2f) * 0.55f) && f == 0, "CEDAFF*0.55");
    CHECK(parseColor("FF8000*0.5!", col, f) && near(col.r, 0.5f) && f == COLOR_FLICKER, "dim + flicker");
    CHECK(parseColor("off", col, f) && f == COLOR_OFF, "off");
    CHECK(parseColor("ff3500", col, f) && near(col.g, std::pow(0x35 / 255.0f, 2.2f)), "lower case hex");
    CHECK(c.addPatternStep("00FF00", 2.6f) && c.seqN[2] == 3 && c.addPatternStep("00FF00", 0) && c.seqN[3] == 1, "count rounds, at least 1");

    // resolved values
    CHECK(near(c.get(K_density), 0.6f), "explicit density");
    CHECK(c.get(K_stepSet) == 1, "explicit bool");
    CHECK(c.get(K_hold) == INF, "Forever kept");
    CHECK(c.get(K_burstSides) == OPT_fwd && c.get(K_glintColor) == OPT_gold, "selects as option ids");
    CHECK(c.get(K_dir) == OPT_UNKNOWN, "unknown option stored as OPT_UNKNOWN (fx.js keeps the string, matching no branch)");
    CHECK(near(c.get(K_rise), 0.3f) && near(c.get(K_fade), 1.9f) && c.get(K_burstColor) == OPT_blend, "twinkle defaults");
    CHECK(near(c.get(K_burstReach), 4) && near(c.get(K_burstDelay), 0.08f), "twinkle burst defaults");
    CHECK(near(c.get(K_glintReach), 3) && near(c.get(K_glintDelay), 0.04f) && near(c.get(K_glintRate), 0.18f), "glint defaults");
    CHECK(near(c.get(K_baseLevel), 1), "base default");
    CHECK(c.get(K_speed) == 0, "key not in this look's specs: 0 (undefined)");
    c.setNumber("density", 5); CHECK(c.get(K_density) == 1, "clamped to max");
    { Config z; z.setFx("twinkle"); CHECK(z.setString("density", "1000") && z.get(K_density) == 1 && z.setString("rise", "500") && near(z.get(K_rise), 2.45f, 1e-3f) && z.setString("hold", "1000") && z.get(K_hold) == INF, "a range setting given as text is a slider position (fx.js compile)"); }
    c.setNumber("density", 0); CHECK(near(c.get(K_density), 0.01f), "clamped to min (no zero flag)");
    c.setNumber("rest", 0); CHECK(c.get(K_rest) == 0, "zero flag keeps 0");
    c.setNumber("rest", 0.001f); CHECK(near(c.get(K_rest), 0.005f), "zero flag, below min clamps to min");
    c.setNumber("hold", 5e9f); CHECK(c.get(K_hold) == INF, "inf flag keeps Forever");
    c.setNumber("fade", 1e9f); CHECK(c.get(K_fade) == 600, "no inf flag: clamps to max");

    // per-effect defaults for shared keys
    Config d;
    d.setFx("procession"); CHECK(near(d.get(K_hold), 3) && d.get(K_style) == OPT_cross, "procession hold/style");
    d.setFx("wipe"); CHECK(d.get(K_style) == OPT_ends && near(d.get(K_speed), 14), "wipe style/speed");
    d.setFx("trail"); CHECK(near(d.get(K_speed), 22), "trail speed");
    d.setFx("fire"); CHECK(near(d.get(K_cool), 1), "fire cool is a number");
    d.setFx("spread"); CHECK(near(d.get(K_flicker), 0.7f) && near(d.get(K_rate), 1) && d.get(K_calm) == 0, "spread flame: fx.js ?? fallbacks");
    d.setFx("candles"); CHECK(near(d.get(K_flicker), 0.7f) && d.get(K_calm) == 0 && near(d.get(K_redden), 0.6f), "candles: calm falls back to 0");
    d.setFx("wicks"); CHECK(near(d.get(K_calm), 0.2f), "wicks calm default");
    d.setFx("drip"); d.setOverlay("thunder"); CHECK(near(d.get(K_every), 1.6f) && near(d.get(K_flashes), 5), "drip+thunder: 'every' comes from drip (fx.js order)");
    d.setFx("candles"); CHECK(d.get(K_width) == 0, "candles+thunder: 'width' comes from candles");
    d.setFx("spread"); CHECK(near(d.get(K_every), 7) && near(d.get(K_width), 0.65f), "spread+thunder: thunder defaults");
    d.setOverlay(""); CHECK(d.over == OVER_none, "empty overlay");

    // hash names: every name maps back to itself
    for (int i = 0; i < K_COUNT; i++) { Config e; e.setFx("twinkle"); CHECK(e.setNumber(KEY_NAME[i], 0.5f) && e.has((uint8_t)i), "key %s", KEY_NAME[i]); }
    for (int i = 0; i < FX_COUNT; i++) { Config e; CHECK(e.setFx(FX_NAME[i]) && e.fx == i, "fx %s", FX_NAME[i]); }
    for (int i = 0; i < OPT_COUNT; i++) { Config e; CHECK(e.setString("dir", OPT_NAME[i]) && e.get(K_dir) == i, "option %s", OPT_NAME[i]); }

    // toS
    CHECK(toS(0) == 0 && toS(1) == 255 && toS(2) == 255 && toS(-1) == 0, "toS ends");
    int bad = 0;
    for (int i = 0; i <= 100000; i++) { float x = std::pow(i / 100000.0f, 3.0f); int want = (int)std::lround(255 * std::pow((double)x, 1 / 2.2)); if (toS(x) != want) bad++; }
    CHECK(bad == 0, "toS matches fx.js on %d of 100001 values", 100001 - bad);
    uint8_t rgb[3]; Color one = { 1, 0.5f, 0 }; toRGB8(&one, 1, 0.5f, rgb);
    CHECK(rgb[0] == toS(0.5f) && rgb[1] == toS(0.25f) && rgb[2] == 0, "toRGB8 applies brightness");
}

// ------------------------------------------------------------------ weights
// Weights that fx.js ignores must leave the engine's output bit for bit as it was: even ones, a list
// of the wrong length, ones that all clamp to 0.001, ones within 1e-6 of the first. Every effect and
// overlay (glints with palette colors), with settings that reach the weighted paths.
static void runWeights() {
    printf("== weights (ignored weights change nothing, bit for bit)\n");
    struct W { const char* what; int n; float w[5]; } sets[] = {
        { "even", 5, { 2, 2, 2, 2, 2 } }, { "even small", 5, { 0.3f, 0.3f, 0.3f, 0.3f, 0.3f } }, { "wrong length", 3, { 5, 1, 3 } },
        { "too long", 5, { 1, 9, 1, 9, 1 } }, // with 4 colors below
        { "clamped", 5, { 0, -1, NAN, 0.0005f, -1e9f } }, { "within 1e-6", 5, { 1, 1.0000005f, 0.9999995f, 1, 1 } },
    };
    auto render = [](uint8_t fx, uint8_t ov, int nCol, const W* w, std::vector<float>& outAll) {
        Config c; c.clear(); c.fx = fx; c.over = ov;
        static const char* cols[] = { "FF3500", "0063FF", "48F000", "FF9700", "FFC500" };
        for (int i = 0; i < nCol; i++) c.addColor(cols[i]);
        if (fx == FX_twinkle) { c.set(K_burst, 0.4f); c.set(K_random, 0.6f); c.set(K_density, 0.3f); }
        if (fx == FX_procession) c.set(K_hold, 0.3f);
        if (fx == FX_drip) c.set(K_cycle, 1);
        if (ov == OVER_glints) { c.set(K_glintColor, OPT_palette); c.set(K_glintRate, 2); }
        if (w) for (int i = 0; i < w->n; i++) c.addWeight(w->w[i]);
        Engine e; e.seed(4242);
        e.configure(c, 157);
        std::vector<Color> out(157);
        outAll.clear();
        for (int f = 1; f <= 90; f++) { e.render(f * 0.0337f, 0.0337f, out.data()); for (auto& x : out) { outAll.push_back(x.r); outAll.push_back(x.g); outAll.push_back(x.b); } }
    };
    int runs = 0;
    std::vector<float> a, b;
    for (uint8_t fx = 0; fx < FX_COUNT; fx++) for (uint8_t ov : { (uint8_t)OVER_none, (uint8_t)OVER_glints }) {
        if (ov && fx != FX_spread) continue;
        for (auto& w : sets) {
            const int nCol = !strcmp(w.what, "too long") ? 4 : 5;
            render(fx, ov, nCol, 0, a); render(fx, ov, nCol, &w, b);
            CHECK(a.size() == b.size() && !memcmp(a.data(), b.data(), a.size() * sizeof(float)), "%s%s%s: %s weights changed the output", FX_NAME[fx], ov ? "+" : "", ov ? OVER_NAME[ov] : "", w.what);
            runs++;
        }
    }
    // and the check can tell: just past 1e-6 the weights are uneven, and aurora's bands move by a hair
    W past = { "past 1e-6", 5, { 1, 1.000003f, 1, 1, 1 } };
    render(FX_aurora, OVER_none, 5, 0, a); render(FX_aurora, OVER_none, 5, &past, b);
    CHECK(memcmp(a.data(), b.data(), a.size() * sizeof(float)) != 0, "weights 1e-6 apart must count as uneven");
    // procession shuffle: never the same color twice in a row; jumping back in time starts afresh
    // (the same as a new engine at that time)
    for (int wtd = 0; wtd < 2; wtd++) for (int nCol : { 2, 3, 5 }) {
        Config pc; pc.clear(); pc.setFx("procession"); pc.setBool("shuffle", true); pc.setString("style", "cut");
        pc.setNumber("hold", 0.1f); pc.setNumber("fade", 0);
        static const char* cols[] = { "FF0000", "00FF00", "0000FF", "FFFF00", "00FFFF" };
        static const float ws[] = { 8, 1, 1, 0.5f, 3 };
        for (int i = 0; i < nCol; i++) { pc.addColor(cols[i]); if (wtd) pc.addWeight(ws[i]); }
        Engine e; e.configure(pc, 4);
        Color o1[4], prev = { -1, -1, -1 };
        int repeats = 0, steps = 0;
        for (int k = 0; k < 3000; k++) {
            e.render(k * 0.1f + 0.05f, 0.1f, o1);
            if (o1[0].r == prev.r && o1[0].g == prev.g && o1[0].b == prev.b) repeats++;
            prev = o1[0]; steps++;
        }
        CHECK(repeats == 0, "procession shuffle (%d colors%s): %d repeats in %d steps", nCol, wtd ? ", weighted" : "", repeats, steps);
        Engine f; f.configure(pc, 4);
        Color o2[4];
        e.render(57.05f, 0.1f, o1); f.render(57.05f, 0.1f, o2);
        CHECK(!memcmp(o1, o2, sizeof o1), "procession shuffle (%d colors%s): a jump back starts afresh", nCol, wtd ? ", weighted" : "");
    }
    Config c; c.clear();
    for (int i = 0; i < STRAND_MAX_COLORS; i++) CHECK(c.addWeight(i == 3 ? NAN : 1.0f), "addWeight %d (NaN kept, as 0.001)", i);
    CHECK(!c.addWeight(1.0f) && c.nW == STRAND_MAX_COLORS, "addWeight past %d colors", STRAND_MAX_COLORS);
    printf("  %d looks\n", runs);
}

// ------------------------------------------------------------------ background
static void bgFrames(const Config& c, uint16_t n, std::vector<float>& all, float t0 = 0, int frames = 40, float dt = 0.0337f) {
    Engine e; e.seed(4242);
    e.configure(c, n);
    std::vector<Color> out(n);
    all.clear();
    for (int f = 1; f <= frames; f++) { e.render(t0 + f * dt, dt, out.data()); for (auto& x : out) { all.push_back(x.r); all.push_back(x.g); all.push_back(x.b); } }
}
static bool same(const std::vector<float>& a, const std::vector<float>& b) { return a.size() == b.size() && !memcmp(a.data(), b.data(), a.size() * sizeof(float)); }
static double maxDiff(const std::vector<float>& a, const std::vector<float>& b) { double d = 0; for (size_t i = 0; i < a.size() && i < b.size(); i++) d = std::max(d, std::fabs((double)a[i] - b[i])); return a.size() == b.size() ? d : 1e9; }
static void runBackground() {
    printf("== background (base looks bit for bit, room 0, continuity)\n");
    static const char* cols[] = { "FF3500", "0063FF", "48F000", "FF9700", "FFC500" };
    std::vector<float> a, b;
    int looks = 0;
    for (uint8_t fx = 0; fx < FX_COUNT; fx++) for (uint8_t ov = 0; ov < OVER_COUNT; ov++) {
        if (ov && fx != FX_spread && fx != FX_twinkle) continue;
        auto look = [&](Config& c) { c.clear(); c.fx = fx; c.over = ov; for (const char* h : cols) c.addColor(h); c.addPatternStep("FF0000", 2); c.addPatternStep("off", 3); c.set(K_baseLevel, 0.4f); };
        char what[64]; snprintf(what, sizeof what, "%s%s%s", FX_NAME[fx], ov ? "+" : "", OVER_NAME[ov]);
        // a look with "base" is a look with that one color as "bg", and one still color does not move
        Config base; look(base); base.setBase("3B6EFF");
        Config bg1; look(bg1); bg1.addBackground("3B6EFF");
        bgFrames(base, 157, a); bgFrames(bg1, 157, b);
        CHECK(same(a, b), "%s: bg with one color must play exactly as base", what);
        Config drift; look(drift); drift.setBase("3B6EFF"); drift.set(K_bgMove, OPT_drift); drift.set(K_bgSpeed, 7);
        bgFrames(drift, 157, b);
        CHECK(same(a, b), "%s: drifting one color must change nothing", what);
        Config both; look(both); both.setBase("FF0000"); both.addBackground("3B6EFF");
        bgFrames(both, 157, b);
        CHECK(same(a, b), "%s: bg must win over base", what);
        // static and blends take the first background color as the fill of their palette table, at any
        // level, in place of a background pass: for them only the settings must change nothing
        if (fx == FX_static || fx == FX_blends || fx == FX_wblends) {
            Config set; look(set); set.setBase("3B6EFF"); set.set(K_bgRoom, 0.6f); set.set(K_bgMove, OPT_aurora); set.set(K_baseLevel, 0);
            bgFrames(set, 157, b);
            CHECK(same(a, b), "%s: the background's settings must not touch the palette table", what);
            Config none; look(none);
            bgFrames(none, 157, b);
            CHECK(!same(a, b), "%s: the fill color must be part of the palette table", what);
            looks++;
            continue;
        }
        // no background, or its level at 0: the background's settings (room too) change nothing
        Config plain; look(plain);
        Config room; look(room); room.set(K_bgRoom, 0.6f); room.set(K_bgMove, OPT_aurora);
        bgFrames(plain, 157, a); bgFrames(room, 157, b);
        CHECK(same(a, b), "%s: room without a background must change nothing", what);
        Config lvl0; look(lvl0); lvl0.addBackground("3B6EFF"); lvl0.addBackground("FF0000"); lvl0.set(K_baseLevel, 0); lvl0.set(K_bgRoom, 0.6f);
        bgFrames(lvl0, 157, b);
        CHECK(same(a, b), "%s: a background at level 0 must change nothing", what);
        // room 0 leaves the effect untouched: with a black background the frames are the plain look's
        Config black; look(black); black.addBackground("000000"); black.addBackground("000000"); black.set(K_bgMove, OPT_aurora);
        bgFrames(black, 157, b);
        CHECK(same(a, b), "%s: room 0 must not dim the effect", what);
        // ... and room grows from there without a jump: a hair of room dims no light by more than that hair
        Config hair; look(hair); hair.addBackground("000000"); hair.set(K_bgRoom, 0.001f);
        bgFrames(hair, 157, b);
        double peak = 0; for (float x : a) peak = std::max(peak, (double)x);
        CHECK(maxDiff(a, b) <= 0.006 * peak + 1e-6, "%s: room 0.001 changed a light by %g (brightest %g)", what, maxDiff(a, b), peak);
        looks++;
    }
    // every movement is smooth in time and along the strand: a frame apart, and a light apart, the
    // background never moves by more than a small step (no jumps at color stops, knots or wraps)
    for (uint8_t mv : { (uint8_t)OPT_still, (uint8_t)OPT_drift, (uint8_t)OPT_breathe, (uint8_t)OPT_aurora }) for (int nb : { 1, 3, 6 }) for (uint16_t n : { 157, 300 }) {
        Config c; c.clear(); c.fx = FX_none;
        static const char* bgs[] = { "FF0000", "00FF40", "2040FF", "FFC500", "00E4FF", "AF00FF" };
        for (int i = 0; i < nb; i++) c.addBackground(bgs[i]);
        c.set(K_bgMove, mv);
        const int frames = 900; // 30 s at 30 fps: a whole drift loop
        bgFrames(c, n, a, 0, frames, 1.0f / 30);
        double dt = 0, dx = 0, lo = 1e9;
        for (int f = 0; f < frames; f++) for (int i = 0; i < n; i++) {
            const float* p = &a[((size_t)f * n + i) * 3];
            lo = std::min(lo, (double)std::max(p[0], std::max(p[1], p[2])));
            for (int ch = 0; ch < 3; ch++) {
                if (f) dt = std::max(dt, std::fabs((double)p[ch] - p[ch - (ptrdiff_t)n * 3]));
                if (i) dx = std::max(dx, std::fabs((double)p[ch] - p[ch - 3]));
            }
        }
        // along the strand a gradient of nb colors climbs nb / n a light (it wraps to its start at the end,
        // which is not compared); aurora's wander can double that, and its level rolls 3 / n a light
        const double au = mv == OPT_aurora ? 1 : 0, lim = (nb > 1 ? nb : 0) * (1 + 1.05 * au) / n + 3.0 * au / n + 1e-3;
        CHECK(dt < 0.03 && dx < lim, "bg %s x%d n=%d: steps of %.4f a frame, %.4f a light", OPT_NAME[mv], nb, n, dt, dx);
        CHECK(lo > (nb == 1 ? 0.3 : 0.15), "bg %s x%d n=%d: goes as dark as %.3f", OPT_NAME[mv], nb, n, lo);
        looks++;
    }
    printf("  %d looks\n", looks);
}

// What whole stacks cost on the controller at 157 lights, the frame included. Heap blocks are the
// same size there as here; only the engine object differs (pointers are 4 bytes there), so its 32-bit
// size is put in.
static void runRamStacks() {
    const size_t e32 = STRAND_SIZEOF_ENGINE_32 ? STRAND_SIZEOF_ENGINE_32 : sizeof(Engine);
    printf("  stacks at 157 lights, bytes on the controller's heap%s:\n", STRAND_SIZEOF_ENGINE_32 ? "" : " (32-bit sizes unknown here: this host's engine size used)");
    printf("    engine object %zu (this host: %zu), Stack object %d (static, not heap), Config %d (only while a look is being read)\n",
        e32, sizeof(Engine), STRAND_SIZEOF_STACK_32, STRAND_SIZEOF_CONFIG_32);
    printf("    per layer: lights / engine object + its look and state. frame: the frame and scratch, plain (12 bytes a light + scratch\n");
    printf("    for the upper layers) or compact (6 a light + scratch for the longest layer), whichever is less.\n");
    printf("    total+: with the allocator's own 4 bytes a block and rounding up to 8 (umm_malloc on the ESP8266)\n");
    printf("  %-44s %-11s %-11s %-11s %-11s %-13s %6s %6s %6s\n", "stack", "layer 0", "layer 1", "layer 2", "layer 3", "frame", "total", "blocks", "total+");
    for (int id = 0; id < N_SCENES; id++) {
        const size_t live0 = g_live; const long blocks0 = g_blocks;
        Stack st;
        const auto L = scene(id, 157);
        build(st, L, 157);
        char cell[LAYER_MAX][24], fr[24];
        size_t total = st.frameBytes(), engines = 0;
        for (uint8_t k = 0; k < LAYER_MAX; k++) {
            cell[k][0] = 0;
            if (k >= st.layers()) continue;
            const size_t b = st.layerBytes(k) ? st.layerBytes(k) - sizeof(Engine) + e32 : 0;
            if (st.layerBytes(k)) engines++;
            total += b;
            snprintf(cell[k], sizeof cell[k], "%d/%zu", st.lights(k), b);
        }
        snprintf(fr, sizeof fr, "%s %zu", st.compact() ? "compact" : "plain", st.frameBytes());
        const long blocks = g_blocks - blocks0;
        // every block rounded up as the controller's allocator does; the engine objects at their 32-bit size
        const size_t rounded = (g_live - live0) - engines * (sizeof(Engine) - e32) + (size_t)blocks * 8;
        printf("  %-44s %-11s %-11s %-11s %-11s %-13s %6zu %6ld %6zu\n", SCENES[id], cell[0], cell[1], cell[2], cell[3], fr, total, blocks, rounded);
    }
    printf("    (the old firmware held a plain look the same way: a %d-byte frame and the effect's state, with its engine in static memory)\n", 157 * 12);
}

// ------------------------------------------------------------------ ram
static void runRam() {
    printf("== ram\n");
    printf("  sizeof(Engine) %zu bytes, sizeof(Config) %zu bytes (both outside the per-effect heap below)\n", sizeof(Engine), sizeof(Config));
    printf("  output buffer the caller provides: 12 bytes a light (%d at 157, %d at 300, %d at 1000)\n", 157 * 12, 300 * 12, 1000 * 12);
    printf("  heap from configure(), default settings:\n  %-12s %8s %8s %8s\n", "effect", "n=157", "n=300", "n=1000");
    for (uint8_t fx = 0; fx < FX_COUNT + 3; fx++) {
        uint8_t f = fx < FX_COUNT ? fx : (uint8_t)FX_spread;
        uint8_t ov = fx < FX_COUNT ? (uint8_t)OVER_none : (uint8_t)(fx - FX_COUNT + 1 < OVER_COUNT ? fx - FX_COUNT + 1 : 0);
        if (fx == FX_COUNT + 2) ov = OVER_glints;
        size_t b[3]; const uint16_t ns[3] = { 157, 300, 1000 };
        for (int k = 0; k < 3; k++) {
            Config c; c.clear(); c.fx = f; c.over = ov;
            for (const char* h : { "FF3500", "0063FF", "48F000" }) c.addColor(h);
            if (fx == FX_COUNT + 2) c.set(K_glintBurst, 0.2f);
            Engine e; e.configure(c, ns[k]); b[k] = e.stateBytes();
        }
        char name[48];
        if (fx < FX_COUNT) snprintf(name, sizeof name, "%s", FX_NAME[f]);
        else snprintf(name, sizeof name, "+%s%s", OVER_NAME[ov], fx == FX_COUNT + 2 ? " burst.2" : "");
        printf("  %-12s %8zu %8zu %8zu\n", name, b[0], b[1], b[2]);
    }
    // worst cases a slider can reach
    struct { const char* what; uint8_t fx; uint8_t key; float v; uint8_t key2; float v2; } worst[] = {
        { "eyes count 20", FX_eyes, K_count, 20, 255, 0 }, { "snow density 30", FX_snow, K_density, 30, 255, 0 }, { "burst rate 30", FX_burst, K_rate, 30, 255, 0 },
        { "drip every .05", FX_drip, K_every, 0.05f, 255, 0 }, { "spread flicker", FX_spread, K_shimmer, 0, 255, 0 },
        { "embers rate 100", FX_embers, K_rate, 100, K_bed, 100 }, { "embers life 600", FX_embers, K_life, 600, K_speed, 0.02f },
        { "rain rate 50", FX_rain, K_rate, 50, 255, 0 }, { "rain gravity .02", FX_rain, K_gravity, 0.02f, K_rate, 5 },
        { "murmuration 30", FX_murmuration, K_flocks, 30, 255, 0 }, { "wander 16 colors", FX_wander, K_restless, 1, 255, 0 },
        { "wander 16 weighted", FX_wander, K_restless, 1, 255, 0 }, { "twinkle 16 weighted", FX_twinkle, K_burst, 0.3f, 255, 0 },
        { "procession 16 w.", FX_procession, K_shuffle, 0, 255, 0 },
    };
    printf("  slider extremes:\n");
    for (auto& w : worst) {
        size_t b[2]; const uint16_t ns[2] = { 157, 300 };
        for (int k = 0; k < 2; k++) {
            Config c; c.clear(); c.fx = w.fx; c.addColor(w.fx == FX_spread ? "FF8000!" : "FF3500"); c.set(w.key, w.v);
            if (w.key2 != 255) c.set(w.key2, w.v2);
            if (w.fx == FX_burst) c.set(K_life, 60);
            const bool weighted = strstr(w.what, "weighted") || strstr(w.what, " w.");
            if (w.fx == FX_wander || weighted) for (int j = 1; j < STRAND_MAX_COLORS; j++) c.addColor("0063FF");
            // uneven weights at their largest: thresholds for 16 colors and a 256-step cycle (all 16 steps)
            if (weighted) for (int j = 0; j < STRAND_MAX_COLORS; j++) c.addWeight(j ? 16.0f - 0.01f * j : 16.0f);
            Engine e; e.configure(c, ns[k]); b[k] = e.stateBytes();
        }
        printf("  %-18s %8zu %8zu\n", w.what, b[0], b[1]);
    }
    Config g; g.clear(); g.fx = FX_spread; g.over = OVER_glints; g.addColor("FF0000");
    g.set(K_glintBurst, 1); g.set(K_glintRate, 20); g.set(K_glintReach, 100); g.set(K_glintDelay, 5); g.set(K_glintFade, 30);
    Engine e; e.configure(g, 300);
    printf("  %-18s %8s %8zu\n", "glint bursts max", "", e.stateBytes());
    runRamStacks();
}

// ------------------------------------------------------------------ photo
static std::vector<uint8_t> picFile(int w, int h, uint32_t seed) {
    std::vector<uint8_t> f(8 + (size_t)w * h * 3);
    memcpy(f.data(), "SPC1", 4); f[4] = (uint8_t)w; f[5] = (uint8_t)(w >> 8); f[6] = (uint8_t)h; f[7] = (uint8_t)(h >> 8);
    for (size_t i = 8; i < f.size(); i++) { seed = seed * 1664525u + 1013904223u; f[i] = (uint8_t)(seed >> 24); }
    return f;
}
static double lightOf(Engine& e, uint16_t n, float t) {
    std::vector<Color> v(n);
    e.render(t, 1.0f / 32, v.data());
    double sum = 0;
    for (auto& c : v) sum += c.r + c.g + c.b;
    return sum;
}
static Config photoLook(const char* id, int w, int h, const char* colors = "own") {
    Config c = mk("picture");
    c.setString("pattern", "photo"); c.setString("colors", colors); c.setNumber("dur", 5);
    CHECK(c.setImage(id, w, h), "setImage %s %d x %d", id, w, h);
    return c;
}
static void runPhoto() {
    printf("== photo (your own pictures from files)\n");
    g_files.clear(); g_openFiles = g_opens = 0;
    {
        Config c; c.clear();
        CHECK(!c.setImage("0A1B2C3D", 4, 4) && !c.img[0], "img: upper-case hex taken");
        CHECK(!c.setImage("0a1b2c3", 4, 4) && !c.setImage("0a1b2c3d0", 4, 4) && !c.setImage("0a1b2c3g", 4, 4), "img: a bad id taken");
        CHECK(!c.setImage("0a1b2c3d", 0, 4) && !c.setImage("0a1b2c3d", 301, 4) && !c.setImage("0a1b2c3d", 4, 481), "img: a bad size taken");
        CHECK(c.setImage("0a1b2c3d", 300, 480) && !strcmp(c.img, "0a1b2c3d") && c.imgW == 300 && c.imgH == 480, "img: 300 x 480 refused");
        c.clear();
        CHECK(!c.img[0] && !c.imgW, "img: clear() keeps it");
    }
    // no file yet: dark, and the engine looks for it again every 50 frames; once it is there it plays
    {
        Engine e;
        CHECK(e.configure(photoLook("00000001", 10, 8), 30), "photo: configure without its file");
        CHECK(g_opens == 0 && lightOf(e, 30, 0.1f) == 0, "photo: plays without its file");
        g_files["00000001"] = picFile(10, 8, 1);
        int frames = 0;
        while (frames < 60 && lightOf(e, 30, 0.1f + frames * 0.03f) == 0) frames++;
        CHECK(frames > 0 && frames <= 50 && g_openFiles == 1, "photo: a file that arrives later plays after %d frames (%d open)", frames, g_openFiles);
        // reads only as it moves on to a new row: 8 rows in 5 s, so 40 frames of 1/32 s read a few rows, not 80
        const long r0 = g_reads;
        for (int k = 0; k < 40; k++) lightOf(e, 30, 1.0f + k / 32.0f);
        CHECK(g_reads - r0 <= 10, "photo: %ld reads for 40 frames over 1.25 s (8 rows in 5 s)", g_reads - r0);
        // a read that fails: dark, the file closed, then opened again
        g_readFails = true;
        CHECK(lightOf(e, 30, 3.3f) == 0 && g_openFiles == 0, "photo: a failed read plays or keeps its file (%d open)", g_openFiles);
        g_readFails = false;
        frames = 0;
        while (frames < 60 && lightOf(e, 30, 3.4f + frames * 0.03f) == 0) frames++;
        CHECK(frames <= 50 && g_openFiles == 1, "photo: after a failed read it doesn't come back (%d frames)", frames);
        // configured again (a new look): the old file goes back first
        CHECK(e.configure(photoLook("00000001", 10, 8, "mine"), 30) && g_openFiles == 1 && lightOf(e, 30, 1) > 0, "photo: reconfigured, %d open", g_openFiles);
        CHECK(e.configure(mk("twinkle"), 30) && g_openFiles == 0, "photo: another look keeps the file open (%d)", g_openFiles);
    }
    CHECK(g_openFiles == 0, "photo: %d files open after the engine went", g_openFiles);
    // files that are not the look's picture play dark: not "SPC1", another size in the header, a short file
    {
        struct Bad { const char* what; std::vector<uint8_t> f; } bad[4] = { { "magic", picFile(10, 8, 2) }, { "width", picFile(11, 8, 2) }, { "height", picFile(10, 9, 2) }, { "short", picFile(10, 8, 2) } };
        bad[0].f[3] = '2';
        bad[3].f.pop_back();
        for (auto& b : bad) {
            g_files["00000002"] = b.f;
            Engine e;
            e.configure(photoLook("00000002", 10, 8), 30);
            CHECK(lightOf(e, 30, 1) == 0 && g_openFiles == 0, "photo: a bad file (%s) plays, %d open", b.what, g_openFiles);
        }
        g_files["00000002"] = picFile(10, 8, 2);
        Engine e;
        CHECK(e.configure(photoLook("00000002", 10, 8), 30) && lightOf(e, 30, 1) > 0 && g_openFiles == 1, "photo: the good file doesn't play");
    }
    // stacks: each layer its own file, all closed when the stack is begun again; a layer that does not fit closes its file
    {
        g_files["00000003"] = picFile(300, 480, 3);
        Stack st;
        st.begin(157);
        for (int k = 0; k < 4; k++) { Range r = { k * 40, k * 40 + 30 }; CHECK(st.add(photoLook(k & 1 ? "00000003" : "00000001", k & 1 ? 300 : 10, k & 1 ? 480 : 8, k & 2 ? "mine" : "own"), &r, 1, 1), "photo: stack layer %d", k); }
        CHECK(st.prepare() && g_openFiles == 4, "photo: 4 layers, %d files open", g_openFiles);
        std::vector<Color> out(157);
        for (int k = 0; k < 30; k++) frameOf(st, 0.25f, out);
        double sum = 0; for (auto& c : out) sum += c.r + c.g + c.b;
        CHECK(sum > 0 && finiteFrame(out), "photo: the stack plays dark");
        st.begin(157, 1); // a budget of one byte: only the bottom layer is taken
        for (int k = 0; k < 4; k++) st.add(photoLook("00000003", 300, 480), 0, 0, 1);
        CHECK(st.layers() == 1 && g_openFiles == 1, "photo: layers left out keep their files (%d layers, %d open)", st.layers(), g_openFiles);
        printf("  a layer with a 300 x 480 picture holds %zu bytes (its two rows: %d)\n", st.layerBytes(0), 2 * 900);
        st.begin(0);
        CHECK(g_openFiles == 0, "photo: %d files open after the stack was begun again", g_openFiles);
    }
    // no PicFiles at all: dark, nothing opened
    {
        setPicFiles(0);
        Engine e;
        e.configure(photoLook("00000001", 10, 8), 30);
        CHECK(lightOf(e, 30, 1) == 0 && g_openFiles == 0, "photo: plays with no files to read from");
        setPicFiles(&TEST_FILES);
    }
    CHECK(g_openFiles == 0, "photo: %d files left open", g_openFiles);
    g_files.clear();
}

int main(int argc, char** argv) {
    const char* golden = "build/golden.txt";
    for (int i = 1; i < argc; i++) { if (!strcmp(argv[i], "-v")) g_verbose = true; else if (!strcmp(argv[i], "-case") && i + 1 < argc) g_only = argv[++i]; else if (!strcmp(argv[i], "-only") && i + 1 < argc) g_prefix = argv[++i]; else golden = argv[i]; }
    setPicFiles(&TEST_FILES);
    runConfig();
    runGolden(golden);
    runPhoto();
    runStack();
    runWeights();
    runBackground();
    runInvariants();
    runRam();
    printf("\n%s: %d checks, %d failed\n", g_fail ? "FAILED" : "PASSED", g_checks, g_fail);
    return g_fail ? 1 : 0;
}
