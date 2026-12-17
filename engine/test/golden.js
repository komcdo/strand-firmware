// Dumps fx.js output for the C++ golden tests: node golden.js > build/golden.txt
//
// Each case is a look in the review page's format. The C++ side rebuilds it with the Config
// setters (only the keys the case sets; the rest must come from strand_spec.h defaults) and
// compares frame by frame.
//
// So both sides start from identical inputs, every number fx.js sees is rounded to float first
// (settings, defaults, the `??` fallbacks, t and dt). Cases marked `rng` replace Math.random with
// the engine's xorshift32, so effects that use randomness can be compared too, provided the
// port draws random numbers in the same order as fx.js.
const path = require('path')
const FX = require(path.join(__dirname, '../../../design/review/fx.js'))
const fxSrc = require('fs').readFileSync(path.join(__dirname, '../../../design/review/fx.js'), 'utf8')
// fx.js bug: drip and the thunder overlay both keep their next-event time in s.nx, so together they
// reset each other's timers. The engine keeps them apart; cases marked `fixed` compare against fx.js
// with drip's timer renamed.
const dripStart = fxSrc.indexOf('  drip(v, n, t, dt, s, o) {'), dripEnd = fxSrc.indexOf('  fire(v, n, t, dt, s, o) {')
if (dripStart < 0 || dripEnd < 0 || !fxSrc.slice(dripStart, dripEnd).includes('s.nx')) throw new Error('drip moved: update the s.nx patch in golden.js')
const FIXED = (() => { const m = { exports: {} }; new Function('module', fxSrc.slice(0, dripStart) + fxSrc.slice(dripStart, dripEnd).replace(/s\.nx/g, 's.dnx') + fxSrc.slice(dripEnd))(m); return m.exports })()
// The engine's snow keeps only each flake's position: speed, phase and twinkle rate come from
// hash(flake, salt), salt being one more 32-bit draw. Cases marked `snow` compare against fx.js with
// its flake setup swapped for that one (same draws, same order; the motion and colors are fx.js's).
const SNOW_INIT = '    if (!s.f || s.f.length !== want) s.f = Array.from({ length: want }, () => ({ x: Math.random() * n, v: (Math.random() < .5 ? -1 : 1) * (.4 + Math.random() * 1.2), p: Math.random() * 7, r: .7 + Math.random() * .6 }))'
if (!fxSrc.includes(SNOW_INIT)) throw new Error('snow flakes moved: update the snow patch in golden.js')
const SNOW = (() => {
  const init = `    if (!s.f || s.f.length !== want) {
      const xs = Array.from({ length: want }, () => Math.random() * n), salt = Math.random.u32() | 0
      const hU = (a, b) => Math.round(hash(a, b | 0) * 4294967296), h24 = (a, b) => (hU(a, b) >>> 8) / 16777216
      s.f = xs.map((x, k) => ({ x, v: (hU(k, salt) & 1 ? -1 : 1) * (.4 + h24(k, salt + 1) * 1.2), p: h24(k, salt + 2) * 7, r: .7 + h24(k, salt + 3) * .6 }))
    }`
  const m = { exports: {} }; new Function('module', fxSrc.replace(SNOW_INIT, init))(m); return m.exports
})()
const fr = Math.fround
const FALLBACK = {}
for (const m of fxSrc.matchAll(/\bo\.(\w+)\s*\?\?\s*([-\d.e]+)/g)) FALLBACK[m[1]] = +m[2]

const P5 = ['FF3500', '0063FF', '48F000', 'FF9700', 'FFC500']
const P3 = ['FFBA63', 'FFC500', 'FF9A3C']
const CANE = [['FF0000', 4], ['FFF3E4', 4]]
const cases = []
// stateless effects: sample scattered times. stateful/random: run frames in order.
const SAMPLE_T = [0, 0.03125, 0.5, 1.75, 3.3125, 7.90625, 12.25, 61.28125, 333.5, 1234.5]
const STEP_DT = 1 / 32, RNG_DT = 0.0337
// tol: absolute error allowed on linear light (0..1). tolBig: the same for frames with t > 100 s, where
// float t (24 bits: ~1e-5 s at 100 s, 1.2e-4 s at 1234 s) is coarser than fx.js's double t.
// outliers: share of compared values allowed past tol (a rounding that lands the other side of .5).
function add(name, look, opt = {}) { cases.push({ name, look, n: opt.n || 157, mode: opt.mode || 'sample', frames: opt.frames || 160, every: opt.every || 16, tol: opt.tol || 3e-3, tolBig: opt.tolBig, outliers: opt.outliers || 0, seed: opt.seed || 12345, dt: opt.dt, fixed: opt.fixed, mod: opt.mod }) }
const seq = (o, extra = {}) => ({ fx: extra.fx, seq: extra.seq || CANE, o })

// ---------- spread
for (const [nm, o, s] of [
  ['default', {}],
  ['fade3-even', { fadeLen: 3 }], ['fade3-smooth', { fadeLen: 3, fadeShape: 'smooth' }], ['fade3-late', { fadeLen: 3, fadeShape: 'late' }], ['fade3-early', { fadeLen: 3, fadeShape: 'early' }],
  ['fade2-gap2', { fadeLen: 2, darkGap: 2 }], ['gap3', { darkGap: 3 }],
  ['accent-off', { fadeLen: 2 }, [['FFCB84', 1], ['off', 3]]],
  ['single-group-gap', { fadeLen: 2, darkGap: 2 }, [['FF0000', 3]]],
  ['dim', { fadeLen: 1 }, [['FFC500', 5], ['FFD788', 3], ['CEDAFF*0.55', 2]]],
  ['shimmer', { shimmer: 0.7, shimmerCycle: 2 }],
  ['shimmer-slow', { shimmer: 1, shimmerCycle: 600 }],
  ['fade60', { fadeLen: 60 }],
  ['gap100', { darkGap: 100, fadeLen: 5 }],
]) add('spread/' + nm, { fx: 'spread', seq: s || CANE, o })
add('spread/blocks', { fx: 'spread', C: ['FF0000', 'FFF3E4', '0033FF'], o: { blocks: true } })
add('spread/blocks-fade', { fx: 'spread', C: ['FF0000', 'FFF3E4', '0033FF'], o: { blocks: true, fadeLen: 4, darkGap: 3, fadeShape: 'smooth' } }, { n: 300 })
add('spread/C-only', { fx: 'spread', C: P5, o: { fadeLen: 2 } })
add('spread/base-glow', { fx: 'spread', seq: [['FFCB84', 1], ['off', 3]], base: '3B6EFF', o: { baseLevel: 0.5 } })
add('spread/base-faint', { fx: 'spread', seq: [['FF0000', 2], ['off', 6]], base: '00FF40', o: { baseLevel: 0.02, fadeLen: 2 } })
add('spread/flicker', { fx: 'spread', seq: [['FF8000!', 4], ['off', 1], ['AF00FF', 2], ['off', 1]] }, { mode: 'rng' })
add('spread/flicker-blocks', { fx: 'spread', C: ['FF8000!', 'AF00FF'], o: { blocks: true, shimmer: 0.4 } }, { mode: 'rng' })

// ---------- chase
for (const [nm, o] of [
  ['default', {}], ['peak', { fadeLen: 2, dir: 'center', speed: 2.4 }], ['rev', { dir: 'rev', fadeLen: 1 }], ['in', { dir: 'in', speed: 7 }],
  ['bounce-auto', { dir: 'bounce' }], ['bounce-7', { dir: 'bounce', bounceLen: 7, speed: 3 }], ['steps', { steps: true, speed: 3.3 }],
  ['flip', { flipEvery: 2, speed: 5 }], ['flip-steps-center', { flipEvery: 0.7, steps: true, dir: 'center' }],
  ['fast', { speed: 500 }], ['crawl', { speed: 0.02, fadeLen: 3 }], ['gaps', { darkGap: 2, fadeLen: 2, fadeShape: 'early' }],
]) add('chase/' + nm, { fx: 'chase', seq: CANE, o })
add('chase/n300', { fx: 'chase', C: P5, o: { fadeLen: 4, dir: 'center' } }, { n: 300 })
add('chase/n2', { fx: 'chase', seq: CANE, o: { dir: 'in' } }, { n: 2 })
add('chase/long-pattern', { fx: 'chase', seq: [['FF0000', 200], ['00FF00', 150]], o: { fadeLen: 20, speed: 40 } }, { n: 300 })

// ---------- breathe / heartbeat
for (const [nm, o] of [
  ['default', {}], ['even', { shape: 'even' }], ['late', { shape: 'late', depth: 1 }], ['early', { shape: 'early' }],
  ['waves1', { waves: 1 }], ['waves10', { waves: 10, period: 2 }], ['holds', { holdTop: 1, holdBottom: 2, period: 3 }], ['fast', { period: 0.2 }],
]) add('breathe/' + nm, { fx: 'breathe', seq: CANE, o })
for (const [nm, o] of [['default', {}], ['single', { second: 0 }], ['soft', { sharp: 1 }], ['rest1', { rest: 1 }], ['fast', { period: 0.25, gap2: 0.7 }]])
  add('heartbeat/' + nm, { fx: 'heartbeat', C: ['FF0010', 'FF6070'], o })

