// Strand effects for the controller: plays looks designed in the Strand app (and its review page)
// on the controller itself, so nothing has to stream from a phone.
//
// The app sends a look inside the normal JSON state, as one look
//   {"strand":{"fx":"twinkle","C":[...],"bg":[...],"o":{...},"speed":0.56}}
// or as a stack of up to 4 layers, bottom first, each a look of its own plus the lights it covers
// ("at", missing = every light), its level ("lvl") and its own speed:
//   {"strand":{"layers":[{"fx":"blends",...},{"fx":"twinkle",...,"at":[[0,40],[121,121]],"lvl":0.8,"speed":1.5}]}}
// It is also reported back in /json/state, so presets saved from any UI carry the look with them,
// and it is kept in /strand.json so it survives a restart.
//
// Memory (ESP8266): the look is kept as its JSON text only. The layers are built from that text in
// the effect's own frame, when the shared JSON buffer is free, so the settings of four layers never
// have to be in memory at once (one strand::Config, ~1.5 KB, is on the heap only while building).
// The stack keeps the frame too, in the least memory that will do. Layers are added from the bottom
// while they and the frame fit in the free heap less STRAND_HEAP_RESERVE; the ones that do not fit are
// left out, and /json/info says how many are playing ("layers") of how many the look has ("of").
// What is free at that moment can be less than usual (a web request being answered holds a few KB),
// so a look that did not fit whole is built again a little later, STRAND_REFIT_TRIES times at most
// and only when more is free than there was; /json/info says "wait" until that is settled.
//
// Triggers: looks that something outside the app switches on by opening an address on the controller,
//   http://<controller>/trigger/<id>            plays trigger <id> for as long as it says, then goes back
//   http://<controller>/trigger/<id>?seconds=20 for 20 s this time (0 = until something changes the lights)
//   http://<controller>/trigger/<id>?color=00FF00  with this color in its top layer this time
//   http://<controller>/trigger/back            ends the trigger that is playing
// The app stores up to STRAND_TRIGGERS of them through the JSON state:
//   {"strand":{"trig":{"set":{"id":"doorbell","rev":123,"secs":5,"keep":true,"lock":true,"bri":128,"off":true,"look":{...}}}}}
//   {"strand":{"trig":{"del":"doorbell"}}}   {"strand":{"trig":{"key":"abc"}}}   (key "" = no key asked)
// Each is kept in its own file (/st<slot>.json) and read when it fires, so they cost no memory until then.
// What the lights go back to is the saved look (/strand.json) with the on/off and brightness they had.
// A look, on/off or brightness set from outside while a trigger plays becomes what "back" means.
#include "wled.h"
#include "engine/strand_engine.h"

#define STRAND_ENGINE_VERSION 4     // reported as strand.v in /json/info; the app reads it to know what a controller can play

// Heap that stays free for the rest of the firmware when layers are added. Below MIN_HEAP_SIZE the
// firmware's own allocations start to fail, and after 15 s under MIN_HEAP_SIZE - 1 KB it stops every
// effect; the 512 on top is for the allocator's own bytes and what a web request holds for a moment.
#ifndef STRAND_HEAP_RESERVE
#define STRAND_HEAP_RESERVE (MIN_HEAP_SIZE + 512)
#endif
// Longest look (as JSON text) that is taken. The text stays on the heap, and it has to fit the
// firmware's JSON buffer again when the layers are built from it.
#ifndef STRAND_MAX_LOOK_JSON
#define STRAND_MAX_LOOK_JSON 4096
#endif
#define STRAND_BUILD_SETTLE_MS 150  // a new look is built this long after it arrived, once the request that brought it has given its memory back
#define STRAND_REFIT_TRIES 3        // times a look whose layers did not all fit is looked at again
#define STRAND_REFIT_MS 1200        // the first time this long after it was built, then twice as long each time
#define STRAND_REFIT_GAIN 768       // it is built again only when this much more is free than there was

static strand::Stack stack;           // the layers being played and their frame (small: all of it is on the heap)
static bool haveLook = false;
static bool needBuild = true;         // lookJson has not been turned into layers (for this strand length) yet
static bool played = false;           // this look's layers have been built at least once
static uint32_t buildAt = 0;          // not before this time (millis); 0 = as soon as possible
static uint8_t refitLeft = 0;         // times left to look again at a look that did not fit whole
static uint32_t refitAt = 0;          // when to look next (millis); 0 = not waiting to
static bool refitting = false;        // the build that is due is one of those, not a new look
static size_t refitFree = 0;          // what was free for the layers when they were last built
static uint32_t lastMs = 0;
static uint8_t strandFx = 255;
static String lookJson;               // the current look as received, for state reports, saving and building the layers
static uint32_t saveAt = 0;           // when to write /strand.json (debounced, and only once a look has played safely)
static uint32_t renderUs = 0;         // last frame's render time, reported in /json/info

