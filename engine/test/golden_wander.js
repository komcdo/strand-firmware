// Wander Blends (wblends) and the new Wander settings. Loaded by golden.js.
module.exports = ({ add, FX, P5, P3, SIMPLE_TOL, POS5, SP5 }) => {
  // wblends keeps blends' table as bytes (see the simple effects in golden.js): tol SIMPLE_TOL
  // With Stretch or Slide the zigzags move smoothly and a light's color index is floor() of a sum the
  // engine works out in float and fx.js in double: now and then one lands a whole step the other way for a
  // frame (a light past tol, by one table step). outliers allows 0.2% of values that.
  const WB = (nm, look, opt = {}) => add('wblends/' + nm, { fx: 'wblends', o: {}, ...look }, { tol: SIMPLE_TOL, mode: 'rng', outliers: look.o && (look.o.stretch || look.o.slide) ? 0.002 : 0, ...opt })
  const SPK = { C: P5, pos: POS5, base: '0A1A40' }
  WB('default', { C: P5, pos: POS5, o: { w: SP5 } }, { frames: 300, every: 20 })
  WB('default-fill', { ...SPK, o: { w: SP5 } })
  // each wandering setting on its own
  for (const [k, x] of [['pace', 1], ['regions', 0.5], ['breathe', 1], ['stretch', 0.7], ['slide', 0.6], ['uneven', 1]]) {
    WB(k, { ...SPK, o: { w: SP5, [k]: x } }, { frames: 300, every: 20 })
    WB(k + '-plain', { C: P5, o: { [k]: x * 0.5, soft: 0.2 } })
  }
  // the approved look
  WB('approved', { C: P5, pos: POS5, o: { w: SP5, blend: 0.68, breathe: 0.149, pace: 0.096, regions: 1, ripple: 1, rmove: 0.496, rwidth: 16, soft: 0.249, stretch: 0.332, uneven: 0.564 } }, { frames: 400, every: 20 })
  WB('approved-fill', { ...SPK, o: { blend: 0.68, breathe: 0.149, pace: 0.096, regions: 1, ripple: 1, rmove: 0.496, rwidth: 16, soft: 0.249, stretch: 0.332, uneven: 0.564 } })
  WB('crisp-blend0', { ...SPK, o: { w: SP5, blend: 0, regions: 0.3, slide: 0.3 } })
  WB('start', { C: P3, pos: [0.2, 0.5, 0.8], o: { start: 0.33, pace: 0.5, stretch: 0.5 } }, { frames: 300, every: 20 })
  WB('start-plain', { C: P3, pos: [0.2, 0.5, 0.8], o: { start: 0.33 } })
  WB('ripple-shallow-wide', { ...SPK, o: { ripple: 0.4, rwidth: 60, breathe: 0.8, uneven: 0.5, rmove: 1 } })
  WB('snap', { C: P5, o: { soft: 0, regions: 1, stretch: 1, slide: 1 } })
  WB('speed-fast', { ...SPK, speed: 8, o: { w: SP5, soft: 0.8, pace: 1, slide: 1 } }, { dt: 0.0337 * 8, frames: 300, every: 20 })
  WB('big-dt', { C: P5, pos: POS5, o: { w: SP5, stretch: 1, uneven: 1 } }, { dt: 0.13, frames: 80, every: 8 })
  WB('n300', { ...SPK, o: { w: SP5, pace: 0.3, regions: 0.3, breathe: 0.3, stretch: 0.3, slide: 0.3, uneven: 0.3 } }, { n: 300 })
  WB('n9', { C: P3, o: { regions: 1, stretch: 1 } }, { n: 9 })
  WB('one-color', { C: ['FF9700'], o: { pace: 1, regions: 1 } })

  // With none of its own settings on, wblends is blends frame for frame (it draws one more random
  // number, after blends' only one): checked here on fx.js, and the engine plays it through blends.
  const xs = seed => { let x = seed >>> 0; return () => { x ^= x << 13; x >>>= 0; x ^= x >>> 17; x ^= x << 5; x >>>= 0; return (x >>> 8) / 16777216 } }
  const real = Math.random
  for (const o of [{ w: SP5 }, { w: SP5, soft: 0.2, ripple: 0.5, rmove: 0.7, blend: 0.4 }]) {
    const run = fx => { Math.random = xs(777); const s = {}, v = new Float32Array(157 * 3), out = []; for (let k = 1; k <= 120; k++) { FX.render(v, 157, k * 0.0337, 0.0337, s, { fx, C: P5, pos: POS5, base: '0A1A40', o }); out.push(Array.from(v).join()) } return out.join() }
    const a = run('blends'), b = run('wblends')
    Math.random = real
    if (a !== b) throw new Error('fx.js: wblends with no wander should play exactly like blends')
  }
  WB('as-blends', { ...SPK, o: { w: SP5, soft: 0.2, ripple: 0.5, rmove: 0.7, blend: 0.4 } })
  add('blends/as-wblends', { fx: 'blends', ...SPK, o: { w: SP5, soft: 0.2, ripple: 0.5, rmove: 0.7, blend: 0.4 } }, { tol: SIMPLE_TOL, mode: 'rng' })

  // Wander's Color blending
  const WA = (nm, C, o, opt = {}) => add('wander/' + nm, { fx: 'wander', C, o }, { mode: 'rng', ...opt })
  WA('blend0', P5, { blend: 0 })
  WA('blend-half', P5, { blend: 0.5, swapEvery: 2 }, { frames: 300, every: 20 })
  WA('blend-half-weighted', P5, { blend: 0.5, w: [5, 1, 3, 1, 2], swapEvery: 2, restless: 1 }, { frames: 300, every: 20 })
  WA('scramble-full', P3, { scramble: 1, restless: 0, smooth: 0 })
  WA('n300', P5, { swapEvery: 3 }, { n: 300, frames: 300, every: 20 })
}
