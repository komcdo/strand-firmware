// Frame-time benchmark.
//   build/bench      host time per frame at 157 and 300 lights; writes build/bench_host.txt
//   build/bench_ops  same looks with every float operation counted (cfloat.h), turned into an
//                    ESP8266 estimate with the soft-float cost model below (reads bench_host.txt
//                    for the integer/memory part)
// Both end with layered stacks (strand::Stack, with its own frame as on the controller): the layers'
// own frames plus laying them over each other.
#define STRAND_SPEC_NAMES
#include "../strand_engine.h"
#include <chrono>
#include <cstdio>
#include <cstring>
#include <map>
#include <string>
#include <vector>
#ifdef STRAND_COUNT_OPS
#include "cfloat.h"
namespace strand_count { Ops g_ops; }
#endif

using namespace strand;
using namespace strand::spec;

struct Look { const char* name; void (*make)(Config&); };
static void pal(Config& c) { for (const char* h : { "FF3500", "0063FF", "48F000", "FF9700", "FFC500" }) c.addColor(h); }
static void wts(Config& c) { for (float w : { 5.0f, 1.0f, 3.0f, 1.0f, 2.0f }) c.addWeight(w); } // uneven: the weighted paths
static void cane(Config& c) { c.addPatternStep("FF0000", 4); c.addPatternStep("FFF3E4", 4); c.setNumber("fadeLen", 2); }
static void dots(Config& c) { c.setFx("spread"); c.addPatternStep("FFCB84", 1); c.addPatternStep("off", 3); }
static void bg3(Config& c) { for (const char* h : { "FF0000", "00FF40", "2040FF" }) c.addBackground(h); }
#define LOOK(nm, body) { nm, [](Config& c) { body; } }
static const Look LOOKS[] = {
    LOOK("spread", c.setFx("spread"); cane(c)),
    LOOK("spread shimmer", c.setFx("spread"); cane(c); c.setNumber("shimmer", 0.5f)),
    LOOK("spread flicker", c.setFx("spread"); c.addPatternStep("FF8000!", 4); c.addPatternStep("off", 1); c.addPatternStep("AF00FF", 2)),
    LOOK("chase", c.setFx("chase"); cane(c); c.setString("dir", "center")),
    LOOK("breathe waves", c.setFx("breathe"); cane(c); c.setNumber("waves", 1)),
    LOOK("heartbeat", c.setFx("heartbeat"); pal(c)),
    LOOK("twinkle", c.setFx("twinkle"); pal(c)),
    LOOK("twinkle weighted", c.setFx("twinkle"); pal(c); wts(c)),
    LOOK("twinkle retro", c.setFx("twinkle"); pal(c); c.setBool("cool", true); c.setNumber("rest", 0.05f)),
    LOOK("twinkle durVar", c.setFx("twinkle"); pal(c); c.setNumber("durVar", 0.5f); c.setNumber("fadeCurve", 2.5f)),
    LOOK("twinkle bursts", c.setFx("twinkle"); pal(c); c.setNumber("burst", 0.1f)),
    LOOK("twinkle bursts w.", c.setFx("twinkle"); pal(c); c.setNumber("burst", 0.1f); wts(c)),
    LOOK("twinkle bursts x10", c.setFx("twinkle"); pal(c); c.setNumber("burst", 0.1f); c.setNumber("burstReach", 10)),
    LOOK("aurora", c.setFx("aurora"); pal(c)),
    LOOK("aurora weighted", c.setFx("aurora"); pal(c); wts(c)),
    LOOK("wicks", c.setFx("wicks"); pal(c)),
    LOOK("wicks weighted", c.setFx("wicks"); pal(c); wts(c)),
    LOOK("candles", c.setFx("candles"); c.addColor("FFF4E4")),
    LOOK("trail", c.setFx("trail"); pal(c)),
    LOOK("burst", c.setFx("burst"); pal(c)),
    LOOK("procession", c.setFx("procession"); pal(c)),
    LOOK("procession shuffle w.", c.setFx("procession"); pal(c); wts(c); c.setBool("shuffle", true); c.setNumber("hold", 0.1f); c.setNumber("fade", 0.1f)),
    LOOK("procession wipe", c.setFx("procession"); pal(c); c.setString("style", "wipe")),
    LOOK("wipe", c.setFx("wipe"); pal(c)),
    LOOK("eyes", c.setFx("eyes"); pal(c)),
    LOOK("snow", c.setFx("snow"); pal(c)),
    LOOK("drip", c.setFx("drip"); pal(c)),
    LOOK("fire", c.setFx("fire"); c.addColor("FF4A00")),
    LOOK("juggle", c.setFx("juggle"); pal(c)),
    LOOK("ripple", c.setFx("ripple"); pal(c)),
    LOOK("dissolve", c.setFx("dissolve"); pal(c)),
    LOOK("balls", c.setFx("balls"); pal(c)),
    LOOK("popcorn", c.setFx("popcorn"); pal(c)),
    LOOK("fireflies", c.setFx("fireflies"); pal(c)),
    LOOK("fireflies swarm", c.setFx("fireflies"); pal(c); c.setNumber("count", 5); c.setNumber("drift", 3)),
    LOOK("wander", c.setFx("wander"); pal(c)),
    LOOK("wander weighted", c.setFx("wander"); pal(c); wts(c)),
    LOOK("embers", c.setFx("embers"); c.addColor("FF4A00")),
    LOOK("embers blaze", c.setFx("embers"); c.addColor("FF4A00"); c.setNumber("rate", 100); c.setNumber("life", 600); c.setNumber("bed", 100)),
    LOOK("rain", c.setFx("rain"); pal(c)),
    LOOK("rain heavy", c.setFx("rain"); pal(c); c.setNumber("rate", 50); c.setNumber("gravity", 0.3f)),
    LOOK("murmuration", c.setFx("murmuration"); pal(c)),
    LOOK("murmuration 30 wide", c.setFx("murmuration"); pal(c); c.setNumber("flocks", 30); c.setNumber("size", 3)),
    LOOK("spread+glints", c.setFx("spread"); cane(c); c.setOverlay("glints")),
    LOOK("spread+glints bursts", c.setFx("spread"); cane(c); c.setOverlay("glints"); c.setNumber("glintBurst", 0.3f)),
    LOOK("spread+thunder", c.setFx("spread"); cane(c); c.setOverlay("thunder"); c.setNumber("every", 1)),
    LOOK("spread+base glow", c.setFx("spread"); c.addPatternStep("FFCB84", 1); c.addPatternStep("off", 3); c.setBase("3B6EFF")),
    // the background layer: over spread (3 of 4 lights dark), alone (every light dark) and behind effects that fill the strand
    LOOK("spread+bg 3 still", dots(c); bg3(c)),
    LOOK("spread+bg 3 drift", dots(c); bg3(c); c.setString("bgMove", "drift")),
    LOOK("spread+bg 1 breathe", dots(c); c.addBackground("3B6EFF"); c.setString("bgMove", "breathe")),
    LOOK("spread+bg 1 aurora", dots(c); c.addBackground("3B6EFF"); c.setString("bgMove", "aurora")),
    LOOK("spread+bg 3 aurora", dots(c); bg3(c); c.setString("bgMove", "aurora")),
    LOOK("none", c.setFx("none")),
    LOOK("none+bg 1 still", c.setFx("none"); c.addBackground("3B6EFF")),
    LOOK("none+bg 3 drift", c.setFx("none"); bg3(c); c.setString("bgMove", "drift")),
    LOOK("none+bg 1 aurora", c.setFx("none"); c.addBackground("3B6EFF"); c.setString("bgMove", "aurora")),
    LOOK("none+bg 3 aurora", c.setFx("none"); bg3(c); c.setString("bgMove", "aurora")),
    LOOK("none+bg 6 aurora", c.setFx("none"); bg3(c); bg3(c); c.setString("bgMove", "aurora")),
    LOOK("twinkle+bg 3 aurora", c.setFx("twinkle"); pal(c); bg3(c); c.setString("bgMove", "aurora")),
    LOOK("wander+bg 3 aurora", c.setFx("wander"); pal(c); bg3(c); c.setString("bgMove", "aurora")),
    LOOK("wander+bg room .4", c.setFx("wander"); pal(c); bg3(c); c.setString("bgMove", "aurora"); c.setNumber("bgRoom", 0.4f)),
    LOOK("wander+base room .4", c.setFx("wander"); pal(c); c.setBase("3B6EFF"); c.setNumber("bgRoom", 0.4f)),
};