static const char LOOK_FILE[] PROGMEM = "/strand.json";
// Resume after a power cut: whether a Strand look was playing, on/off and brightness, as "active on bri".
// Written 30 s after a change (flash wear), read once start-up (and any start-up preset) is done.
static const char BOOT_FILE[] PROGMEM = "/strand-boot.txt";
static bool bootDone = false;
static uint32_t snapAt = 0, bootSaveAt = 0;
static int16_t written[3] = { -1, -1, -1 }; // what BOOT_FILE holds
static const char _data_FX_MODE_STRAND[] PROGMEM = "Strand@;;;01";

// ---- triggers ----
#define STRAND_TRIGGERS 8
#define STRAND_TRIGGER_VERSION 1    // reported as strand.trig.v
#define STRAND_TRIG_ID_MAX 24
static const char TRIG_INDEX[] PROGMEM = "/strand-trigs.txt";   // "k <key or ->" then "<slot> <rev> <id>" a line
struct TrigSlot { char id[STRAND_TRIG_ID_MAX + 1]; uint32_t rev; bool used; bool removeFile; };
static TrigSlot trigs[STRAND_TRIGGERS];
static char trigKey[17] = "";
static bool trigIndexDirty = false;
// asked for by a web request or the JSON state, done in loop()
static String pendSet;                // a trigger to store, as its JSON text
static char pendSetId[STRAND_TRIG_ID_MAX + 1] = "";
static uint32_t pendSetRev = 0;
static volatile int8_t pendFire = -1; // slot to fire
static volatile bool pendBack = false;
static int32_t pendSecs = -1;         // ?seconds= of the request, -1 = the trigger's own
static int32_t pendColor = -1;        // ?color= of the request, -1 = the trigger's own
// the trigger that is playing
static bool trigOn = false;
static char trigName[STRAND_TRIG_ID_MAX + 1] = "";
static uint32_t trigEnd = 0;          // millis when it ends; 0 = stays until something changes the lights
static bool trigLock = false;         // the app keeps scheduled times from changing it
// what the lights go back to
static bool baseStrand = false;       // a Strand look was playing (it is in LOOK_FILE)
static uint8_t baseMode = 0;          // the main segment's effect otherwise
static uint8_t baseBri = 128;
static bool baseOn = true;
static bool selfChange = false;       // the state change in progress is a trigger's own

// Fills cfg from a look object (a whole v3 look, or one layer of a stack). Unknown keys are ignored,
// so older firmware plays newer looks as closely as it can.
static void readLook(JsonObject s, strand::Config& cfg) {
  cfg.clear();
  cfg.setFx(s["fx"] | "twinkle");
  cfg.setOverlay(s["over"] | "");
  for (JsonVariant c : s["C"].as<JsonArray>()) if (c.is<const char*>()) cfg.addColor(c.as<const char*>());
  for (JsonVariant st : s["seq"].as<JsonArray>()) {
    JsonArray a = st.as<JsonArray>();
    if (a.size() >= 2) cfg.addPatternStep(a[0] | "off", a[1] | 1.f);
  }
  if (s["base"].is<const char*>()) cfg.setBase(s["base"].as<const char*>());
  // background colors (they win over base)
  for (JsonVariant c : s["bg"].as<JsonArray>()) if (c.is<const char*>()) cfg.addBackground(c.as<const char*>());
  // where each color sits along the palette, 0..1 (solid, gradient, static and blends)
  for (JsonVariant p : s["pos"].as<JsonArray>()) cfg.addPosition(p.is<float>() ? p.as<float>() : 0.f);
  for (JsonPair kv : s["o"].as<JsonObject>()) {
    const char* k = kv.key().c_str();
    JsonVariant v = kv.value();
    if (v.is<bool>()) cfg.setBool(k, v.as<bool>());
    else if (v.is<float>()) cfg.setNumber(k, v.as<float>());
    else if (v.is<const char*>()) cfg.setString(k, v.as<const char*>());
    else if (v.is<JsonArray>()) {
      if (!strcmp(k, "glint")) { for (JsonVariant g : v.as<JsonArray>()) if (g.is<const char*>()) cfg.addGlintColor(g.as<const char*>()); }
      else if (!strcmp(k, "w")) { for (JsonVariant w : v.as<JsonArray>()) cfg.addWeight(w.is<float>() ? w.as<float>() : 0.f); } // non-numbers count as 0, as in fx.js (the engine floors it at 0.001)
    }
  }
  cfg.setSpeed(s["speed"] | 1.f);     // each layer runs on its own clock; 0 and below count as 1
}