// ---------- twinkle
for (const [nm, o, n] of [
  ['default', {}], ['retro', { density: 0.6 }], ['even', { random: 0, density: 0.25 }], ['even-stepset', { random: 0, density: 0.25, stepSet: true }],
  ['mixed-stepset', { random: 0.5, density: 0.1, stepSet: true, timing: 0.3 }],
  ['one-clock', { timing: 0 }], ['forever', { hold: 1e9, rest: 0.1 }], ['hold', { hold: 0.5, wait: 2 }],
  ['durvar', { durVar: 0.5, fadeCurve: 0.5, peakVar: 0.5 }], ['fixed', { fixed: true, random: 1 }],
  ['rest', { rest: 0.05 }], ['sparse', { density: 0.01, wait: 30, rest: 0.02 }],
  ['curve1', { fadeCurve: 1 }],
  ['burst', { burst: 1, burstReach: 4 }], ['burst-n300', { burst: 0.2, burstReach: 6 }, 300],
  ['burst-fwd-same', { burst: 0.5, burstSides: 'fwd', burstColor: 'same' }], ['burst-rev-own', { burst: 0.5, burstSides: 'rev', burstColor: 'own' }],
  ['burst-random', { burst: 0.5, burstSides: 'random', burstFalloff: 0, burstReachVar: 0 }],
  ['burst-nodelay', { burst: 0.3, burstDelay: 0, burstReach: 10 }], ['burst-cool-rest', { burst: 0.6, rest: 0.05, burstDelay: 0.3 }],
  ['burst-far', { burst: 0.05, burstReach: 100, burstDelay: 0.005, burstFalloff: 1 }],
  ['burst-even', { burst: 1, random: 0, density: 0.2, burstReach: 3 }],
]) add('twinkle/' + nm, { fx: 'twinkle', C: P5, o }, { n })
// 10 ms twinkles at t = 1234 s: float t is 1.2e-4 s coarse, ~1% of the rise
add('twinkle/durvar-full', { fx: 'twinkle', C: P5, o: { durVar: 1, fadeCurve: 6 } }, { tolBig: 1e-2 })
add('twinkle/dense', { fx: 'twinkle', C: P5, o: { density: 1, random: 1, rise: 0.01, fade: 0.02 } }, { tolBig: 1e-2 })

// ---------- aurora
for (const [nm, o] of [['default', {}], ['narrow', { scale: 0.1 }], ['wide', { scale: 20, contrast: 1 }], ['still', { drift: 0, ripple: 0 }], ['flat', { contrast: 0, drift: 50 }]])
  add('aurora/' + nm, { fx: 'aurora', C: ['00FF7F', '00BFFF', '8A2BE2'], o })
add('aurora/one-color', { fx: 'aurora', C: ['00FF7F'], o: {} })

// ---------- procession
for (const [nm, o] of [
  ['default', {}], ['dark', { style: 'dark' }], ['cut', { style: 'cut' }], ['wipe', { style: 'wipe', fade: 2 }], ['center', { style: 'center', fade: 2, edge: 20 }],
  ['wipe-hard', { style: 'wipe', edge: 0, shape: 'even' }], ['late', { shape: 'late' }], ['early', { shape: 'early', style: 'dark' }],
  ['forever', { hold: 1e9 }], ['nofade', { fade: 0 }], ['shuffle', { shuffle: true, hold: 0.5, fade: 0.3 }],
]) add('procession/' + nm, { fx: 'procession', C: P5, o })
add('procession/two-shuffle', { fx: 'procession', C: ['FF0000', '00FF00'], o: { shuffle: true } })

// ---------- wipe
for (const [nm, o] of [['default', {}], ['oneway', { style: 'oneway' }], ['center', { style: 'center', edge: 10 }], ['edge', { edge: 25 }], ['pause', { pause: 2, speed: 50 }], ['forever', { pause: 1e9 }]])
  add('wipe/' + nm, { fx: 'wipe', C: P5, o })
add('wipe/stack', { fx: 'wipe', C: ['FF0000', '00FF00', '0000FF'], o: { style: 'stack', speed: 200 } }, { mode: 'step', n: 60, frames: 400, every: 20 })

// ---------- trail (sparkle 0 is deterministic; the rest uses the shared random sequence)
for (const [nm, o] of [['smooth', { sparkle: 0 }], ['rev-white', { sparkle: 0, dir: 'rev', whiteHead: true }], ['both', { sparkle: 0, dir: 'both', heads: 5, headSize: 4 }],
  ['bounce', { sparkle: 0, bounce: true, headSpread: 0.5, tail: 2 }], ['default', {}], ['crackle', { sparkle: 1, speed: 100 }]])
  add('trail/' + nm, { fx: 'trail', C: P5, o }, { mode: 'rng' })

// ---------- flame effects, fireworks, eyes, drip, fire (random, compared through the shared PRNG)
add('wicks/default', { fx: 'wicks', C: P3, o: { w: [6, 2, 2] } }, { mode: 'rng' })
add('wicks/no-weights', { fx: 'wicks', C: P3, o: { calm: 0.8, gust: 30 } }, { mode: 'rng' })
add('wicks/steady', { fx: 'wicks', C: P3, o: { flicker: 0, calm: 0, redden: 0 } }, { mode: 'rng' })
add('wicks/fast', { fx: 'wicks', C: P3, o: { rate: 20, flicker: 1, redden: 1 } }, { mode: 'rng' })
add('candles/count-up', { fx: 'candles', C: ['FFF4E4'], base: '3B6EFF', o: { baseLevel: 0.5 } }, { mode: 'rng', frames: 300, every: 25 })
add('candles/night3', { fx: 'candles', C: ['FFF4E4', 'FFC500'], o: { night: 3, width: 4, span: 0.3 } }, { mode: 'rng' })
add('candles/no-helper', { fx: 'candles', C: ['FFF4E4'], o: { night: 8, helper: false } }, { mode: 'rng', n: 300 })
add('burst/default', { fx: 'burst', C: P5, o: {} }, { mode: 'rng', frames: 300, every: 20 })
add('burst/busy', { fx: 'burst', C: P5, o: { rate: 10, crackle: 0, twoColor: false, zone: 0.2 } }, { mode: 'rng' })
add('eyes/default', { fx: 'eyes', C: ['FF2000', 'FFD000'], o: { count: 3 } }, { mode: 'rng', frames: 300, every: 20 })
add('eyes/forever', { fx: 'eyes', C: ['FF2000'], o: { life: 1e9, blinkEvery: 1e9, size: 2, gap: 3, count: 5 } }, { mode: 'rng' })
add('drip/default', { fx: 'drip', C: ['9FD8FF', 'FFFFFF'], o: {} }, { mode: 'rng', frames: 300, every: 20 })
add('drip/cycle', { fx: 'drip', C: P5, o: { cycle: true, swell: 0, every: 0.3, gravity: 5 } }, { mode: 'rng' })
for (const [nm, o, C] of [['ends', {}], ['one', { origin: 'one', spark: 1 }], ['center', { origin: 'center', cool: 0.3, zone: 10 }], ['own-ramp', { zone: 1 }, ['330000', 'FF2000', 'FFA000', 'FFFF80']]])
  add('fire/' + nm, { fx: 'fire', C: C || ['FF4A00'], o }, { mode: 'rng' })
// ---------- deferred effects
add('juggle/default', { fx: 'juggle', C: P5, o: {} }, { mode: 'step' })
// dots snap to Math.round(sin(...) * 299): float vs double sin can round a dot to the next light
add('juggle/many', { fx: 'juggle', C: P5, o: { dots: 20, trailFade: 0.5 } }, { mode: 'step', n: 300, outliers: 0.002 })
add('ripple/default', { fx: 'ripple', C: P5, o: { rate: 3 } }, { mode: 'rng' })
add('dissolve/default', { fx: 'dissolve', C: P5, o: {} })
add('dissolve/paint', { fx: 'dissolve', C: P5, o: { paintOver: true, hold: 1.3 } })
add('balls/default', { fx: 'balls', C: P5, o: {} })
// 0.5 s bounces over 300 lights: a ball moves ~3700 lights per second of phase, so float t
// (3.8e-6 s at 61 s, 1.2e-4 s at 1234 s) moves it by up to a light at t = 1234 s
add('balls/many', { fx: 'balls', C: P5, o: { count: 10, dur: 0.5 } }, { n: 300, tol: 5e-3, tolBig: 0.15 })
add('popcorn/default', { fx: 'popcorn', C: P5, o: { rate: 8 } }, { mode: 'rng' })
add('none/base', { fx: 'none', base: 'FF0000', o: {} })

// ---------- fireflies, wander, embers, rain, murmuration (random, compared through the shared PRNG)
const R = (fx, nm, C, o, opt = {}) => add(fx + '/' + nm, { fx, C, o }, { mode: 'rng', ...opt })
R('fireflies', 'default', P5, {}, { frames: 300, every: 20 })
R('fireflies', 'n7', P5, {}, { n: 7, frames: 300, every: 10 })
// drift 30: almost every glowing firefly hops every frame, so forward hops get stepped twice.
// Not the default seed: with 12345, at frame 127 one firefly's fade ends 3.9e-7 above 0 in fx.js's
// double math and at or below 0 in float math (fx.js itself run in float32 does the same), and from
// then on the random draws are consumed in a different order. About 1 seed in 200 hits such a tie.
R('fireflies', 'hops', P5, { drift: 30, count: 3 }, { frames: 200, every: 10, seed: 1 })
R('fireflies', 'hops-n4', ['FFC500'], { drift: 30, count: 5, rise: 0.05, fade: 0.1 }, { n: 4, frames: 200, every: 5 })
R('fireflies', 'still', P3, { drift: 0, peakVar: 0, rise: 0.02, fade: 0.02 })
R('fireflies', 'slow', P5, { count: 0.3, rise: 2, fade: 6, peakVar: 1 }, { frames: 300, every: 20 })
R('fireflies', 'swarm', P5, { count: 20, drift: 3 }, { n: 300 })

R('wander', 'default', P5, {}, { frames: 300, every: 20 })
R('wander', 'n9', P5, {}, { n: 9 })
R('wander', 'calm', P5, { restless: 0, scramble: 0, swapEvery: 1e9 })
R('wander', 'snap-swaps', P5, { smooth: 0, swapEvery: 1, restless: 1 }, { frames: 300, every: 15 })
R('wander', 'slow-blend', P3, { smooth: 30, stretch: 20, drift: 50 })
R('wander', 'stretch-short', P5, { stretch: 0.05, drift: 0, scramble: 0.5 })
R('wander', 'one-color', ['FF3500'], { restless: 0.7 })
R('wander', 'two-colors', ['FF0000', '0000FF'], { swapEvery: 1, smooth: 1 }, { frames: 300, every: 20 })
// several 1/20 s steps a frame
R('wander', 'big-dt', P5, { swapEvery: 2 }, { dt: 0.13, frames: 80, every: 8 })

