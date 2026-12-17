// Strand effects engine: a C++ port of design/review/fx.js for the controller firmware.
//
// Self-contained (no Arduino, WLED or STL), float only, no exceptions or RTTI. It builds with
// clang++ on the Mac for host tests and with the ESP8266 toolchain.
//
// Typical use from a WLED usermod:
//   static strand::Config cfg;   // ~1 KB: keep it static, not on the 4 KB ESP8266 stack
//   cfg.clear(); cfg.setFx("twinkle"); cfg.addColor("FF3500"); cfg.setNumber("density", .6f); ...
//   engine.configure(cfg, 157);                 // once per look change: allocates all state here
//   engine.render(t, dt, buf);                  // every frame: no allocation
//   strand::toRGB8(buf, 157, bri, rgb);         // linear light -> bytes, same curve as fx.js toS()
//
// A look can also be a stack of up to 4 layers, each a whole look on some of the lights: see
// strand::Stack below, which owns one Engine per layer (on the heap) and plays a plain look as a
// stack of one. The usermod uses only Stack.
//
// Times are seconds, already multiplied by the look's speed (fx.js: dt = frame time * speed,
// t = sum of dt). t is a float, so keep it small: restart it from 0 when the look changes or the
// lights turn on. At t = 1 day float t has ~8 ms resolution and motion starts to step.
#pragma once
#include <stdint.h>
#include <stddef.h>
#include "strand_spec.h"

namespace strand {

// Linear light, 0..1 per channel (sums can go above 1; toRGB8 clamps).
struct Color { float r, g, b; };

static const uint16_t STRAND_MAX_LEDS = 1000;    // configure() clamps n to this
static const uint8_t STRAND_MAX_COLORS = 16;     // palette (C)
static const uint8_t STRAND_MAX_STEPS = 32;      // pattern steps (seq)
static const uint8_t STRAND_MAX_GLINT = 8;       // glint colors (o.glint)
static const uint8_t STRAND_MAX_BG = spec::BG_MAX; // background colors (bg)
static const uint16_t STRAND_MAX_PATTERN = 1024; // lights in one repeat of an expanded pattern (chase); longer is cut

// Color flags
enum : uint8_t { COLOR_FLICKER = 1, COLOR_OFF = 2 };

// Parses an fx.js color: "FF3500", "#ff3500", "CEDAFF*0.55" (dim level), "FF8000!" (flicker),
// "FF8000*0.5!" or "off". Output is linear light (hex / 255) ^ 2.2 times the dim level.
bool parseColor(const char* s, Color& out, uint8_t& flags);

// Your own pictures (Picture's pattern "photo"): where the engine reads them from. The controller keeps
// each in its file system as /pic-<id>.rgb (id: 8 lowercase hex digits):
//   "SPC1", the width and height as uint16 little-endian, then height rows of width x 3 bytes, RGB as
//   sRGB like hex colors, the top row first (PIC_HEADER + w * h * 3 bytes in all).
// The engine never loads a whole picture: it keeps the file open (one handle a layer that plays one) and
// reads just the two rows it blends, as the picture moves on to them (2 x w x 3 bytes, w <= 300).
struct PicFiles {
    // Opens the picture with this id for reading: a handle (not null) and the file's size in bytes, or null when there is none.
    void* (*open)(const char* id, uint32_t* size);
    // Reads len bytes at byte pos of the file into buf. False when they could not all be read.
    bool (*read)(void* file, uint32_t pos, uint8_t* buf, uint32_t len);
    void (*close)(void* file);
};
static const uint32_t PIC_HEADER = 8;
// Where every engine reads pictures from; null (the start) for nowhere, and photo looks play dark. Set it
// before configuring looks; engines that have a picture open keep the functions they opened it with.
void setPicFiles(const PicFiles* files);

// One look, as the review page stores it:
// {"fx":"twinkle","over":"","C":["FF3500"],"seq":[["FF0000",4],["off",1]],"bg":["0A1A40","102040"],"o":{...}}
// ("base":"0A1A40", the one background color older looks have, still works: it is bg with one color.)
// Walk the JSON with ArduinoJson and call the setters; anything not set gets the fx.js default.
struct Config {
    uint8_t fx;   // spec::Fx
    uint8_t over; // spec::Over
    float val[spec::K_COUNT];                  // explicit values; only those with isSet bits count
    uint8_t isSet[(spec::K_COUNT + 7) / 8];
    Color C[STRAND_MAX_COLORS];       uint8_t cFlags[STRAND_MAX_COLORS];   uint8_t nC;     // "C"
    Color seqC[STRAND_MAX_STEPS];     uint8_t seqFlags[STRAND_MAX_STEPS];  uint16_t seqN[STRAND_MAX_STEPS]; uint8_t nSeq; // "seq"
    Color base;                uint8_t baseFlags;            bool hasBase;   // "base"
    Color bg[STRAND_MAX_BG];          uint8_t nBg;                                  // "bg" (wins over "base")
    Color glint[STRAND_MAX_GLINT];    uint8_t nGlint;                               // "o.glint" (glints overlay colors)
    float w[STRAND_MAX_COLORS];       uint8_t nW;                                   // "o.w" (palette color weights)
    float pos[STRAND_MAX_COLORS];     uint8_t nPos;                                 // "pos" (palette color positions: static, blends)
    float speed;                                                                    // "speed": the look's own speed (1 when missing)
    char img[9]; uint16_t imgW, imgH;                                               // "img": Picture's own picture (id "" when none)