// Adds one layer: the look, the lights it covers and its level.
static void addLayer(JsonObject s, strand::Config& cfg) {
  readLook(s, cfg);
  strand::Range at[strand::spec::AT_MAX];
  uint8_t nAt = 0, seen = 0;
  for (JsonVariant r : s["at"].as<JsonArray>()) {
    if (seen++ >= strand::spec::AT_MAX) break;    // only the first ones count, usable or not
    JsonArray a = r.as<JsonArray>();
    if (a.size() < 2 || !a[0].is<float>() || !a[1].is<float>()) continue;
    const float first = a[0].as<float>(), last = a[1].as<float>();
    // far outside the strand is as good as just outside (and stays an int)
    at[nAt].first = first < -30000.f ? -30000 : first > 30000.f ? 30000 : (int32_t)first;
    at[nAt].last = last < -30000.f ? -30000 : last > 30000.f ? 30000 : (int32_t)last;
    nAt++;
  }
  // an "at" with nothing usable in it covers no light (fx.js layerLights); a missing or empty one covers them all
  if (seen && !nAt) { at[0].first = at[0].last = -1; nAt = 1; }
  float lvl = 1.f;
  if (s["lvl"].is<float>()) lvl = s["lvl"].as<float>();
  stack.add(cfg, at, nAt, lvl);
}

// Turns lookJson into the layers for n lights. False: the JSON buffer is in use, try again next frame
// (whatever was playing keeps playing). True: done, with as many layers as fit, possibly none.
static bool buildStack(uint16_t n) {
  if (jsonBufferLock) return false;               // a request is being answered: don't wait for it inside a frame
  if (!requestJSONBufferLock(JSON_LOCK_UNKNOWN)) return false;
  stack.begin(n);                                 // gives the old layers and their frame back first
  strand::Config* cfg = (strand::Config*)malloc(sizeof(strand::Config));
  if (cfg && !deserializeJson(*pDoc, lookJson)) { // the text stays as it is: strings are copied into the buffer
    // what the layers and the frame may take: what is free now (plus cfg, which goes back when this is done)
    // less the reserve. The bottom layer is taken whatever this says, so a plain look plays as it always did.
    const size_t freeNow = getFreeHeapSize() + sizeof(strand::Config);
    refitFree = freeNow;
    stack.begin(n, freeNow > STRAND_HEAP_RESERVE ? freeNow - STRAND_HEAP_RESERVE : 1);
    JsonObject root = pDoc->as<JsonObject>();
    JsonArray layers = root["layers"].as<JsonArray>();
    if (layers.isNull()) addLayer(root, *cfg);
    else {
      uint8_t seen = 0;
      for (JsonVariant l : layers) {
        if (seen++ >= 2 * strand::spec::LAYER_MAX) break;   // the ones past the fourth are only counted
        if (l.is<JsonObject>()) addLayer(l.as<JsonObject>(), *cfg);
      }
    }
  }
  free(cfg);
  stack.prepare();                                // the frame's memory, now: a layer that leaves no room for it goes
  releaseJSONBufferLock();
  return true;
}

// Sets when a look whose layers did not all fit is looked at again, if it still may be.
static void scheduleRefit() {
  if (!refitLeft) { refitAt = 0; return; }
  refitAt = millis() + ((uint32_t)STRAND_REFIT_MS << (STRAND_REFIT_TRIES - refitLeft));
  if (!refitAt) refitAt = 1;
  refitLeft--;
}

static void mode_strand(void) {
  const uint16_t n = SEGLEN;
  if (!haveLook || n == 0) { SEGMENT.fill(BLACK); return; }
  if (stack.size() != n && !needBuild) {          // its layers were made for another length
    stack.begin(0);
    needBuild = true;
  }
  // layers were left out and it is time to look again: worth starting the layers over only when
  // more memory is free than there was when they were built
  if (refitAt && !needBuild && (long)(millis() - refitAt) >= 0) {
    refitAt = 0;
    if (getFreeHeapSize() + stack.stateBytes() >= refitFree + STRAND_REFIT_GAIN) { needBuild = true; refitting = true; buildAt = 0; }
    else scheduleRefit();
  }
  if (needBuild && (!buildAt || (long)(millis() - buildAt) >= 0) && buildStack(n)) {
    needBuild = false;
    played = true;
    buildAt = 0;
    lastMs = strip.now;
    if (!refitting) refitLeft = STRAND_REFIT_TRIES;   // a look that just arrived (or another strand length)
    refitting = false;
    refitAt = 0;
    const uint8_t want = stack.asked() < strand::spec::LAYER_MAX ? stack.asked() : (uint8_t)strand::spec::LAYER_MAX;
    if (stack.layers() < want) scheduleRefit();
  }
  if (stack.size() != n) { SEGMENT.fill(BLACK); return; }   // nothing built for this length yet
  float dt = (strip.now - lastMs) / 1000.f;
  lastMs = strip.now;
  if (dt < 0.f || dt > 0.5f) dt = 0.05f;   // first frame, or the strip was paused

  const uint32_t t0 = micros();
  stack.frame(dt);                         // every layer at its own speed
  uint8_t rgb[3 * 16];
  for (uint16_t i = 0; i < n; i += 16) {
    const uint16_t m = (n - i) < 16 ? (n - i) : 16;
    stack.rgb8(i, m, 1.f, rgb);
    for (uint16_t k = 0; k < m; k++) SEGMENT.setPixelColor(i + k, RGBW32(rgb[k * 3], rgb[k * 3 + 1], rgb[k * 3 + 2], 0));
  }
  renderUs = micros() - t0;
}