R('embers', 'default', P5, {}, { frames: 300, every: 20 })
R('embers', 'n12', P5, {}, { n: 12 })
R('embers', 'palette-reverse', P5, { colors: 'palette', reverse: true })
R('embers', 'palette-2', ['FF0000', 'FFFF00'], { colors: 'palette', bed: 20 })
R('embers', 'no-bed', P5, { bed: 0, rate: 20, life: 4 })
// rate 100: five spawn tries a step, all certain; long life fills the strand
R('embers', 'blaze', P5, { rate: 100, life: 600, speed: 0.5, bed: 100 }, { frames: 300, every: 20 })
R('embers', 'fast', P5, { speed: 50, rate: 30, life: 0.3 }, { n: 300 })
R('embers', 'big-dt', P5, {}, { dt: 0.13, frames: 80, every: 8 })

R('rain', 'default', P5, {}, { frames: 300, every: 20 })
R('rain', 'n10', P5, { rate: 5 }, { n: 10 })
R('rain', 'no-pool', P5, { pool: 0, rate: 6, trail: 1 })
R('rain', 'big-pool', P5, { pool: 100, poolFade: 5, rate: 3 }, { n: 60 })
R('rain', 'heavy', P5, { rate: 50, gravity: 0.3, trail: 0.05 }, { frames: 300, every: 20 })
R('rain', 'fast', ['9FD8FF'], { gravity: 50, rate: 10, trail: 30 })
R('rain', 'slow-trail', P5, { gravity: 0.1, trail: 5, rate: 2 })

R('murmuration', 'default', P5, {}, { frames: 300, every: 20 })
R('murmuration', 'n6', P5, {}, { n: 6 })
R('murmuration', 'many', P5, { flocks: 30, size: 0.3, turn: 120 }, { n: 300 })
R('murmuration', 'one-wide', P3, { flocks: 1, size: 20, speed: 5 })
R('murmuration', 'narrow-fast', P5, { size: 0.05, speed: 50, turn: 0 })
R('murmuration', 'big-dt', P5, { turn: 30 }, { dt: 0.13, frames: 80, every: 8 })

// ---------- overlays
for (const [nm, o, extra] of [['default', {}], ['white', { glintColor: 'white', glintSize: 3 }], ['gold', { glintColor: 'gold', glintRate: 2 }],
  ['palette', { glintColor: 'palette', glintFade: 1 }], ['item', {}, { glint: ['FFF3E4', 'FFF3E4', 'FF0000'] }],
  ['bursts', { glintRate: 0.5, glintBurst: 0.5 }], ['bursts-same', { glintRate: 0.5, glintBurst: 1, glintBurstColor: 'same', glintSides: 'fwd' }],
  ['bursts-own', { glintRate: 0.5, glintBurst: 1, glintBurstColor: 'own', glintSides: 'random', glintReach: 10, glintDelay: 0 }]])
  add('glints/' + nm, { fx: 'spread', over: 'glints', seq: [['FF0000', 3], ['00A000', 3]], o: { ...o, ...(extra || {}) } }, { mode: 'rng' })
for (const [nm, o] of [['default', {}], ['white', { tint: 'white', every: 1, flashes: 12 }], ['violet', { tint: 'violet', width: 0.05, power: 0.3, every: 2 }]])
  add('thunder/' + nm, { fx: 'spread', over: 'thunder', seq: [['000040', 1]], o }, { mode: 'rng', frames: 400, every: 10 })
add('thunder/over-chase', { fx: 'chase', over: 'thunder', seq: CANE, o: { every: 1 } }, { mode: 'rng', frames: 200, every: 10, fixed: true })
add('thunder/over-drip-every', { fx: 'drip', over: 'thunder', C: ['9FD8FF'], o: {} }, { mode: 'rng', frames: 200, every: 10, fixed: true })

// ---------- palette color weights (o.w): uneven weights for every effect that uses them
// W5: cycle 16,3,10,3,6 steps; W3T: round(16 * w / max) lands on .5 ties (1 and 2 steps); WZ: 0 and
// negative weights count as 0.001; WF: fractional
const W5 = [5, 1, 3, 1, 2], W3T = [32, 1, 3], WZ = [0, 3, -1], WF = [2.5, 0.7, 1.3, 0.35]
const P4 = ['FF3500', '0063FF', '48F000', 'FFC500']
const WR = (fx, nm, C, o, opt = {}) => add(fx + '/w-' + nm, { fx, C, o }, { mode: 'rng', ...opt })
WR('twinkle', 'default', P5, { w: W5 })
WR('twinkle', 'even-spacing', P5, { w: W5, random: 0, density: 0.25 })
WR('twinkle', 'mixed-stepset', P5, { w: W5, random: 0.5, density: 0.1, stepSet: true, timing: 0.3 })
WR('twinkle', 'fixed', P4, { w: WF, fixed: true, random: 1 })
WR('twinkle', 'burst-own', P5, { w: W5, burst: 0.5, burstColor: 'own', random: 0.6, density: 0.3 })
WR('twinkle', 'burst-blend', P3, { w: W3T, burst: 1, burstReach: 4, random: 0.7 })
add('twinkle/w-sample', { fx: 'twinkle', C: P5, o: { w: W5, random: 0.6, density: 0.3, burst: 0.3 } })
add('aurora/w-sample', { fx: 'aurora', C: P5, o: { w: W5 } })
add('aurora/w-wide', { fx: 'aurora', C: ['00FF7F', '00BFFF', '8A2BE2'], o: { w: [1, 8, 2], scale: 20, contrast: 1 } })
WR('aurora', 'zero', ['00FF7F', '00BFFF', '8A2BE2'], { w: WZ, scale: 0.3 })
WR('aurora', 'frac', P4, { w: WF, drift: 5 })
WR('wicks', 'zero', P3, { w: WZ })
WR('trail', 'smooth', P5, { w: W5, sparkle: 0, heads: 7, dir: 'both' })
WR('trail', 'default', P4, { w: WF })
WR('burst', 'default', P5, { w: W5, rate: 6 })
WR('procession', 'order', P5, { w: W5, hold: 0.4, fade: 0.2 }, { frames: 300, every: 10 })
add('procession/w-sample', { fx: 'procession', C: P5, o: { w: W5, style: 'wipe' } })
WR('procession', 'shuffle', P5, { w: W5, shuffle: true, hold: 0.3, fade: 0.2 }, { frames: 300, every: 10 })
add('procession/w-shuffle-sample', { fx: 'procession', C: P3, o: { w: W3T, shuffle: true } })
WR('wipe', 'default', P5, { w: W5, speed: 60, edge: 3 }, { frames: 300, every: 10 })
add('wipe/w-sample', { fx: 'wipe', C: P5, o: { w: W5, style: 'oneway' } })
add('wipe/w-stack', { fx: 'wipe', C: P3, o: { w: W3T, style: 'stack', speed: 400 } }, { mode: 'step', n: 40, frames: 400, every: 20 })
WR('eyes', 'default', P5, { w: W5, count: 5, life: 2 }, { frames: 300, every: 20 })
R('snow', 'default', P5, {})
R('snow', 'gusts', P5, { gust: 60, size: 3, tw: 1, twCycle: 0.5 }, { frames: 300, every: 20 })
WR('snow', 'default', P5, { w: W5, density: 3 })
WR('snow', 'big', P3, { w: W3T, density: 0.5, size: 4, drift: 20 })
WR('drip', 'cycle', P5, { w: W5, cycle: true, swell: 0, every: 0.1, gravity: 5 }, { frames: 300, every: 20 })
add('juggle/w', { fx: 'juggle', C: P5, o: { w: W5, dots: 20 } }, { mode: 'step', n: 300, outliers: 0.002 })
WR('ripple', 'default', P5, { w: W5, rate: 8 })
add('dissolve/w', { fx: 'dissolve', C: P5, o: { w: W5, hold: 0.7 } })
add('dissolve/w-paint', { fx: 'dissolve', C: P3, o: { w: W3T, paintOver: true, hold: 0.4 } })
add('balls/w', { fx: 'balls', C: P5, o: { w: W5, count: 12 } }, { tol: 5e-3, tolBig: 0.15 })
WR('popcorn', 'default', P5, { w: W5, rate: 15 })
WR('fireflies', 'default', P5, { w: W5, count: 3 }, { frames: 300, every: 20 })
WR('rain', 'default', P5, { w: W5, rate: 8 }, { frames: 300, every: 20 })
WR('murmuration', 'default', P5, { w: W5, flocks: 9 })
WR('wander', 'default', P5, { w: W5 }, { frames: 300, every: 20 })
WR('wander', 'swaps', P5, { w: W5, swapEvery: 1, smooth: 0, restless: 1 }, { frames: 300, every: 15 })
WR('wander', 'zero-big-dt', P3, { w: WZ, swapEvery: 2 }, { dt: 0.13, frames: 80, every: 8 })
// color 0 is not the heaviest, so the cycle is turned to start on it
const WROT = [1, 4, 2, 3]
WR('trail', 'rotated', P4, { w: WROT, sparkle: 0, heads: 9 })
WR('twinkle', 'rotated', P4, { w: WROT, random: 0, density: 0.2 })
add('dissolve/w-rotated', { fx: 'dissolve', C: P4, o: { w: WROT, hold: 0.5 } })
add('procession/w-rotated', { fx: 'procession', C: P4, o: { w: WROT, hold: 0.7, fade: 0.3 } })
WR('juggle', 'rotated', P4, { w: WROT, dots: 12 }, { mode: 'step', outliers: 0.002 })
// shuffle: each step weighted among the colors other than the last; a heavy color then alternates
WR('procession', 'shuffle-heavy', P3, { w: [8, 1, 1], shuffle: true, hold: 0.1, fade: 0.05, style: 'cut' }, { frames: 300, every: 5 })
WR('procession', 'shuffle-5', P5, { w: W5, shuffle: true, hold: 0.15, fade: 0.1, style: 'dark' }, { frames: 300, every: 5 })
add('procession/shuffle-walks', { fx: 'procession', C: P5, o: { shuffle: true, hold: 0.1, fade: 0.17 } }) // sample times: walks of up to 181 steps and restarts after > 1000
add('glints/w-palette', { fx: 'spread', over: 'glints', C: P5, o: { w: W5, glintColor: 'palette', glintRate: 2, glintBurst: 0.5, glintBurstColor: 'same' } }, { mode: 'rng' })
add('glints/w-palette-seq', { fx: 'spread', over: 'glints', seq: [['FF0000', 3], ['off', 1], ['00A000', 3]], o: { w: [3, 1], glintColor: 'palette', glintRate: 1 } }, { mode: 'rng' })