// Layered stacks. A range is given for 157 lights and scaled to the strand.
struct LayerDef { void (*make)(Config&); int first, last; float lvl; }; // first < 0: every light
struct StackDef { const char* name; LayerDef layers[spec::LAYER_MAX]; };
#define LAYER(body) [](Config& c) { body; }
#define BLENDS LAYER(c.setFx("blends"); pal(c); for (float p : { 0.1f, 0.3f, 0.5f, 0.7f, 0.9f }) c.addPosition(p); c.setBase("FFCB84"))
#define TWINKLE LAYER(c.setFx("twinkle"); pal(c))
#define TWINKLE2 LAYER(c.setFx("twinkle"); c.addColor("FFFFFF"); c.addColor("9FD0FF"); c.setSpeed(1.7f))
#define FLIES LAYER(c.setFx("fireflies"); c.addColor("D8FF4A"))
#define RED LAYER(c.setFx("solid"); c.addColor("FF0000"))
static const StackDef STACKS[] = {
    { "1: twinkle (as a stack)", { { TWINKLE, -1, 0, 1 } } },
    { "1: blends", { { BLENDS, -1, 0, 1 } } },
    { "2: twinkle over blends", { { BLENDS, -1, 0, 1 }, { TWINKLE2, -1, 0, 1 } } },
    { "2: two twinkles", { { TWINKLE, -1, 0, 1 }, { TWINKLE2, -1, 0, 1 } } },
    { "2: twinkle over wander", { { LAYER(c.setFx("wander"); pal(c)), -1, 0, 1 }, { TWINKLE2, -1, 0, 0.8f } } },
    { "2: fireflies over aurora", { { LAYER(c.setFx("aurora"); pal(c)), -1, 0, 1 }, { FLIES, -1, 0, 1 } } },
    { "3: blends twinkle 1-light", { { BLENDS, -1, 0, 1 }, { TWINKLE2, -1, 0, 1 }, { RED, 121, 121, 1 } } },
    { "3: blends twinkle flies", { { BLENDS, -1, 0, 1 }, { TWINKLE2, -1, 0, 1 }, { FLIES, -1, 0, 1 } } },
    { "3: three twinkles", { { TWINKLE, -1, 0, 1 }, { TWINKLE2, -1, 0, 1 }, { TWINKLE, -1, 0, 0.6f } } },
    { "3: wander twinkle flies", { { LAYER(c.setFx("wander"); pal(c)), -1, 0, 1 }, { TWINKLE2, -1, 0, 1 }, { FLIES, -1, 0, 1 } } },
    { "3: aurora twinkle trail", { { LAYER(c.setFx("aurora"); pal(c)), -1, 0, 1 }, { TWINKLE2, -1, 0, 1 }, { LAYER(c.setFx("trail"); pal(c)), -1, 0, 1 } } },
    { "4: blends tw chase41 1-light", { { BLENDS, -1, 0, 1 }, { TWINKLE2, -1, 0, 1 }, { LAYER(c.setFx("chase"); cane(c)), 40, 80, 1 }, { RED, 121, 121, 1 } } },
    { "4: four twinkles", { { TWINKLE, -1, 0, 1 }, { TWINKLE2, -1, 0, 1 }, { TWINKLE, -1, 0, 0.6f }, { TWINKLE2, -1, 0, 1 } } },
    { "4: wander tw flies trail+gl", { { LAYER(c.setFx("wander"); pal(c)), -1, 0, 1 }, { TWINKLE2, -1, 0, 1 }, { FLIES, -1, 0, 1 }, { LAYER(c.setFx("trail"); pal(c); c.setOverlay("glints")), -1, 0, 1 } } },
};
static void buildStack(Stack& st, const StackDef& d, uint16_t n) {
    st.begin(n);
    for (const LayerDef& l : d.layers) {
        if (!l.make) break;
        Config c; c.clear(); l.make(c);
        const Range r = { l.first * n / 157, l.last * n / 157 };
        st.add(c, l.first < 0 ? 0 : &r, l.first < 0 ? 0 : 1, l.lvl);
    }
    st.prepare(); // its own frame, as on the controller
}