static uint32_t textHash(const String& s) {
  uint32_t h = 2166136261u;
  for (unsigned i = 0; i < s.length(); i++) h = (h ^ (uint8_t)s[i]) * 16777619u;
  return h ^ s.length();
}

// Gives back everything the playing look holds (not its text).
static void stopPlaying() {
  stack.begin(0);
  needBuild = true;
}

// Keeps a look (one look or a stack) as its text; the layers are built from it in the next frames.
// False: not taken (too long: what was playing stays), or no memory for it (then nothing plays).
static bool takeLook(JsonObject s) {
  const size_t len = measureJson(s);
  if (len < 2 || len > STRAND_MAX_LOOK_JSON) return false;
  lookJson = String();                            // the old text goes first: both at once may not fit
  played = false;
  if (!lookJson.reserve(len)) {
    stopPlaying();                                // the layers that were playing go too, then once more
    if (!lookJson.reserve(len)) { haveLook = false; return false; }
  }
  serializeJson(s, lookJson);
  if (lookJson.length() != len) { lookJson = String(); stopPlaying(); haveLook = false; return false; }
  haveLook = true;
  needBuild = true;
  played = false;
  refitting = false;                              // a new look: it gets its own tries
  refitAt = 0;
  buildAt = millis() + STRAND_BUILD_SETTLE_MS;
  if (!buildAt) buildAt = 1;
  return true;
}

static bool trigIdOk(const char* id) {
  const size_t n = strlen(id);
  if (n < 1 || n > STRAND_TRIG_ID_MAX || !strcmp(id, "back")) return false;
  for (size_t i = 0; i < n; i++) {
    const char c = id[i];
    if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-')) return false;
  }
  return true;
}

static int8_t trigFind(const char* id) {
  for (uint8_t i = 0; i < STRAND_TRIGGERS; i++) if (trigs[i].used && !strcmp(trigs[i].id, id)) return i;
  return -1;
}

static void trigFileName(uint8_t slot, char* out) { sprintf_P(out, PSTR("/st%u.json"), (unsigned)slot); }

// http://<controller>/trigger/<id>: only notes what was asked; loop() does it.
static void onTriggerRequest(AsyncWebServerRequest* request) {
  String id = request->url().substring(9);        // after "/trigger/"
  if (id.endsWith("/")) id.remove(id.length() - 1);
  if (trigKey[0]) {
    const String key = request->hasParam("key") ? request->getParam("key")->value()
      : request->hasParam("key", true) ? request->getParam("key", true)->value() : String();
    if (key != trigKey) { request->send(401, F("application/json"), F("{\"ok\":false,\"error\":\"key\"}")); return; }
  }
  if (id == F("back")) {
    pendBack = true;
    request->send(200, F("application/json"), F("{\"ok\":true}"));
    return;
  }
  const int8_t slot = trigFind(id.c_str());
  if (slot < 0) { request->send(404, F("application/json"), F("{\"ok\":false,\"error\":\"no such trigger\"}")); return; }
  int32_t secs = -1, color = -1;
  if (request->hasParam("seconds")) {
    const long v = request->getParam("seconds")->value().toInt();
    secs = v < 0 ? 0 : v > 604800L ? 604800L : v;
  }
  if (request->hasParam("color")) {
    const String c = request->getParam("color")->value();
    if (c.length() == 6) color = (int32_t)strtoul(c.c_str(), nullptr, 16);
  }
  pendSecs = secs;
  pendColor = color;
  pendBack = false;
  pendFire = slot;
  request->send(200, F("application/json"), F("{\"ok\":true}"));
}

class StrandEngineUsermod : public Usermod {
public:
  void setup() override {
    strandFx = strip.addEffect(255, &mode_strand, _data_FX_MODE_STRAND);
    loadSaved();
    loadTriggers();
    server.on(F("/trigger"), HTTP_ANY, onTriggerRequest);
  }