// Twins: weights that must change nothing (even, wrong length, all clamped to 0.001, within 1e-6).
// fx.js must give identical frames for both (checked below), and the engine is compared to it.
const twins = []
const twin = (a, b, fx, C, o, opt = {}) => { add(a, { fx, C, o }, opt); add(b, { fx, C, o: { ...o, w: opt.w } }, opt); twins.push([a, b]) }
twin('twinkle/w-none', 'twinkle/w-even', 'twinkle', P5, { burst: 0.4, random: 0.6, density: 0.3 }, { w: [2, 2, 2, 2, 2] })
twin('aurora/w-none', 'aurora/w-even', 'aurora', P5, {}, { w: [0.3, 0.3, 0.3, 0.3, 0.3] })
twin('wander/w-none', 'wander/w-near-even', 'wander', P3, { swapEvery: 1 }, { mode: 'rng', w: [1, 1.0000005, 1] })
twin('rain/w-none', 'rain/w-length', 'rain', P5, { rate: 8 }, { mode: 'rng', w: [5, 1, 3] })
twin('procession/w-none', 'procession/w-clamped', 'procession', P3, { hold: 0.4, fade: 0.2 }, { mode: 'rng', w: [0, -2, 0.0005] })

// ---------- background layer (bg, or the one base color; bgMove, bgSpeed, bgRoom)
const BG1 = ['0A1A40'], BG3 = ['FF0000', '00FF40', '2040FF'], BG6 = ['FF0000', 'FFC500', '00FF40', '00E4FF', '2040FF', 'AF00FF']
const DOTS = [['FFCB84', 1], ['off', 3]]
const BG = (nm, look, opt) => add('bg/' + nm, look, opt)
for (const mv of ['still', 'drift', 'breathe', 'aurora']) {
  BG(mv + '-1', { fx: 'spread', seq: DOTS, bg: BG1, o: { bgMove: mv } })
  BG(mv + '-3', { fx: 'spread', seq: DOTS, bg: BG3, o: { bgMove: mv, baseLevel: 0.6 } })
  BG(mv + '-3-run', { fx: 'none', bg: BG3, o: { bgMove: mv, bgSpeed: 3 } }, { mode: 'step', frames: 400, every: 25 })
}
BG('still-6-n300', { fx: 'none', bg: BG6, o: {} }, { n: 300 })
BG('drift-6-fast', { fx: 'chase', seq: [['FFF3E4', 2], ['off', 6]], bg: BG6, o: { bgMove: 'drift', bgSpeed: 20, baseLevel: 0.3 } })
BG('drift-2-slow', { fx: 'none', bg: ['FF0000', '0000FF'], o: { bgMove: 'drift', bgSpeed: 0.05 } })
BG('breathe-1-fast', { fx: 'none', bg: ['3B6EFF'], o: { bgMove: 'breathe', bgSpeed: 20 } })
BG('aurora-6-n300', { fx: 'none', bg: BG6, o: { bgMove: 'aurora', bgSpeed: 2 } }, { n: 300 })
BG('aurora-1-fast', { fx: 'none', bg: ['3B6EFF'], o: { bgMove: 'aurora', bgSpeed: 20, baseLevel: 0.5 } })
BG('aurora-2-run', { fx: 'none', bg: ['00FF90', 'A000FF'], o: { bgMove: 'aurora', bgSpeed: 5 } }, { mode: 'step', frames: 400, every: 25 })
// short strands: more colors than lights, fewer lights than aurora knots, a few lights a color
for (const n of [1, 2, 5, 17, 40]) {
  BG('still-6-n' + n, { fx: 'none', bg: BG6, o: {} }, { n })
  BG('drift-6-n' + n, { fx: 'none', bg: BG6, o: { bgMove: 'drift', bgSpeed: 4 } }, { n })
  BG('aurora-6-n' + n, { fx: 'none', bg: BG6, o: { bgMove: 'aurora', bgSpeed: 4 } }, { n })
  BG('aurora-1-n' + n, { fx: 'none', bg: BG1, o: { bgMove: 'aurora' } }, { n })
}
BG('aurora-3-n1000', { fx: 'none', bg: BG3, o: { bgMove: 'aurora' } }, { n: 1000 })
BG('drift-3-n1000', { fx: 'none', bg: BG3, o: { bgMove: 'drift', bgSpeed: 7 } }, { n: 1000 })
// room: gaps opened in effects that light every bulb, and in twinkle
for (const room of [0.1, 0.3, 0.5, 0.9]) {
  BG('room-aurora-' + room, { fx: 'aurora', C: ['00FF7F', '00BFFF', '8A2BE2'], bg: BG1, o: { bgRoom: room } })
  BG('room-wander-' + room, { fx: 'wander', C: P5, bg: BG3, o: { bgRoom: room, bgMove: 'drift' } }, { mode: 'rng' })
  BG('room-twinkle-' + room, { fx: 'twinkle', C: P5, bg: BG3, o: { bgRoom: room, bgMove: 'aurora', baseLevel: 0.4 } })
}
BG('room-spread-base', { fx: 'spread', seq: CANE, base: '3B6EFF', o: { bgRoom: 0.4, baseLevel: 0.5 } })
BG('room-glints', { fx: 'chase', over: 'glints', seq: CANE, bg: BG3, o: { bgRoom: 0.25, bgMove: 'breathe' } }, { mode: 'rng' })
BG('room-max-n300', { fx: 'procession', C: P5, bg: BG6, o: { bgRoom: 0.9, bgMove: 'aurora' } }, { n: 300 })
// one base color with the new settings; bg wins over base; "off" entries and colors past the sixth are dropped; dim colors
BG('base-breathe', { fx: 'spread', seq: DOTS, base: '3B6EFF', o: { bgMove: 'breathe', baseLevel: 0.5 } })
BG('base-aurora', { fx: 'twinkle', C: P5, base: '0A1A40', o: { bgMove: 'aurora' } })
BG('bg-over-base', { fx: 'spread', seq: DOTS, base: 'FF0000', bg: ['00FF00', '0000FF'], o: {} })
BG('bg-dim-off-many', { fx: 'spread', seq: DOTS, bg: ['FF0000*0.5', 'off', '00FF00', '0000FF', 'FFFF00', '00FFFF', 'FF00FF', 'FFFFFF'], o: { bgMove: 'drift' } })
// Twins: a look with base, and one with bgMove drift on one color, play exactly as bg with that one color;
// room 0 and the movement settings with nothing to move change nothing.
const bgTwins = [
  ['spread/base-glow', 'bg/twin-bg1', { fx: 'spread', seq: [['FFCB84', 1], ['off', 3]], bg: ['3B6EFF'], o: { baseLevel: 0.5 } }],
  ['spread/base-glow', 'bg/twin-drift1', { fx: 'spread', seq: [['FFCB84', 1], ['off', 3]], base: '3B6EFF', o: { baseLevel: 0.5, bgMove: 'drift', bgSpeed: 9, bgRoom: 0 } }],
  ['spread/base-faint', 'bg/twin-empty-bg', { fx: 'spread', seq: [['FF0000', 2], ['off', 6]], base: '00FF40', bg: [], o: { baseLevel: 0.02, fadeLen: 2 } }],
  ['aurora/default', 'bg/twin-no-bg-room', { fx: 'aurora', C: ['00FF7F', '00BFFF', '8A2BE2'], o: { bgRoom: 0.5, bgMove: 'aurora' } }],
  ['aurora/default', 'bg/twin-level0-room', { fx: 'aurora', C: ['00FF7F', '00BFFF', '8A2BE2'], bg: BG3, o: { bgRoom: 0.5, baseLevel: 0 } }],
]
for (const [, b, look] of bgTwins) add(b, look)