    Config() { clear(); }
    void clear(); // fx "none", no overlay, nothing set

    // Top-level fields. False for an unknown name (the config is left unchanged).
    bool setFx(const char* name);             // "fx"
    bool setOverlay(const char* name);        // "over": "", "glints" or "thunder"
    bool addColor(const char* hex);           // each entry of "C"
    bool addPatternStep(const char* hex, float count); // each [hex, count] of "seq"
    bool setBase(const char* hex);            // "base" (skip it when null)
    // Each entry of "bg": the background colors, up to STRAND_MAX_BG. "off" entries are skipped (true);
    // false for bad hex or when the list is full.
    bool addBackground(const char* hex);

    // Entries of "o", by fx.js key. Numbers for ranges, bools for checks, strings for selects.
    // False for an unknown key, a NaN, or (setString) an option fx.js doesn't have anywhere.
    bool setNumber(const char* key, float v);
    bool setBool(const char* key, bool v);
    bool setString(const char* key, const char* v);
    bool addGlintColor(const char* hex);      // each entry of "o.glint"
    // Each entry of "o.w": one weight per palette color (how often it shows up). fx.js uses them only
    // when there is one per color and they are uneven; NaN, 0 and negatives count as 0.001 (fx.js
    // Math.max(1e-3, +x || 0)). False only when the list is full.
    bool addWeight(float w);
    // Each entry of "pos": one 0..1 position per palette color, for the effects that read the palette
    // as a table (static and blends). Used only when there is one per color; otherwise the colors are
    // spaced evenly. NaN counts as 0. False only when the list is full.
    bool addPosition(float p);
    // "speed": how fast the look's clock runs. The caller still multiplies t and dt by it (Stack does);
    // the engine reads it only for blends, whose softness is in real time. Anything not above 0 is 1.
    void setSpeed(float s) { speed = s > 0.0f ? s : 1.0f; }
    // "img": {"id": "0a1b2c3d", "w": 40, "h": 120}, the look's own picture for Picture's pattern "photo"
    // (its pixels are in the file /pic-<id>.rgb, see PicFiles). False (and no picture) unless the id is 8
    // lowercase hex digits and 1 <= w <= spec::PHOTO_W_MAX, 1 <= h <= spec::PHOTO_H_MAX.
    bool setImage(const char* id, int32_t w, int32_t h);