  void loop() override {
    // only once the look has played (see readFromJsonState)
    if (saveAt && (long)(millis() - saveAt) >= 0 && played) { save(); saveAt = 0; }
    // The start-up preset is applied from the main loop, at a time that varies with Wi-Fi and storage:
    // resume once it has loaded (or after 20 s if it never does), so it can't override the resumed look.
    if (!bootDone) {
      bool presetDone = bootPreset == 0 || currentPreset == bootPreset;
      if ((presetDone && millis() > 2000) || millis() > 20000) { bootDone = true; resume(); }
      return;
    }
    if (millis() - snapAt > 2000) {
      snapAt = millis();
      int16_t now[3]; snapshot(now);
      bool same = now[0] == written[0] && now[1] == written[1] && now[2] == written[2];
      if (same) bootSaveAt = 0;
      else if (!bootSaveAt) bootSaveAt = millis() + 30000;
      // Another effect is playing: it gets our memory (the look's text stays, so it can come back).
      if (stack.size() && !inUse()) stopPlaying();
    }
    // while a trigger plays, what is on is not what a power cut should come back to
    if (bootSaveAt && (long)(millis() - bootSaveAt) >= 0) { bootSaveAt = 0; if (!trigOn) writeBoot(); }
    handleTriggers();
  }

  void addToJsonInfo(JsonObject& root) override {
    JsonObject s = root.createNestedObject(F("strand"));
    // engine version: 2 adds color weights (o.w) everywhere and five more effects;
    // 3 adds the background layer (bg colors, bgMove, bgSpeed, bgRoom);
    // 4 adds layers ({"layers":[...]} with at, lvl and a speed each) and the effects solid, gradient, static and blends
    s[F("v")] = STRAND_ENGINE_VERSION;
    s[F("fx")] = strandFx;
    s[F("us")] = renderUs;
    s[F("heap")] = stack.stateBytes();            // what the layers and their frame hold on the heap
    s[F("layers")] = stack.layers();              // layers playing
    s[F("of")] = stack.asked();                   // layers the look has; more than "layers": the rest did not fit
    if (haveLook && (needBuild || refitAt)) s[F("wait")] = true;   // a look has arrived and is not built yet, or not whole and about to be tried again: ask again
    s[F("max")] = STRAND_MAX_LOOK_JSON;           // longest look taken, as JSON text
    JsonObject t = s.createNestedObject(F("trig"));
    t[F("v")] = STRAND_TRIGGER_VERSION;
    if (trigOn) {
      t[F("on")] = trigName;
      // seconds until the lights go back; -1 = it stays
      t[F("left")] = trigEnd ? (int32_t)(((long)(trigEnd - millis()) + 999) / 1000) : -1;
      if (trigLock) t[F("lock")] = true;
    }
    t[F("key")] = trigKey[0] != 0;
    JsonObject stored = t.createNestedObject(F("t"));     // the triggers kept here: id to the revision it was stored with
    for (uint8_t i = 0; i < STRAND_TRIGGERS; i++) if (trigs[i].used) stored[trigs[i].id] = trigs[i].rev;
  }

  void addToJsonState(JsonObject& root) override {
    if (haveLook && lookJson.length()) root[F("strand")] = serialized(lookJson);
  }

  void readFromJsonState(JsonObject& root) override {
    JsonObject s = root[F("strand")];
    if (s.isNull()) return;
    JsonObject tc = s[F("trig")];
    if (!tc.isNull()) { triggerCommand(tc); return; }
    // a look from outside while a trigger plays: the trigger is over, and this is what is on now
    trigOn = false;
    const uint32_t before = haveLook ? textHash(lookJson) : 0;
    if (!takeLook(s)) return;
    // Play it on the main segment (single strand), unless this state also picks another effect.
    Segment& seg = strip.getMainSegment();
    if (seg.mode != strandFx) seg.setMode(strandFx);
    stateChanged = true;
    // Saved only after it has played for a while: if a look ever crashed the controller, the
    // restart comes back without it instead of loading it again.
    if (textHash(lookJson) != before) saveAt = millis() + 30000;
  }

  // On/off or brightness set from outside while a trigger plays: that is what "back" goes back to.
  void onStateChange(uint8_t mode) override {
    if (!trigOn || selfChange) return;
    baseOn = bri > 0;
    if (bri) baseBri = bri;
  }

private:
  // ---- triggers ----