// ---------- simple effects (solid, gradient, static, blends)
// The engine keeps gradient's and static's lights and blends' palette table as whole screen values
// (bytes): up to half an output step, 0.0043 of linear light at full brightness. Hence tol 5e-3.
const SIMPLE_TOL = 5e-3
const POS5 = [0.04, 0.22, 0.5, 0.71, 0.93], SP5 = [0.06, 0.12, 0.03, 0.2, 0.08]
const S = (name, look, opt = {}) => add(name, { o: {}, ...look }, { tol: SIMPLE_TOL, ...opt })
add('solid/default', { fx: 'solid', C: P5, o: {} })
add('solid/dim', { fx: 'solid', C: ['FF8000*0.4', '00FF00'], base: '3B6EFF', o: {} })
add('solid/from-seq', { fx: 'solid', seq: [['off', 2], ['2040FF', 3]], o: {} })
add('solid/glints', { fx: 'solid', over: 'glints', C: ['102040'], o: { glintRate: 2 } }, { mode: 'rng' })
S('gradient/default', { fx: 'gradient', C: P5 })
S('gradient/one-color', { fx: 'gradient', C: ['FF9700'] })
S('gradient/two-n300', { fx: 'gradient', C: ['FF0000', '0000FF'] }, { n: 300 })
S('gradient/ignores-bg', { fx: 'gradient', C: P3, base: 'FF0000', bg: ['00FF00', '0000FF'], pos: [0.9, 0.1, 0.5], o: { w: [1, 5, 2], bgMove: 'drift', bgRoom: 0.5 } })
for (const n of [1, 2, 3, 7, 1000]) S('gradient/n' + n, { fx: 'gradient', C: P5 }, { n })
S('static/ramp', { fx: 'static', C: P5, pos: [0, 0.25, 0.5, 0.75, 1] })
S('static/ramp-inset', { fx: 'static', C: P5, pos: POS5, o: { w: SP5 } })
S('static/ramp-unsorted', { fx: 'static', C: P5, pos: [0.71, 0.04, 0.93, 0.22, 0.5] })
S('static/ramp-same-pos', { fx: 'static', C: P3, pos: [0.5, 0.5, 0.5] })
S('static/no-pos', { fx: 'static', C: P5 })
S('static/pos-wrong-length', { fx: 'static', C: P5, pos: [0.2, 0.8] })
S('static/one-color', { fx: 'static', C: ['FF9700'], pos: [0.3] })
S('static/spikes', { fx: 'static', C: P5, pos: POS5, base: '0A1A40', o: { w: SP5 } })
S('static/spikes-black', { fx: 'static', C: P5, pos: POS5, base: '000000', o: { w: SP5 } })
S('static/spikes-no-spread', { fx: 'static', C: P5, pos: POS5, base: '0A1A40' })
S('static/spikes-no-pos', { fx: 'static', C: P3, base: '202020', o: { w: [0.3, 0.1, 0.05] } })
S('static/spikes-overlap', { fx: 'static', C: P5, pos: [0.3, 0.35, 0.4, 0.45, 0.98], base: '3B6EFF', o: { w: [0.4, 0.3, 0.5, 0.2, 0.1] } })
S('static/spikes-thin', { fx: 'static', C: P3, pos: [0.2, 0.5, 0.8], base: '3B6EFF', o: { w: [0, 0.001, -3] } }, { n: 300 })
S('static/bg-first-is-fill', { fx: 'static', C: P3, pos: [0.2, 0.5, 0.8], base: 'FF0000', bg: ['0A1A40', '00FF00'], o: { w: [0.1, 0.1, 0.1], baseLevel: 0, bgMove: 'aurora', bgRoom: 0.5 } })
S('static/dim-colors', { fx: 'static', C: ['FF3500*0.3', '00FF00', '2040FF*0.6'], pos: [0.2, 0.5, 0.8], base: '101010*0.5', o: { w: [0.2, 0.2, 0.2] } })
for (const n of [1, 2, 9, 256, 257, 1000]) S('static/spikes-n' + n, { fx: 'static', C: P5, pos: POS5, base: '0A1A40', o: { w: SP5 } }, { n })
S('static/thunder', { fx: 'static', over: 'thunder', C: P5, pos: POS5, base: '0A1A40', o: { w: SP5, every: 1 } }, { mode: 'rng', frames: 200, every: 10 })
const BL = (nm, look, opt = {}) => S('blends/' + nm, { fx: 'blends', ...look }, { mode: 'rng', ...opt })
BL('default', { C: P5, pos: POS5, o: { w: SP5 } }, { frames: 300, every: 20 })
BL('spikes', { C: P5, pos: POS5, base: '0A1A40', o: { w: SP5 } }, { frames: 300, every: 20 })
BL('crisp', { C: P5, pos: POS5, base: '0A1A40', o: { w: SP5, soft: 0 } })
BL('soft', { C: P5, pos: POS5, o: { w: SP5, soft: 1 } }, { frames: 300, every: 20 })
// the look's speed: t and dt already carry it, and the softness stays in real time
BL('speed-slow', { C: P5, pos: POS5, base: '0A1A40', speed: 0.2, o: { w: SP5 } }, { dt: 0.0337 * 0.2, frames: 300, every: 20 })
BL('speed-fast', { C: P5, pos: POS5, speed: 8, o: { w: SP5, soft: 0.8 } }, { dt: 0.0337 * 8, frames: 300, every: 20 })
BL('n5', { C: P3, pos: [0.2, 0.5, 0.8], base: '202020' }, { n: 5 })
BL('n300', { C: P5, pos: POS5, base: '0A1A40', o: { w: SP5 } }, { n: 300 })
BL('one-color', { C: ['FF9700'] })
BL('big-dt', { C: P5, pos: POS5, o: { w: SP5 } }, { dt: 0.13, frames: 80, every: 8 })
BL('glints', { over: 'glints', C: P5, pos: POS5, base: '0A1A40', o: { w: SP5, glintRate: 1 } })