#ifndef STRAND_COUNT_OPS
int main() {
    const uint16_t ns[2] = { 157, 300 };
    FILE* f = fopen("build/bench_host.txt", "w");
    printf("host frame time (%s), us per frame, t advancing at 30 fps\n", "clang -O2");
    printf("  %-22s %10s %10s\n", "look", "n=157", "n=300");
    for (const Look& L : LOOKS) {
        double us[2];
        for (int k = 0; k < 2; k++) {
            Config c; L.make(c);
            Engine e; e.configure(c, ns[k]);
            std::vector<Color> out(ns[k]);
            float t = 0, dt = 1.0f / 30;
            for (int i = 0; i < 60; i++) { t += dt; e.render(t, dt, out.data()); }
            const int frames = 3000;
            auto a = std::chrono::steady_clock::now();
            for (int i = 0; i < frames; i++) { t += dt; e.render(t, dt, out.data()); }
            auto b = std::chrono::steady_clock::now();
            us[k] = std::chrono::duration<double, std::micro>(b - a).count() / frames;
            volatile float sink = out[ns[k] / 2].r; (void)sink;
        }
        printf("  %-22s %10.2f %10.2f\n", L.name, us[0], us[1]);
        if (f) fprintf(f, "%s\t%f\t%f\n", L.name, us[0], us[1]);
    }
    printf("  %-28s %10s %10s\n", "stack (layers: bottom first)", "n=157", "n=300");
    for (const StackDef& D : STACKS) {
        double us[2];
        for (int k = 0; k < 2; k++) {
            Stack st; buildStack(st, D, ns[k]);
            const float dt = 1.0f / 30;
            for (int i = 0; i < 60; i++) st.frame(dt);
            const int frames = 3000;
            auto a = std::chrono::steady_clock::now();
            for (int i = 0; i < frames; i++) st.frame(dt);
            auto b = std::chrono::steady_clock::now();
            us[k] = std::chrono::duration<double, std::micro>(b - a).count() / frames;
            Color mid; st.read(ns[k] / 2, 1, &mid);
            volatile float sink = mid.r; (void)sink;
        }
        printf("  %-28s %10.2f %10.2f\n", D.name, us[0], us[1]);
        if (f) fprintf(f, "%s\t%f\t%f\n", D.name, us[0], us[1]);
    }
    if (f) fclose(f);
    return 0;
}
#else
// ESP8266 (Xtensa LX106, no FPU) soft-float cost model, cycles per call including call overhead.
// From libgcc's hand-written Xtensa ieee754-sf.S (no MUL32_HIGH, no DIV32 on the LX106) and
// published ESP8266 micro-benchmarks (float add/mul ~0.35-0.45 us at 160 MHz). Treat as +-50%.
static const double C_ADD = 55, C_MUL = 65, C_DIV = 200, C_CMP = 25, C_CONV = 35, C_SQRT = 450;
// Everything that isn't float math (integer hashes, loops, loads/stores, flash cache misses),
// scaled from the host time: host M1 Pro ~3.2 GHz at ~4 instructions/cycle, LX106 ~1.3 cycles
// per instruction, minus the float ops already counted above.
static const double HOST_GHZ = 3.2, HOST_IPC = 4.0, ESP_CPI = 1.3;