  // {"set":{...}}, {"del":"id"} or {"key":"..."} from the app. Files are written in loop(), not here.
  void triggerCommand(JsonObject tc) {
    if (tc[F("key")].is<const char*>()) {
      strlcpy(trigKey, tc[F("key")].as<const char*>(), sizeof(trigKey));
      trigIndexDirty = true;
    }
    if (tc[F("del")].is<const char*>()) {
      const int8_t slot = trigFind(tc[F("del")].as<const char*>());
      if (slot >= 0) { trigs[slot].used = false; trigs[slot].removeFile = true; trigIndexDirty = true; }
    }
    JsonObject set = tc[F("set")];
    if (!set.isNull() && !pendSet.length()) {     // one at a time: the app sends the next when this one shows in /json/info
      const char* id = set[F("id")] | "";
      const size_t len = measureJson(set);
      if (trigIdOk(id) && len <= STRAND_MAX_LOOK_JSON + 128 && pendSet.reserve(len)) {
        serializeJson(set, pendSet);
        if (pendSet.length() == len) {
          strlcpy(pendSetId, id, sizeof(pendSetId));
          pendSetRev = set[F("rev")] | 0;
        } else pendSet = String();
      }
    }
  }

  void loadTriggers() {
    for (uint8_t i = 0; i < STRAND_TRIGGERS; i++) trigs[i].used = trigs[i].removeFile = false;
    if (!WLED_FS.exists(FPSTR(TRIG_INDEX))) return;
    File f = WLED_FS.open(FPSTR(TRIG_INDEX), "r");
    if (!f) return;
    while (f.available()) {
      String line = f.readStringUntil('\n');
      line.trim();
      if (line.startsWith("k ")) {
        if (line.length() > 2 && line[2] != '-') strlcpy(trigKey, line.c_str() + 2, sizeof(trigKey));
        continue;
      }
      unsigned slot = 0; unsigned long rev = 0; char id[STRAND_TRIG_ID_MAX + 1] = "";
      if (sscanf(line.c_str(), "%u %lu %24s", &slot, &rev, id) == 3 && slot < STRAND_TRIGGERS && trigIdOk(id)) {
        strlcpy(trigs[slot].id, id, sizeof(trigs[slot].id));
        trigs[slot].rev = rev;
        trigs[slot].used = true;
      }
    }
    f.close();
  }

  void saveTriggerIndex() {
    File f = WLED_FS.open(FPSTR(TRIG_INDEX), "w");
    if (!f) return;
    f.printf("k %s\n", trigKey[0] ? trigKey : "-");
    for (uint8_t i = 0; i < STRAND_TRIGGERS; i++) if (trigs[i].used) f.printf("%u %lu %s\n", (unsigned)i, (unsigned long)trigs[i].rev, trigs[i].id);
    f.close();
  }

  // Stores the trigger waiting in pendSet: in the slot it has already, or the first free one.
  void storeTrigger() {
    int8_t slot = trigFind(pendSetId);
    if (slot < 0) for (uint8_t i = 0; i < STRAND_TRIGGERS && slot < 0; i++) if (!trigs[i].used) slot = i;
    if (slot >= 0) {
      char name[16]; trigFileName(slot, name);
      File f = WLED_FS.open(name, "w");
      if (f) {
        const bool whole = f.print(pendSet) == pendSet.length();
        f.close();
        if (whole) {
          strlcpy(trigs[slot].id, pendSetId, sizeof(trigs[slot].id));
          trigs[slot].rev = pendSetRev;
          trigs[slot].used = true;
          trigs[slot].removeFile = false;
          trigIndexDirty = true;
        } else WLED_FS.remove(name);
      }
    }
    pendSet = String();
  }

  // Everything a trigger asks for that could not be done inside a web request.
  void handleTriggers() {
#ifdef ARDUINO_ARCH_ESP32
    // On the ESP32 a web request runs in a task of its own, beside loop(). It fills pendSet (and then
    // its id and revision) while it holds the JSON buffer, so the trigger is only taken with the
    // buffer held here too: never half-written.
    if (pendSet.length() && !jsonBufferLock && requestJSONBufferLock(JSON_LOCK_UNKNOWN)) { storeTrigger(); releaseJSONBufferLock(); }
#else
    if (pendSet.length()) storeTrigger();
#endif
    for (uint8_t i = 0; i < STRAND_TRIGGERS; i++) if (trigs[i].removeFile) {
      trigs[i].removeFile = false;
      char name[16]; trigFileName(i, name);
      if (!trigs[i].used) WLED_FS.remove(name);
    }
    if (trigIndexDirty) { trigIndexDirty = false; saveTriggerIndex(); }
    if (pendBack) { pendBack = false; pendFire = -1; goBack(); }
    if (pendFire >= 0 && fire(pendFire, pendSecs, pendColor)) pendFire = -1;
    if (trigOn && trigEnd && (long)(millis() - trigEnd) >= 0) goBack();
  }