    // By id (spec::K_*), for code that already knows the key.
    void set(uint8_t key, float v);
    bool has(uint8_t key) const { return (isSet[key >> 3] >> (key & 7)) & 1; }
    // The value the engine will use: explicit (clamped to the effect's range) or the fx.js default
    // for this fx/overlay, else the fx.js `??` fallback, else 0. Selects are spec::Opt ids.
    float get(uint8_t key) const;
};

class Engine {
public:
    Engine();
    ~Engine();
    // An engine on the heap (Stack keeps its layers' engines there). Null when memory ran out.
    static Engine* create();
    static void destroy(Engine* e);
    // Compiles the look for n lights (fx.js compile + buildPattern), allocates all effect state
    // once and resets it. Returns false (and renders dark) if memory ran out. n is clamped to STRAND_MAX_LEDS.
    bool configure(const Config& cfg, uint16_t n);
    // One frame into out[0..n): fx.js render() without the final brightness multiply.
    void render(float t, float dt, Color* out);
    // The PRNG that stands in for Math.random (xorshift32). Seeded once at construction;
    // configure() does not reseed.
    void seed(uint32_t s) { rng_ = s ? s : 0x9E3779B9u; }
    uint16_t size() const { return n_; }
    size_t stateBytes() const { return memBytes_ + lookBytes_; } // heap allocated by the last configure()

    // Internal types, public only so the implementation's helpers can name them.
    struct Particle;
    struct Eye;
    struct Drop;
    struct GlintBurst;
    struct Flash;
    struct Firefly;
    struct Mote;

private:
    Engine(const Engine&);
    Engine& operator=(const Engine&);
    void release();
    void* carve(size_t bytes);
    uint32_t rnd32();
    float rnd();
    uint32_t rndIdx(uint32_t m);
    float rndFloorMul(float x);
    uint8_t pickH(uint32_t h) const;  // fx.js pickI(o, h / 2^32), weighted
    uint8_t rndPick();                // fx.js pickI(o, Math.random())
    uint8_t seqI(int32_t j) const;    // fx.js seqI(o, j)
    uint8_t pickNotH(uint32_t h, uint8_t ex) const; // fx.js pickNot(o, h / 2^32, ex)
    uint64_t weightInt(uint8_t i) const;            // color i's weight as an integer (configure)

    // effects (see fx.js FX / OVER)
    void fxSpread(float t, float dt, Color* v);
    void fxChase(float t, Color* v);
    void fxBreathe(float t, Color* v);
    void fxHeartbeat(float t, Color* v);
    void fxTwinkle(float t, Color* v);
    void twinkle(float t, Color* v, int n);
    void fxAurora(float t, Color* v);
    void fxWicks(float t, float dt, Color* v);
    void fxCandles(float t, float dt, Color* v);
    void fxTrail(float t, float dt, Color* v);
    void fxBurst(float t, float dt, Color* v);
    void fxProcession(float t, Color* v);
    void fxWipe(float t, float dt, Color* v);
    void fxEyes(float t, float dt, Color* v);
    void fxSnow(float t, float dt, Color* v);
    void fxDrip(float t, Color* v);
    void fxFire(float dt, Color* v);
    void fxJuggle(float t, float dt, Color* v);
    void fxRipple(float t, float dt, Color* v);
    void fxDissolve(float t, Color* v);
    void fxBalls(float t, Color* v);
    void fxPopcorn(float dt, Color* v);
    void fxFireflies(float dt, Color* v);
    void fxWander(float dt, Color* v);
    void fxEmbers(float dt, Color* v);
    void fxRain(float dt, Color* v);
    void fxMurmuration(float dt, Color* v);
    void fxSolid(Color* v);
    void fxImage(Color* v);
    void fxGradient(float dt, Color* v);
    void fxBlends(float t, float dt, Color* v);
    // effects in files of their own (strand_fx_*.inc); the newer ones keep their state in xs_, <name>Bytes() long
    void fxBloom(float t, float dt, Color* v);
    void fxRblends(float t, float dt, Color* v);
    void fxPicture(float t, float dt, Color* v);
    void fxWblends(float t, float dt, Color* v);
    size_t bloomBytes() const;
    size_t rblendsBytes() const;
    size_t pictureBytes(const Config& cfg) const;
    void photoInit(const Config& cfg);
    void photoOpen();
    void photoClose();
    bool photoRow(uint8_t slot, int32_t row);
    void fxPhoto(float t, Color* v);
    size_t wblendsBytes() const;
    size_t trailBytes() const;
    size_t eyesBytes() const;
    size_t wanderBytes() const;
    void wblendsEntry(uint32_t i, float r, float g, float b);
    void overGlints(float t, float dt, Color* v);
    void overThunder(float t, Color* v);
    void background(float t, Color* v);
    const float* flame(float t, float dt);