// ---------- settings added to bring every effect up to Twinkle's depth (warm fade, variety, out of step,
// run from the other end, ...): the cases gen-golden.js (Android) has for them, then each setting on its own
const G3 = ['FF3500', '00FF00', '2040FF'], JACK = [['FF8000', 4], ['off', 1], ['AF00FF', 2], ['off', 1]], HB = [['FF0000', 3], ['FF5A9F', 3]]
// mirrors of gen-golden.js
add('spread/shimmer-warm', { fx: 'spread', seq: CANE, o: { shimmer: 0.8, shimmerCycle: 2 } })
add('breathe/out-of-step-warm', { fx: 'breathe', seq: CANE, o: { outOfStep: 0.7, depth: 1 } })
add('breathe/length-variety-flip', { fx: 'breathe', seq: JACK, o: { durVar: 0.8, waves: 1.5, flip: true, period: 2.5 } })
add('heartbeat/waves-warm', { fx: 'heartbeat', seq: HB, o: { waves: 1 } })
add('heartbeat/out-of-step-flip', { fx: 'heartbeat', seq: [['FF0000', 3], ['FFF3E4', 3]], o: { outOfStep: 1, waves: 0.5, flip: true, rest: 0 } })
add('aurora/crest-wobble-blend', { fx: 'aurora', C: ['00FF90', '0060FF', 'A000FF'], o: { crest: 6, wobble: 0.9, blend: 0.2 } })
add('aurora/broad-hard-flip', { fx: 'aurora', C: P5, o: { crest: 0.3, wobble: 0, blend: 0, flip: true, w: [5, 1, 1, 0.4, 2] } })
R('wicks', 'density-size-variety', P3, { density: 0.4, size: 3, peakVar: 0.8 })
R('candles', 'calm-gusts', ['FFF4E4', 'FFC500'], { night: 4, calm: 0.8, gust: 90 }, { frames: 300, every: 20 })
R('trail', 'variety-keep-warm', P5, { heads: 5, speedVar: 0.8, peakVar: 0.6, keep: true, tail: 1.5 })
R('trail', 'bounce-variety', G3, { bounce: true, heads: 3, speedVar: 1, keep: true })
R('burst', 'variety-warm', P5, { rate: 6, sizeVar: 0.8, fadeCurve: 0.5, flashSize: 7 }, { frames: 300, every: 20 })
R('burst', 'tail-flash1', G3, { rate: 6, fadeCurve: 5, flashSize: 1, twoColor: false }, { frames: 300, every: 20 })
add('procession/sweep-flip', { fx: 'procession', C: P5, o: { style: 'wipe', flip: true } })
add('procession/center-flip', { fx: 'procession', C: G3, o: { style: 'center', flip: true, edge: 6 } })
add('procession/dark-warm', { fx: 'procession', C: P5, o: { style: 'dark' } })
for (const shape of ['smooth', 'late', 'early']) add('wipe/pace-' + shape, { fx: 'wipe', C: G3, o: { shape, edge: 4 } })
add('wipe/clear', { fx: 'wipe', C: G3, o: { clear: true, style: 'oneway' } })
add('wipe/clear-center-flip', { fx: 'wipe', C: P5, o: { clear: true, style: 'center', flip: true, pause: 1, edge: 3 } })
add('wipe/stack-flip', { fx: 'wipe', C: G3, o: { style: 'stack', speed: 60, flip: true } }, { mode: 'step', n: 12, frames: 300, every: 15 })
R('eyes', 'fadeout-blink-warm', G3, { count: 4, fadeOut: 2, blinkLen: 0.5, blinkEvery: 1.2, peakVar: 0.7, life: 3 }, { frames: 300, every: 20 })
R('snow', 'wind-variety-warm', G3, { wind: -6, size: 4, sizeVar: 0.9, peakVar: 0.5, density: 3 })
R('drip', 'flip-splash-warm', G3, { cycle: true, every: 0.3, swell: 0.4, splashSize: 7, flip: true }, { frames: 300, every: 20 })
R('fire', 'palette-two', ['FF0000', 'FFC500'], { colors: 'palette' })
R('fire', 'fire-colors-flip', P5, { colors: 'fire', origin: 'one', flip: true })
R('fireflies', 'hold-curve-fixed-warm', P5, { count: 3, hold: 0.8, fadeCurve: 3, fixed: true, drift: 4 }, { frames: 300, every: 20 })
R('fireflies', 'soft-tail', G3, { count: 2, fadeCurve: 0.4, hold: 0.2 }, { frames: 300, every: 20 })
R('wander', 'flip', P5, { flip: true })
R('rain', 'size-variety-flip-warm', P5, { rate: 10, size: 4, peakVar: 0.7, flip: true, pool: 6 }, { frames: 300, every: 20 })
R('murmuration', 'variety-warm', P5, { flocks: 6, peakVar: 0.9 })
// each setting on its own, and next to others it shares code with
add('spread/warm-no-shimmer', { fx: 'spread', seq: CANE, o: { fadeLen: 2 } })
add('spread/shimmer-warm-off-gaps', { fx: 'spread', seq: JACK, o: { shimmer: 1, shimmerCycle: 0.4 } })
add('breathe/out-of-step', { fx: 'breathe', seq: CANE, o: { outOfStep: 1, shape: 'even' } })
add('breathe/length-variety', { fx: 'breathe', C: P5, o: { durVar: 1, holdTop: 0.5, holdBottom: 1 } }, { tolBig: 1e-2 })
add('breathe/warm', { fx: 'breathe', seq: CANE, o: {} })
add('breathe/warm-waves', { fx: 'breathe', seq: JACK, o: { waves: 3, depth: 1, shape: 'late' } })
add('breathe/flip-waves', { fx: 'breathe', seq: CANE, o: { flip: true, waves: 1 } })
add('heartbeat/waves', { fx: 'heartbeat', C: ['FF0010', 'FF6070'], o: { waves: 3, sharp: 0.3 } })
add('heartbeat/out-of-step', { fx: 'heartbeat', C: ['FF0010', 'FF6070'], o: { outOfStep: 0.4 } })
add('heartbeat/warm', { fx: 'heartbeat', C: ['FFF3E4'], o: { rest: 0.05 } })
add('aurora/crest1', { fx: 'aurora', C: ['00FF7F', '00BFFF', '8A2BE2'], o: { crest: 1 } })
add('aurora/crest8-narrow', { fx: 'aurora', C: ['00FF7F', '00BFFF', '8A2BE2'], o: { crest: 8, scale: 0.2 } })
add('aurora/blend-half', { fx: 'aurora', C: P5, o: { blend: 0.5, drift: 3 } })
add('aurora/wobble1', { fx: 'aurora', C: P5, o: { wobble: 1, drift: 2 } })
add('aurora/still-no-wobble', { fx: 'aurora', C: ['00FF7F', '00BFFF', '8A2BE2'], o: { wobble: 0, drift: 0, ripple: 0, blend: 0.7 } })
add('aurora/w-blend', { fx: 'aurora', C: P5, o: { w: W5, blend: 0.3, crest: 3 } })
R('wicks', 'density', P3, { density: 0.25 })
R('wicks', 'size', P3, { size: 4, w: [6, 2, 2] }, { n: 158 })
R('wicks', 'peak-variety', P3, { peakVar: 1, gust: 30 })
R('wicks', 'size-big-sparse', P3, { size: 30, density: 0.5, peakVar: 0.3 }, { n: 300 })
R('candles', 'gusts', ['FFF4E4'], { gust: 120, calm: 1, night: 8 })
R('trail', 'speed-variety', P5, { speedVar: 0.6, sparkle: 0, heads: 6 })
R('trail', 'peak-variety', P5, { peakVar: 1, whiteHead: true, headSize: 3 })
R('trail', 'keep', P4, { keep: true, w: WF, heads: 4, sparkle: 0 })
R('trail', 'warm', ['FFF3E4', 'DCE8FF'], { tail: 3 })
R('trail', 'warm-crackle', P5, { sparkle: 1, speed: 80 })
R('trail', 'bounce-speed-variety-rev', P5, { bounce: true, speedVar: 0.4, dir: 'rev', heads: 4, sparkle: 0.3 })
R('burst', 'size-variety', P5, { sizeVar: 1, rate: 5, size: 30 })
R('burst', 'fade-curve1', P5, { fadeCurve: 1, rate: 4 })
R('burst', 'flash-even', P5, { flashSize: 4, rate: 8 })
R('burst', 'flash-wide-no-flash', P5, { flashSize: 31, flash: false, rate: 8 })
R('burst', 'flash-wide', P5, { flashSize: 31, rate: 3 })
R('burst', 'warm', ['FFF3E4', 'DCE8FF'], { rate: 5, crackle: 0.8 })
add('procession/dark-warm-late', { fx: 'procession', C: ['FFF3E4', 'DCE8FF', 'FF0000'], o: { style: 'dark', shape: 'late', fade: 2, hold: 1 } })
add('procession/cross-flip', { fx: 'procession', C: P5, o: { flip: true } })
for (const shape of ['smooth', 'late', 'early']) add('wipe/pace-ends-' + shape, { fx: 'wipe', C: P5, o: { shape, speed: 60 } })
add('wipe/pace-center-early', { fx: 'wipe', C: P5, o: { shape: 'early', style: 'center', edge: 10, pause: 3 } })
add('wipe/pace-forever', { fx: 'wipe', C: P5, o: { shape: 'smooth', pause: 1e9, speed: 0.5 } })
add('wipe/clear-ends', { fx: 'wipe', C: P5, o: { clear: true, speed: 50, edge: 6 } })
add('wipe/clear-pace-flip', { fx: 'wipe', C: P5, o: { clear: true, shape: 'late', flip: true, style: 'oneway', pause: 0.5 } })
add('wipe/flip', { fx: 'wipe', C: P5, o: { flip: true, edge: 5 } })
add('wipe/w-clear', { fx: 'wipe', C: P5, o: { w: W5, clear: true, speed: 37, edge: 2 } })
add('wipe/stack-shape-clear-ignored', { fx: 'wipe', C: G3, o: { style: 'stack', speed: 200, shape: 'late', clear: true } }, { mode: 'step', n: 60, frames: 400, every: 20 })
R('eyes', 'fade-out', P5, { fadeOut: 3, fadeIn: 0.3, count: 3, life: 4 }, { frames: 300, every: 20 })
R('eyes', 'blink-long', P5, { blinkLen: 3, blinkEvery: 2, count: 3 }, { frames: 300, every: 20 })
R('eyes', 'blink-short', P5, { blinkLen: 0.03, blinkEvery: 0.3, count: 3 }, { frames: 300, every: 20 })
R('eyes', 'peak-variety', P5, { peakVar: 1, count: 5, life: 2 }, { frames: 300, every: 20 })
R('eyes', 'peak-variety-forever', P5, { peakVar: 0.5, count: 5, life: 1e9, size: 2 })
R('eyes', 'warm', ['FFF3E4'], { count: 4, fadeIn: 1, life: 3 }, { frames: 300, every: 20 })
R('snow', 'wind', P5, { wind: 20, drift: 0 })
R('snow', 'wind-back-gusts', P5, { wind: -20, gust: 60 }, { frames: 300, every: 20 })
R('snow', 'size-variety', P5, { size: 8, sizeVar: 1 })
R('snow', 'size-variety-small', P5, { size: 1, sizeVar: 1 })
R('snow', 'peak-variety', P5, { peakVar: 1, tw: 0.2 })
R('snow', 'warm', ['FFF3E4'], { size: 3 })
R('drip', 'splash1', ['9FD8FF'], { splashSize: 1, every: 0.4, gravity: 4 }, { frames: 300, every: 20 })
R('drip', 'splash30', ['9FD8FF'], { splashSize: 30, every: 0.4, gravity: 4 }, { frames: 300, every: 20 })
R('drip', 'warm', ['FFF3E4'], { every: 0.5 }, { frames: 300, every: 20 })
R('drip', 'flip', P5, { flip: true, cycle: true, every: 0.4, gravity: 3 }, { frames: 300, every: 20 })
R('fire', 'palette-one', ['FF4A00'], { colors: 'palette' })
R('fire', 'fire-colors', P5, { colors: 'fire' })
R('fire', 'auto-three', G3, { colors: 'auto' })
R('fire', 'flip-center', G3, { flip: true, origin: 'center' })
R('fireflies', 'hold', P5, { hold: 2, count: 2 }, { frames: 300, every: 20 })
R('fireflies', 'hold-hops', P5, { hold: 0.5, drift: 30, count: 3 }, { frames: 200, every: 10, seed: 3 })
R('fireflies', 'fade-curve', P5, { fadeCurve: 6, count: 2 }, { frames: 300, every: 20 })
R('fireflies', 'fixed', P5, { fixed: true, count: 3 }, { frames: 300, every: 20 })
R('fireflies', 'w-fixed', P5, { w: W5, fixed: true, count: 3 }, { frames: 300, every: 20 })
R('fireflies', 'warm', ['FFF3E4', 'DCE8FF'], { count: 3, drift: 2 }, { frames: 300, every: 20 })
R('fireflies', 'flip', P5, { flip: true, count: 3 })
R('rain', 'size', P5, { size: 8, rate: 4 })
R('rain', 'size-big', P5, { size: 30, rate: 2, gravity: 0.3 }, { n: 60 })
R('rain', 'peak-variety', P5, { peakVar: 1, rate: 8, pool: 10 })
R('rain', 'warm', ['FFF3E4'], { rate: 6, trail: 1, pool: 8 })
R('rain', 'flip', P5, { flip: true, rate: 6 })
R('murmuration', 'peak-variety', P5, { peakVar: 1, flocks: 8 })
R('murmuration', 'warm', ['FFF3E4', 'DCE8FF'], { size: 3 })
R('wander', 'w-flip', P5, { w: W5, flip: true, restless: 1 })
// flip is generic: renderLook reverses whatever the effect drew, before the background and the overlay
add('twinkle/flip', { fx: 'twinkle', C: P5, o: { flip: true, density: 0.4 } })
add('chase/flip-bg', { fx: 'chase', seq: [['FFF3E4', 2], ['off', 6]], bg: ['FF0000', '0000FF'], o: { flip: true, bgMove: 'drift' } })
add('glints/over-flipped-breathe', { fx: 'breathe', over: 'glints', seq: CANE, o: { flip: true, waves: 2, glintRate: 1 } }, { mode: 'rng' })
R('rain', 'flip-n1', P5, { flip: true, rate: 8 }, { n: 1 })
R('rain', 'flip-n2', P5, { flip: true, rate: 8, size: 2 }, { n: 2 })
// Size and size variety for the effects made of separate things (the app's FxGoldenTest has the same looks)
R('fireflies', 'size-variety-soft', P5, { count: 3, size: 5, sizeVar: 0.8, soft: 0.6, drift: 3 }, { n: 40, frames: 150, every: 10 })
R('fireflies', 'size-even-warm', G3, { count: 2, size: 4, soft: 0, hold: 0.5 }, { n: 40, frames: 150, every: 10 })
R('wicks', 'size-variety', P5, { size: 6, sizeVar: 0.9, density: 0.7 })
R('trail', 'head-size-variety', P5, { heads: 5, headSize: 6, sizeVar: 1 })
R('eyes', 'size-variety', G3, { count: 4, size: 4, sizeVar: 1, life: 3 }, { n: 60, frames: 300, every: 20 })
R('drip', 'size-variety', G3, { cycle: true, every: 0.3, swell: 0.4, size: 5, sizeVar: 0.8 }, { n: 40, frames: 150, every: 10 })
R('drip', 'size-warm', G3, { every: 0.5, size: 3 }, { n: 40, frames: 150, every: 10 })
R('embers', 'spark-size-variety', P5, { size: 6, sizeVar: 0.7, rate: 12 }, { n: 40, frames: 150, every: 10 })
R('rain', 'drop-size-variety', P5, { rate: 10, size: 6, sizeVar: 1 }, { n: 40, frames: 150, every: 10 })
R('murmuration', 'size-variety', P5, { flocks: 6, sizeVar: 1 }, { n: 60, frames: 120, every: 10 })
// Start point, wave randomness, spark reach and a whole-strand bed (the app's FxGoldenTest has the same looks)
R('wander', 'start-point', P5, { start: 0.5, restless: 0 }, { n: 40, frames: 150, every: 5 })
R('wander', 'start-point-scrambled', G3, { start: 1, scramble: 0.4, w: [3, 1, 1] }, { n: 40, frames: 150, every: 5 })
add('aurora/wave-randomness', { fx: 'aurora', C: ['00FF90', '0060FF', 'A000FF'], o: { chaos: 0.8 } }, { n: 60 })
add('aurora/wave-randomness-full-flip', { fx: 'aurora', C: P5, o: { chaos: 1, crest: 3, drift: 4, ripple: 0.3, flip: true } }, { n: 60 })
R('embers', 'reach-whole-bed', P5, { reach: 1, bed: 1e9, rate: 8 }, { n: 60, frames: 150, every: 10 })
R('embers', 'short-reach-palette', P5, { reach: 0.3, colors: 'palette', size: 3 }, { n: 60, frames: 150, every: 10 })
// blends' Start point (no draw for it), halfway and at the first color (the 8-step quadwave8 offset wraps)
BL('start-half', { C: P5, pos: POS5, o: { w: SP5, start: 0.5 } }, { frames: 60, every: 5 })
BL('start-first', { C: P5, pos: POS5, base: '0A1A40', o: { w: SP5, start: 1, soft: 0 } }, { frames: 60, every: 5 })
// blends' ripples (depth, width, drift) and fireflies' Travel variety and Keep heading (the app's FxGoldenTest has the same looks)
BL('ripple-shallow-narrow', { C: P5, pos: POS5, base: '0A1A40', o: { w: SP5, ripple: 0.4, rwidth: 7 } }, { frames: 300, every: 20 })
BL('ripple-none', { C: P5, pos: POS5, o: { w: SP5, ripple: 0 } }, { frames: 300, every: 20 })
BL('ripple-drift', { C: P5, pos: POS5, base: '0A1A40', o: { w: SP5, rmove: 1 } }, { frames: 300, every: 20 })
BL('ripple-drift-wide-start', { C: P5, pos: POS5, o: { w: SP5, rmove: 0.6, rwidth: 30, start: 0.5 } }, { frames: 300, every: 20 })
R('fireflies', 'travel-variety', P5, { drift: 3, driftVar: 1 }, { frames: 300, every: 20 })
R('fireflies', 'keep-heading', P5, { drift: 4, heading: 1, count: 0.5 }, { frames: 300, every: 20 })
R('fireflies', 'heading-variety-size-hold', P5, { drift: 2, heading: 0.7, driftVar: 0.6, size: 4, sizeVar: 0.5, hold: 1 }, { frames: 300, every: 20 })
// aurora's Drift randomness (sample times run to 1234.5 s)
add('aurora/drift-randomness', { fx: 'aurora', C: ['00FF90', '0060FF', 'A000FF'], o: { driftVar: 1 } })
add('aurora/drift-randomness-half-chaos-flip', { fx: 'aurora', C: P5, o: { driftVar: 0.5, drift: 6, chaos: 0.5, flip: true } })
// Pattern (spread) moving with Chase's motion settings (Travel speed above 0); the sample times run to 1234.5 s
add('spread/moving', { fx: 'spread', seq: [['FF0000', 3], ['FFFFFF', 2], ['off', 2]], o: { speed: 3, fadeLen: 1 } })
add('spread/moving-center-steps-shimmer', { fx: 'spread', seq: CANE, o: { speed: 5, dir: 'center', steps: true, shimmer: 0.5 } })
add('spread/moving-bounce-flip-gap', { fx: 'spread', C: P5, o: { speed: 2, dir: 'bounce', bounceLen: 9, flipEvery: 3, darkGap: 1 } })
add('spread/moving-blocks-rev', { fx: 'spread', C: P3, o: { blocks: true, speed: 12, dir: 'rev' } })