  // Appends the layers of the saved look (LOOK_FILE) to out, comma-separated, and says how many there are.
  // With out == nullptr it only counts. 0: there is no saved look to put under a trigger.
  static uint8_t baseLayers(String* out) {
    File f = WLED_FS.open(FPSTR(LOOK_FILE), "r");
    if (!f) return 0;
    const size_t len = f.size();
    static const char HEAD[] = "{\"layers\":[";
    char head[12] = "";
    const size_t got = f.readBytes(head, 11);
    const bool isStack = got == 11 && !memcmp(head, HEAD, 11);
    if (len < 2 || head[0] != '{') { f.close(); return 0; }
    f.seek(isStack ? 11 : 0);
    size_t left = isStack ? (len > 13 ? len - 13 : 0) : len;   // without the closing "]}" of a stack
    uint8_t count = left ? 1 : 0;
    int depth = 0; bool inText = false, escaped = false;
    char buf[48];
    while (left) {
      const size_t n = f.readBytes(buf, left < sizeof(buf) ? left : sizeof(buf));
      if (!n) break;
      left -= n;
      for (size_t i = 0; i < n; i++) {
        const char c = buf[i];
        if (inText) { if (escaped) escaped = false; else if (c == '\\') escaped = true; else if (c == '"') inText = false; }
        else if (c == '"') inText = true;
        else if (c == '{' || c == '[') depth++;
        else if (c == '}' || c == ']') depth--;
        else if (c == ',' && depth == 0 && isStack) count++;
      }
      if (out) out->concat(buf, n);
    }
    f.close();
    return count;
  }

  // Plays the trigger in a slot. False: the JSON buffer is busy, try again in the next loop.
  bool fire(uint8_t slot, int32_t secsAsked, int32_t colorAsked) {
    if (slot >= STRAND_TRIGGERS || !trigs[slot].used) return true;
    if (jsonBufferLock) return false;
    Segment& seg = strip.getMainSegment();
    if (!trigOn) {
      // what to go back to: the look as it is now (saved first if it has not been yet), on/off and brightness
      baseStrand = haveLook && seg.mode == strandFx;
      baseMode = seg.mode;
      baseOn = bri > 0;
      baseBri = bri ? bri : briLast;
      if (baseStrand && saveAt) { save(); saveAt = 0; }
    }
    if (!requestJSONBufferLock(JSON_LOCK_UNKNOWN)) return false;
    char name[16]; trigFileName(slot, name);
    File f = WLED_FS.open(name, "r");
    const bool read = f && !deserializeJson(*pDoc, f);
    if (f) f.close();
    if (!read) { releaseJSONBufferLock(); return true; }
    JsonObject def = pDoc->as<JsonObject>();
    const uint32_t secs = secsAsked >= 0 ? (uint32_t)secsAsked : (uint32_t)(def[F("secs")] | 5);
    const bool off = def[F("off")] | false;
    const uint8_t tbri = def[F("bri")] | 0;
    const bool lock = def[F("lock")] | false;
    JsonObject look = def[F("look")];
    bool ok = true;
    if (off) {
      if (bri) briLast = bri;
      bri = 0;
    } else if (look.isNull()) {
      ok = false;
    } else {
      JsonArray layers = look[F("layers")].as<JsonArray>();
      if (colorAsked >= 0) {
        // this time in another color: the top layer's colors, and its pattern if it has one
        JsonObject top = layers.isNull() ? look : layers[layers.size() - 1].as<JsonObject>();
        char hex[7]; sprintf_P(hex, PSTR("%06X"), (unsigned)(colorAsked & 0xFFFFFF));
        top.remove(F("seq"));
        JsonArray c = top.createNestedArray(F("C"));
        c.add(String(hex));
        if (top.containsKey(F("pos"))) top.createNestedArray(F("pos")).add(0.5f);   // one color, in the middle of its palette
      }
      const uint8_t mine = layers.isNull() ? 1 : layers.size();
      const uint8_t under = (def[F("keep")] | false) && baseStrand ? baseLayers(nullptr) : 0;
      const size_t len = measureJson(look);
      size_t underLen = 0;
      if (under) { File b = WLED_FS.open(FPSTR(LOOK_FILE), "r"); if (b) { underLen = b.size(); b.close(); } }
      if (under && under + mine <= strand::spec::LAYER_MAX && underLen + len + 16 <= STRAND_MAX_LOOK_JSON) {
        // over what was on: the saved look's layers, then this trigger's
        lookJson = String();
        stopPlaying();                            // room for the text; the layers are built again from it
        if (lookJson.reserve(underLen + len + 16)) {
          lookJson = F("{\"layers\":[");
          baseLayers(&lookJson);
          if (layers.isNull()) { lookJson += ','; serializeJson(look, lookJson); }
          else for (JsonVariant l : layers) { lookJson += ','; serializeJson(l, lookJson); }
          lookJson += F("]}");
          haveLook = true;
          needBuild = true;
          played = false;
          refitting = false;
          refitAt = 0;
          buildAt = millis() + STRAND_BUILD_SETTLE_MS;
          if (!buildAt) buildAt = 1;
        } else ok = takeLook(look);
      } else ok = takeLook(look);
      if (ok) {
        if (seg.mode != strandFx) seg.setMode(strandFx);
        if (tbri) bri = tbri;
        else if (!bri) bri = briLast ? briLast : 128;
      }
    }
    releaseJSONBufferLock();
    if (!ok) {                                    // nothing of it could be played: back to what was on
      if (!haveLook) { trigOn = true; goBack(); }
      return true;
    }
    trigOn = true;
    strlcpy(trigName, trigs[slot].id, sizeof(trigName));
    trigLock = lock;
    trigEnd = secs ? millis() + secs * 1000UL : 0;
    if (secs && !trigEnd) trigEnd = 1;
    selfChange = true;
    stateUpdated(CALL_MODE_DIRECT_CHANGE);
    selfChange = false;
    return true;
  }