    // compiled look. The engine object is kept small (a stack has one per layer): the settings that are
    // not 0, the palette, the glint and background colors and the weights live in one small heap block
    // (look_), each as long as this look needs.
    uint8_t fx_, over_;
    uint16_t n_;
    uint8_t* look_;
    float* o_; uint8_t oi_[spec::K_COUNT]; // setting k is o_[oi_[k]]; o_[0] is 0, for every setting at 0
    Color* C_; uint8_t* cFlags_; uint8_t nC_;
    Color* G_; uint8_t nG_;
    // palette weights (fx.js o.cw, o.cwT, o.cyc): only when uneven; even weights take the plain paths
    float* w_; bool cw_; float cwT_; int16_t cwExp_; // w_: only when the look gives one per color. cwExp_: the largest weight's exponent (weightInt)
    uint32_t* cwThr_;               // pickI as thresholds on a 32-bit hash, nC_ - 1 of them (heap, effects that pick)
    uint8_t* cyc_; uint16_t nCyc_;  // seqI's cycle (heap, effects that run through the palette in order)
    Color* bg_; uint8_t nBg_; // background colors (fx.js o.bg): cfg.bg, else cfg.base
    bool ok_;
    uint32_t rng_;
    uint32_t frame_;

    // the single per-configure allocation, carved into the pointers below
    uint8_t* mem_; size_t memBytes_, memUsed_, lookBytes_;

    // pattern (o.pat: chase, breathe, heartbeat); for spread, its groups' colors and flags (nGroups_ of them)
    Color* pat_; uint8_t* patFlags_; uint16_t patLen_, patStored_; bool patFlicker_;
    uint8_t nGroups_;
    // spread's runs (fx.js patRuns): where each starts in the repeat (runL_ lights) and its group (255: dark)
    uint32_t* runA_; uint8_t* runG_; uint16_t nRuns_; uint32_t runL_;

    // flame (wicks, candles, flickering spread colors)
    float* fv_; uint16_t* ft_; float* fn_; float gm_, gt_; bool hasGt_;

    // twinkle
    uint8_t* own_;
    uint16_t twN_; uint64_t thrWild_, thrOn_, thrBurst_;

    // trail / juggle
    uint16_t* tb_; float* jb_;

    // lists (burst, eyes, drip, ripple, popcorn, rain, glint bursts, thunder flashes)
    Particle* parts_; uint16_t nParts_, capParts_;
    Eye* eyes_; uint16_t nEyes_, capEyes_;
    Drop* drops_; uint16_t nDrops_, capDrops_;
    float* splash_; uint16_t nSplash_, capSplash_;
    float nx_; bool hasNx_; uint32_t dripK_;

    // snow
    float* flakes_; uint16_t nFlakes_; bool flakesInit_; uint32_t flakeSalt_; float snowGt_, snowGd_; bool snowHasGt_;

    // fire
    float* heat_; uint16_t heatM_; float acc_;

    // fireflies
    Firefly* ff_;

    // wander
    float wShF_; uint8_t wShI_; bool wInit_, w0_;

    // embers (sparks) and murmuration (flocks)
    Mote* motes_; uint16_t nMotes_, capMotes_; bool motesInit_;
    uint16_t* eBed_; uint16_t eBedN_; float eAcc_, mAcc_;

    // rain (drops in parts_)
    uint16_t* rb_; uint8_t* rc_; float rPl_; uint16_t rPool_; uint8_t rPc_;