// ---------- layers: { layers: [...] }, each a look plus at / lvl / speed. Frames run in order; each
// layer has its own clock (dt * its speed) and its own random numbers (seed + its index).
const stacks = []
function stack(name, layers, opt = {}) { stacks.push({ name: 'layers/' + name, layers, n: opt.n || 157, frames: opt.frames || 160, every: opt.every || 16, tol: opt.tol || 3e-3, outliers: opt.outliers || 0, seed: opt.seed || 12345, dt: opt.dt || RNG_DT }) }
const TW = { fx: 'twinkle', C: P5, o: {} }, CHASE = { fx: 'chase', seq: CANE, o: { fadeLen: 2 } }
const STAT = { fx: 'static', C: P5, pos: POS5, base: '0A1A40', o: { w: SP5 } }
stack('one', [TW])
stack('one-empty-at', [{ ...TW, at: [] }])
// ranges, a single light, a level and a speed
stack('ranges', [CHASE, { ...TW, at: [[10, 40], [100, 120]], lvl: 0.7, speed: 2 }, { fx: 'solid', C: ['00FF40'], o: {}, at: [[121, 121]] }])
// a dark upper layer lets the lower one show: a sparse twinkle over a still palette
stack('dark-upper', [STAT, { fx: 'twinkle', C: ['FFFFFF'], o: { density: 0.1, rise: 0.05, fade: 0.4 } }], { tol: SIMPLE_TOL })
stack('dark-upper-eyes', [{ fx: 'aurora', C: ['00FF7F', '00BFFF', '8A2BE2'], o: {} }, { fx: 'eyes', C: ['FF2000', 'FFD000'], o: { count: 3 } }], { frames: 300, every: 20 })
// levels: a bottom layer on part of the strand at half level, upper layers from full down to 0
stack('lvl', [{ ...CHASE, at: [[30, 126]], lvl: 0.5 }, { fx: 'aurora', C: ['00FF7F', '00BFFF', '8A2BE2'], o: {}, at: [[0, 60]], lvl: 0.25 }, { fx: 'solid', C: ['FF0000'], o: {}, at: [[100, 156]], lvl: 0.1 }, { ...TW, lvl: 0 }])
// different speeds: the same comets at 0.3x and 4x, and a blends layer whose softness stays in real time
stack('speeds', [{ fx: 'trail', C: P5, o: { sparkle: 0 }, speed: 0.3 }, { fx: 'trail', C: P3, o: { sparkle: 0, dir: 'rev' }, speed: 4, at: [[40, 156]] }])
stack('speeds-blends', [{ fx: 'blends', C: P5, pos: POS5, base: '0A1A40', o: { w: SP5 }, speed: 5 }, { fx: 'wipe', C: P3, o: { edge: 3 }, speed: 0.5, at: [[0, 78]], lvl: 0.6 }], { tol: SIMPLE_TOL, frames: 300, every: 20 })
// four layers, with random effects each on their own stream
stack('four', [{ fx: 'blends', C: P5, pos: POS5, base: '0A1A40', o: { w: SP5 } }, { ...TW, at: [[0, 78]] }, { fx: 'fireflies', C: P3, o: { count: 3 }, at: [[79, 156]], lvl: 0.8, speed: 1.5 }, { fx: 'solid', C: ['FFFFFF'], o: {}, at: [[77, 79]] }], { tol: SIMPLE_TOL, frames: 300, every: 20 })
stack('four-moving', [{ fx: 'wander', C: P5, o: {} }, { fx: 'rain', C: P3, o: { rate: 6 }, lvl: 0.9 }, { fx: 'fireflies', C: P5, o: {}, speed: 2 }, { fx: 'spread', over: 'glints', seq: [['off', 1]], o: { glintRate: 1 } }], { frames: 300, every: 20 })
// a fifth layer is left out
stack('five', [CHASE, { ...TW, at: [[0, 30]] }, { fx: 'solid', C: ['FF0000'], o: {}, at: [[40, 50]] }, { fx: 'solid', C: ['00FF00'], o: {}, at: [[60, 70]] }, { fx: 'solid', C: ['FFFFFF'], o: {} }])
// ranges out of order, overlapping, touching, backwards, past both ends, and more than eight (the rest are not read)
stack('at-messy', [{ ...CHASE, at: [[100, 90], [20, 30], [25, 40], [41, 45], [-9, 3], [150, 400], [60, 60], [62, 62], [0, 156], [70, 80]] }, { ...TW, at: [[500, 600], [-5, -1]] }, { fx: 'solid', C: ['2040FF'], o: {}, at: [[156, 156], [0, 0]] }])
// a layer's overlay and its own background stay inside it
stack('own-bg-overlay', [{ fx: 'gradient', C: P5, o: {} }, { fx: 'spread', over: 'glints', seq: [['FFCB84', 1], ['off', 3]], bg: ['200000', '000020'], o: { glintRate: 1, bgMove: 'drift', baseLevel: 0.5 }, at: [[20, 90]] }, { fx: 'chase', over: 'thunder', seq: CANE, o: { every: 1 }, at: [[100, 156]], lvl: 0.8 }], { tol: SIMPLE_TOL, frames: 300, every: 20 })
// solid layers: black and level 0 show what is under them; one with an overlay
stack('solids', [{ fx: 'solid', C: ['FF3500*0.2'], o: {} }, { fx: 'solid', C: ['000000'], o: {}, at: [[0, 50]] }, { fx: 'solid', C: ['FFFFFF'], o: {}, at: [[60, 80]], lvl: 0 }, { fx: 'solid', over: 'glints', C: ['001030'], o: { glintRate: 2 }, at: [[90, 156]] }])
// short strands, and lights a layer leaves uncovered stay black
stack('n5', [{ ...TW, at: [[1, 2]] }, { fx: 'solid', C: ['FF0000'], o: {}, at: [[4, 9]], lvl: 0.5 }], { n: 5 })
stack('n1', [{ fx: 'solid', C: ['0000FF'], o: {} }, { ...TW, lvl: 0.5 }], { n: 1 })
stack('n300', [{ fx: 'aurora', C: ['00FF7F', '00BFFF', '8A2BE2'], o: {}, at: [[0, 149]] }, { fx: 'wicks', C: P3, o: {}, at: [[150, 299]] }, { fx: 'trail', C: P5, o: {}, lvl: 0.7 }], { n: 300 })
// flip works per layer, on the layer's own lights: a flipped wipe on two ranges, a flipped bottom layer on
// one run (drawn straight into the frame), and flipped layers over each other
stack('flip-ranges', [{ fx: 'wipe', C: P5, o: { edge: 2 } }, { fx: 'wipe', C: G3, o: { flip: true, edge: 2, speed: 30 }, at: [[10, 40], [100, 120]] }])
stack('flip-bottom-run', [{ fx: 'rain', C: P5, o: { flip: true, rate: 6 }, at: [[20, 99]] }, { fx: 'breathe', seq: CANE, o: { flip: true, waves: 1 }, at: [[100, 156]], lvl: 0.7 }], { frames: 300, every: 20 })
stack('flip-over-flip', [{ fx: 'aurora', C: P5, o: { flip: true, wobble: 0.6 } }, { fx: 'fireflies', C: G3, o: { flip: true, count: 3, hold: 0.5 }, at: [[0, 60]] }, { fx: 'heartbeat', C: ['FF0010'], o: { flip: true, waves: 1 }, at: [[61, 61], [70, 90]] }], { frames: 300, every: 20 })