int main() {
    using strand_count::g_ops;
    std::map<std::string, std::pair<double, double>> host;
    if (FILE* f = fopen("build/bench_host.txt", "r")) {
        char name[64]; double a, b;
        while (fscanf(f, "%63[^\t]\t%lf\t%lf\n", name, &a, &b) == 3) host[name] = { a, b };
        fclose(f);
    }
    const uint16_t ns[2] = { 157, 300 };
    printf("float ops per frame and estimated ESP8266 frame time (ms) at 160 MHz (80 MHz: double it)\n");
    printf("  %-22s %8s %8s %6s %6s %6s %6s | %7s %7s | %7s %7s\n", "look (n=300 counts)", "add", "mul", "div", "cmp", "conv", "sqrt", "ms@157", "fps", "ms@300", "fps");
    for (const Look& L : LOOKS) {
        double ms[2]; strand_count::Ops per300 = {};
        for (int k = 0; k < 2; k++) {
            Config c; L.make(c);
            Engine e; e.configure(c, ns[k]);
            std::vector<Color> out(ns[k]);
            float t = 0, dt = 1.0f / 30;
            for (int i = 0; i < 60; i++) { t += dt; e.render(t, dt, out.data()); }
            g_ops = {};
            const int frames = 300;
            for (int i = 0; i < frames; i++) { t += dt; e.render(t, dt, out.data()); }
            strand_count::Ops o = g_ops;
            double fl = (o.add * C_ADD + o.mul * C_MUL + o.div * C_DIV + o.cmp * C_CMP + o.conv * C_CONV + o.sqrt * C_SQRT) / frames;
            double flOps = (double)(o.add + o.mul + o.div + o.cmp + o.conv + o.sqrt) / frames;
            double hostUs = host.count(L.name) ? (k ? host[L.name].second : host[L.name].first) : 0;
            double other = hostUs * 1e3 * HOST_GHZ * HOST_IPC - flOps * 1.5; // instructions not spent on float ops
            if (other < 0) other = 0;
            ms[k] = (fl + other * ESP_CPI) / 160e6 * 1e3;
            if (k == 1) { per300 = o; }
        }
        auto pf = [](uint64_t x) { return (double)x / 300; };
        printf("  %-22s %8.0f %8.0f %6.0f %6.0f %6.0f %6.1f | %7.2f %7.0f | %7.2f %7.0f\n", L.name, pf(per300.add), pf(per300.mul), pf(per300.div), pf(per300.cmp), pf(per300.conv), pf(per300.sqrt),
               ms[0], 1000 / ms[0], ms[1], 1000 / ms[1]);
    }
    printf("  layered stacks: the layers' own frames and laying them over each other (toRGB8 below comes on top, once)\n");
    printf("  %-28s %8s %8s %6s %6s %6s %6s | %7s %7s | %7s %7s\n", "stack (n=300 counts)", "add", "mul", "div", "cmp", "conv", "sqrt", "ms@157", "fps", "ms@300", "fps");
    for (const StackDef& D : STACKS) {
        double ms[2]; strand_count::Ops per300 = {};
        for (int k = 0; k < 2; k++) {
            Stack st; buildStack(st, D, ns[k]);
            const float dt = 1.0f / 30;
            for (int i = 0; i < 60; i++) st.frame(dt);
            g_ops = {};
            const int frames = 300;
            for (int i = 0; i < frames; i++) st.frame(dt);
            strand_count::Ops o = g_ops;
            double fl = (o.add * C_ADD + o.mul * C_MUL + o.div * C_DIV + o.cmp * C_CMP + o.conv * C_CONV + o.sqrt * C_SQRT) / frames;
            double flOps = (double)(o.add + o.mul + o.div + o.cmp + o.conv + o.sqrt) / frames;
            double hostUs = host.count(D.name) ? (k ? host[D.name].second : host[D.name].first) : 0;
            double other = hostUs * 1e3 * HOST_GHZ * HOST_IPC - flOps * 1.5;
            if (other < 0) other = 0;
            ms[k] = (fl + other * ESP_CPI) / 160e6 * 1e3;
            if (k == 1) per300 = o;
        }
        auto pf = [](uint64_t x) { return (double)x / 300; };
        printf("  %-28s %8.0f %8.0f %6.0f %6.0f %6.0f %6.1f | %7.2f %7.0f | %7.2f %7.0f\n", D.name, pf(per300.add), pf(per300.mul), pf(per300.div), pf(per300.cmp), pf(per300.conv), pf(per300.sqrt),
               ms[0], 1000 / ms[0], ms[1], 1000 / ms[1]);
    }
    // toRGB8: per channel one float multiply for brightness (skipped at 1) and an 8-step integer search
    printf("  toRGB8 (linear -> bytes): ~%d cycles/light with brightness, ~%d at full -> %.2f / %.2f ms at 300\n", 400, 210, 400.0 * 300 / 160e6 * 1e3, 210.0 * 300 / 160e6 * 1e3);
    return 0;
}
#endif