    // procession shuffle: the last step worked out (s.pk) and its color (s.pi)
    int32_t prK_; uint8_t prI_; bool prHas_;

    // wipe (stack)
    float stX_; uint16_t stH_; uint32_t stK_;

    // glints
    uint16_t* gl_; uint8_t* glc_; GlintBurst* gb_; uint16_t nGb_, capGb_;

    // thunder
    Flash* fl_; uint8_t nFl_; float thNx_; bool thHasNx_;

    // simple effects. img_: gradient and static keep each light's color, blends the palette table's 256,
    // as screen bytes (3 each). bl_: blends' eased colors, screen values * 256 (its shift is wander's wSh*_).
    uint8_t* img_; uint16_t* bl_; float spd_;
    float gx_; // gradient: how far it has slid, within one pass

    // the newer effects' state (bloom, rblends, picture, wblends): one block, laid out by the effect
    uint8_t* xs_;
};

// A range of lights, first..last, 0-based and inclusive ([121, 121] is one light). Either order.
struct Range { int32_t first, last; };

// A look as a stack of layers (fx.js renderLayers). Each layer is a whole look on the lights its
// ranges cover, with its own brightness and its own clock; a plain look is a stack of one layer on
// every light. A layer's effect runs as if its lights were a strand of their own: with m lights it is
// configured for m, and its light k lands on the k-th covered light, counting up the strand.
//
//   static strand::Stack stack;                  // ~300 bytes; everything else is on the heap
//   stack.begin(157, budget);                    // drops the old stack
//   for each layer, bottom first: fill a Config (cfg.setSpeed(...) too) and
//     stack.add(cfg, ranges, nRanges, lvl);      // false: it did not fit; it and the layers above it are left out
//   stack.prepare();                             // takes the frame's memory (else the first frame does)
//   stack.frame(dt);                             // every frame, dt in real seconds: no allocation
//   stack.rgb8(i, count, bri, rgb);              // the frame as bytes, all of it or a piece at a time
// The stack keeps the frame itself, in the least memory that will do. A caller with a float buffer
// of its own can use render(dt, buf) instead of frame() and rgb8().
//
// Compositing, in linear light, from black: for each layer from the bottom and each light it
// covers, with p = the layer's light * lvl: cover = min(1, max(p.r, p.g, p.b) * 1.5),
// out = out * (1 - cover) + p. Lights no layer covers stay black.
//
// Memory. Per layer, taken in add(): an Engine object, its look and its effect state (none for a layer
// that covers no light, or a solid color with no overlay: those cost nothing). For the frame, taken
// once in prepare() or the first frame, the smaller of
//   plain    the frame as floats, 12 bytes a light, and a scratch buffer of 12 bytes a light as long
//            as the longest layer that cannot draw straight into the frame (every layer except a
//            bottom layer whose lights are one run): a plain look, or small layers over a big one
//   compact  the frame as 16-bit floats, 6 bytes a light (finer than the lights' own 8 bits at every
//            level), and a scratch as long as the longest layer: big layers over each other
// except when only one layer has an effect (the others are solid colors) and it does not draw straight
// into the frame: then there is no frame, only that layer's scratch, and each light is laid together
// from it and the solid layers as it is read (the same light, bit for bit, as a plain frame holds).
// With render() into the caller's buffer it is the plain scratch alone.
class Stack {
public:
    Stack();
    ~Stack();
    // Starts a new stack for n lights and frees the old one. budget is the most heap (bytes, as
    // stateBytes() counts it: layers and frame) the stack may take, 0 for no limit. The bottom layer
    // is held to bottomBudget instead (0: it is always tried, whatever the budget, as a plain look
    // always was); one that passes it is left out, and so is every layer above it. callerFrame: the
    // frames will go to the caller's buffer with render(), so no frame memory is counted (only the scratch).
    void begin(uint16_t n, size_t budget = 0, bool callerFrame = false, size_t bottomBudget = 0);
    // The next layer up. at/nAt: the lights it covers (nAt 0 = every light; only the first
    // spec::AT_MAX are read; they are clamped to the strand, merged and sorted; ranges that all miss
    // the strand leave a layer that covers nothing). lvl: its brightness, 0..1 (NaN = 1). Its speed is cfg.speed.
    // False when it does not fit (memory, the budget, or more than spec::LAYER_MAX layers): then
    // this layer and every later one are left out, and the stack plays the layers below.
    bool add(const Config& cfg, const Range* at, uint8_t nAt, float lvl);
    // Takes the frame's memory now. If there is not enough, layers are dropped from the top until
    // there is (layers() tells). False: not even an empty frame fits, and nothing plays.
    bool prepare();
    // One frame, kept in the stack. dt is real seconds since the last frame; each layer's clock moves
    // at its own speed and starts over after a day (see the note on float t above).
    void frame(float dt);
    // The same with the layers' clocks given: t[k] and dt[k] are layer k's own effect time.
    void frameAt(const float* t, const float* dt);
    // The last frame: lights first..first+count-1 as linear light, or as bytes (toRGB8). Dark if there is none.
    void read(uint16_t first, uint16_t count, Color* out) const;
    void rgb8(uint16_t first, uint16_t count, float bri, uint8_t* rgb) const;
    // One frame into the caller's out[0..n) instead (the stack then keeps no frame of its own).
    void render(float dt, Color* out);
    void renderAt(const float* t, const float* dt, Color* out);
    void restart();                                  // every layer's clock back to 0
    uint8_t layers() const { return nL_; }           // layers playing
    uint8_t asked() const { return asked_; }         // add() calls since begin()
    uint16_t size() const { return n_; }
    uint16_t lights(uint8_t layer) const { return layer < nL_ ? L_[layer].m : 0; }
    size_t stateBytes() const;                       // heap the stack holds: layers and frame (taken, or still to take)
    size_t layerBytes(uint8_t layer) const;          // one layer's engine, look and state
    size_t frameBytes() const;                       // the frame and scratch (taken, or still to take)
    bool compact() const;                            // the frame is (or will be) kept as 16-bit floats
    void seed(uint8_t layer, uint32_t s);            // that layer's random numbers (tests)
    static size_t engineBytes() { return sizeof(Engine); }

private:
    Stack(const Stack&);
    Stack& operator=(const Stack&);
    void release();
    void freeFrame();
    bool take(bool own);
    void plan(bool own, uint16_t& scratchN, bool& compact, bool& lazy) const;
    Color lazyLight(uint32_t i) const;
    void advance(float dt, float* t, float* d);
    void drawPlain(const float* t, const float* dt, Color* out);
    struct Layer {
        Engine* eng;                      // null: a solid color (see solid), or nothing to draw
        Color solid;                      // the color of a solid layer, times lvl
        float lvl, speed, t;
        uint16_t at[spec::AT_MAX][2];     // its lights: first, last of each run, ascending
        uint16_t m;                       // how many lights that is
        uint8_t nAt;
        bool direct;                      // a bottom layer on one run: draws straight into a float frame
    };
    Layer L_[spec::LAYER_MAX];
    Color* scratch_;                      // a layer's own frame before it is laid over the others
    Color* own_;                          // the stack's frame, plain
    uint16_t* acc_;                       // the stack's frame, compact: 3 half floats a light
    uint16_t scratchN_;
    size_t budget_, bottom_;
    uint16_t n_;
    uint8_t nL_, asked_;
    uint8_t mode_;                        // frame memory taken: 0 none, 1 for render() (scratch), 2 plain, 3 compact, 4 lazy (scratch only)
    bool stopped_, callerFrame_;
};

// Linear light -> output bytes, exactly fx.js toS(min(1, x * bri)): round(255 * x ^ (1 / 2.2)).
// Table driven (255 thresholds in flash), no pow. rgb gets 3 bytes per light.
void toRGB8(const Color* in, uint16_t n, float bri, uint8_t* rgb);
uint8_t toS(float x);

} // namespace strand