// ---------- the newer effects' and settings' cases, a file each (golden_<name>.js exports a function
// taking these helpers). opt.mod: a patched copy of fx.js to compare against (see FIXED, SNOW above).
const fxPatched = (patch) => { const m = { exports: {} }; new Function('module', patch(fxSrc))(m); return m.exports }
for (const f of require('fs').readdirSync(__dirname).filter(f => /^golden_\w+\.js$/.test(f)).sort())
  require(path.join(__dirname, f))({ add, stack, seq, fxPatched, fxSrc, FX, P5, P3, P4, CANE, G3, SIMPLE_TOL, POS5, SP5, BG1, BG3, INF: FX.INF })

// ---------------------------------------------------------------- run
function xorshift(seed) {
  let x = seed >>> 0
  const step = () => { x ^= x << 13; x >>>= 0; x ^= x >>> 17; x ^= x << 5; x >>>= 0; return x }
  const r = () => (step() >>> 8) / 16777216
  r.u32 = step // the engine's rnd32()
  return r
}
const num = x => Number.isInteger(x) ? String(x) : x.toPrecision(9)
// A look as the lines the C++ side reads (it sets only these), and as fx.js gets it: the same
// numbers, all rounded to float.
function prep(src) {
  const look = JSON.parse(JSON.stringify(src))
  look.o = look.o || {}
  const lines = [`fx ${look.fx}`]
  if (look.over) lines.push(`over ${look.over}`)
  for (const h of look.C || []) lines.push(`C ${h}`)
  for (const [h, k] of look.seq || []) lines.push(`seq ${h} ${num(k)}`)
  if (look.base) lines.push(`base ${look.base}`)
  for (const h of look.bg || []) lines.push(`bg ${h}`)
  for (const x of look.pos || []) lines.push(`pos ${num(fr(x))}`)
  if (look.speed !== undefined) lines.push(`speed ${num(fr(look.speed))}`)
  // Picture's own picture: the look's img, and the file the C++ side reads it from (see PicFiles)
  if (look.img) {
    const { id, w, h, data } = look.img
    lines.push(`img ${id} ${w} ${h}`)
    const file = Buffer.alloc(8 + data.length)
    file.write('SPC1', 0, 'latin1'); file.writeUInt16LE(w, 4); file.writeUInt16LE(h, 6); Buffer.from(data).copy(file, 8)
    lines.push(`pic ${id} ${file.toString('hex')}`)
  }
  for (const [k, v] of Object.entries(look.o)) {
    if (k === 'glint') { for (const h of v) lines.push(`glint ${h}`); continue }
    if (k === 'w') { for (const x of v) lines.push(`w ${num(fr(x))}`); continue }
    if (typeof v === 'boolean') lines.push(`bool ${k} ${v ? 1 : 0}`)
    else if (typeof v === 'string') lines.push(`str ${k} ${v}`)
    else lines.push(`num ${k} ${num(fr(v))}`)
  }
  const o = {}
  for (const [k, v] of Object.entries(look.o)) o[k] = typeof v === 'number' ? fr(v) : Array.isArray(v) && typeof v[0] === 'number' ? v.map(fr) : v
  // (the old on/off "steps", and an old Pattern's blocks and fadeLen, are left for compile to turn into
  // marquee, layout and soft, which it does only when those are not set)
  for (const sp of [...(FX.SPEC[look.fx] || FX.SIMPLE[look.fx] || []), ...(FX.OSPEC[look.over] || []), ...FX.BGSPEC]) if (o[sp.k] === undefined && !(sp.k === 'marquee' && o.steps) && !(look.fx === 'spread' && ((sp.k === 'layout' && o.blocks) || (sp.k === 'soft' && o.fadeLen > 0)))) o[sp.k] = typeof sp.d === 'number' ? fr(sp.d) : sp.d
  for (const [k, v] of Object.entries(FALLBACK)) if (o[k] === undefined) o[k] = fr(v)
  const p = { ...look, o }
  if (look.pos) p.pos = look.pos.map(fr)
  if (look.speed !== undefined) p.speed = fr(look.speed)
  return { lines, p }
}
const vals = v => Array.from(v, x => x === 0 ? '0' : x.toPrecision(7)).join(' ')
const out = [], framesOf = {}
const realRandom = Math.random
for (const c of cases) {
  const { lines: lookLines, p } = prep(c.look)
  const look = c.look
  const lines = [`case ${c.name}`, `n ${c.n}`, `tol ${c.tol}`, `tolbig ${c.tolBig || c.tol}`, `outliers ${c.outliers}`, `seed ${c.seed}`, ...lookLines]
  const s = {}, v = new Float32Array(c.n * 3)
  Math.random = c.mode === 'rng' ? xorshift(c.seed) : () => { throw new Error(c.name + ': deterministic case used Math.random') }
  const frames = []
  if (c.mode === 'sample') for (const t of SAMPLE_T) frames.push([fr(t), fr(STEP_DT), 1])
  else {
    const dt = fr(c.dt || (c.mode === 'rng' ? RNG_DT : STEP_DT))
    for (let k = 1; k <= c.frames; k++) frames.push([fr(k * dt), dt, k % c.every === 0 || k === c.frames ? 1 : 0])
  }
  lines.push(`frames ${frames.length}`)
  for (const [t, dt, chk] of frames) {
    ;(c.mod || (c.fixed ? FIXED : look.fx === 'snow' ? SNOW : FX)).render(v, c.n, t, dt, s, p)
    lines.push(`f ${num(t)} ${num(dt)} ${chk}`)
    if (chk) lines.push(vals(v))
  }
  lines.push('end')
  out.push(lines.join('\n'))
  framesOf[c.name] = lines.slice(lines.findIndex(l => l.startsWith('frames '))).join('\n')
}
for (const [a, b] of [...twins, ...bgTwins]) if (framesOf[a] !== framesOf[b]) throw new Error(`fx.js: ${b} should play exactly like ${a}`)
// stacks: "layers K", then for each layer "layer", its "at first last" lines, "lvl" and its look;
// each frame is "F chk" and every layer's t and dt
for (const c of stacks) {
  const lines = [`case ${c.name}`, `n ${c.n}`, `tol ${c.tol}`, `tolbig ${c.tol}`, `outliers ${c.outliers}`, `seed ${c.seed}`, `layers ${c.layers.length}`]
  const layers = c.layers.map(L => {
    const { at, lvl, ...look } = L
    const { lines: ll, p } = prep(look)
    lines.push('layer')
    for (const r of at || []) lines.push(`at ${r[0]} ${r[1]}`)
    if (lvl !== undefined) { lines.push(`lvl ${num(fr(lvl))}`); p.lvl = fr(lvl) }
    if (at) p.at = at
    lines.push(...ll)
    return p
  })
  for (const L of layers) if (L.fx === 'snow' || L.fx === 'drip') throw new Error(c.name + ': snow and drip need their patched fx.js (see above), which stacks do not use')
  const st = { rnd: layers.map((L, k) => xorshift(c.seed + k)) }, v = new Float32Array(c.n * 3)
  Math.random = () => { throw new Error(c.name + ': a layer drew from the shared Math.random') }
  lines.push(`frames ${c.frames}`)
  const dts = layers.map(L => fr(fr(c.dt) * FX.layerSpeed(L)))
  for (let k = 1; k <= c.frames; k++) {
    const clocks = layers.map((L, j) => [fr(k * dts[j]), dts[j]]), chk = k % c.every === 0 || k === c.frames ? 1 : 0
    FX.renderLayers(v, c.n, layers, clocks, st)
    lines.push(`F ${chk} ${clocks.map(([t, d]) => `${num(t)} ${num(d)}`).join(' ')}`)
    if (chk) lines.push(vals(v))
  }
  lines.push('end')
  out.push(lines.join('\n'))
}
Math.random = realRandom
process.stdout.write(out.join('\n') + '\n')
process.stderr.write(`golden: ${cases.length} cases, ${stacks.length} stacks\n`)