  // Ends the trigger that is playing: the saved look (or the effect that was on), on or off, at its brightness.
  void goBack() {
    if (!trigOn) return;
    trigOn = false;
    trigEnd = 0;
    trigLock = false;
    lookJson = String();
    haveLook = false;
    stopPlaying();
    played = false;
    loadSaved();
    Segment& seg = strip.getMainSegment();
    if (baseStrand && haveLook) { if (seg.mode != strandFx) seg.setMode(strandFx); }
    else if (baseMode != strandFx && seg.mode != baseMode) seg.setMode(baseMode);
    if (baseOn) bri = baseBri;
    else { briLast = baseBri; bri = 0; }
    selfChange = true;
    stateUpdated(CALL_MODE_DIRECT_CHANGE);
    selfChange = false;
  }

  // whether any segment plays the Strand effect
  static bool inUse() {
    for (unsigned i = 0; i < strip.getSegmentsNum(); i++) {
      Segment& seg = strip.getSegment(i);
      if (seg.isActive() && seg.mode == strandFx) return true;
    }
    return false;
  }

  static void snapshot(int16_t* s) {
    s[0] = haveLook && strip.getMainSegment().mode == strandFx;
    s[1] = bri > 0;
    s[2] = bri ? bri : briLast;
  }

  void writeBoot() {
    int16_t now[3]; snapshot(now);
    File f = WLED_FS.open(FPSTR(BOOT_FILE), "w");
    if (!f) return;
    f.printf("%d %d %d\n", now[0], now[1], now[2]);
    f.close();
    memcpy(written, now, sizeof(written));
  }

  // If a Strand look was playing when the power went, play it again, on or off and at the brightness it had.
  void resume() {
    if (!WLED_FS.exists(FPSTR(BOOT_FILE))) return;
    File f = WLED_FS.open(FPSTR(BOOT_FILE), "r");
    if (!f) return;
    written[0] = f.parseInt(); written[1] = f.parseInt(); written[2] = f.parseInt();
    f.close();
    if (written[0] != 1 || !haveLook || written[2] < 1 || written[2] > 255) return;
    Segment& seg = strip.getMainSegment();
    if (seg.mode != strandFx) seg.setMode(strandFx);
    briLast = (byte)written[2];
    bri = written[1] ? (byte)written[2] : 0;
    stateUpdated(CALL_MODE_DIRECT_CHANGE);
  }

  void save() {
    File f = WLED_FS.open(FPSTR(LOOK_FILE), "w");
    if (!f) return;
    f.print(lookJson);
    f.close();
  }

  // The saved look (a v3 look or a stack) is read as text; the layers are built when it first plays.
  void loadSaved() {
    if (!WLED_FS.exists(FPSTR(LOOK_FILE))) return;
    File f = WLED_FS.open(FPSTR(LOOK_FILE), "r");
    if (!f) return;
    const size_t len = f.size();
    if (len >= 2 && len <= STRAND_MAX_LOOK_JSON && lookJson.reserve(len)) {
      char buf[64];
      size_t got;
      while (lookJson.length() < len && (got = f.readBytes(buf, sizeof(buf))) > 0) lookJson.concat(buf, got);
      // a whole object, or nothing
      if (lookJson.length() == len && lookJson[0] == '{') { haveLook = true; needBuild = true; refitting = false; refitAt = 0; buildAt = 0; }
      else lookJson = String();
    }
    f.close();
  }
};

static StrandEngineUsermod strand_engine;
REGISTER_USERMOD(strand_engine);
