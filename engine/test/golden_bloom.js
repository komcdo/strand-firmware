// Bloom (fx.js bloom): patches that fly, burst, grow and shrink. Random, so every case runs frame by
// frame through the shared PRNG. 400 frames (13.5 s) at most: fx.js and the engine step the steering in
// 1/20 s from a running sum of dt (fx.js in double, the engine in float), and at frame 500 that sum lands
// on a whole step, where the two can disagree by one step and the random sequence comes apart.
module.exports = ({ add, P5, P3, P4 }) => {
  const B = (nm, C, o, opt = {}) => add('bloom/' + nm, { fx: 'bloom', C, o }, { mode: 'rng', frames: 400, every: 25, ...opt })
  B('default', P5, {})
  // approved looks
  B('approved-flash-gap', P5, { count: 8, edge: 2, flash: 0.6, gap: 0.8, grow: 1.27, sparkle: 0.3, together: 0.7 })
  B('approved-big-slow', P5, { flow: 0.5, grow: 3, rate: 5, size: 11.3, turn: 2 })
  B('crisp', P5, { edge: 0 })
  B('crisp-mix-wrap', P4, { edge: 0, overlap: 'mix', ends: 'wrap', rate: 40 })
  // a light whose cover lands on 0.5 (fx.js 0.4999986 at frame 162): float rounds it the other way, and its gap color eases from there
  B('mix', P5, { overlap: 'mix', rate: 30 }, { outliers: 0.001 })
  B('wrap', P3, { ends: 'wrap', flow: 3, together: 0.4 })
  B('pick-next', P5, { pick: 'next', rate: 60 })
  B('pick-any', P3, { pick: 'any', rate: 60, count: 5 })
  B('pick-diff-two', ['FF0000', '0040FF'], { rate: 60 })
  B('life-shrink', P5, { life: 2, shrink: 0.4, rate: 30 })
  B('life-long-shrink', P4, { life: 1, shrink: 6, rate: 20, size: 6 })
  B('minrun-0', P5, { minRun: 0, edge: 1 })
  B('minrun-2', P5, { minRun: 2, edge: 0.5 })
  B('minrun-6', P5, { minRun: 6, edge: 0 })
  B('variety', P5, { sizeVar: 1, speedVar: 0.8, edgeVar: 1, peakVar: 0.7, flow: 4 })
  B('push-hold', P5, { push: 3, hold: 0.5, rate: 40 })
  B('push-hold0', P3, { push: 1.5, hold: 0, rate: 40 })
  for (const gs of ['even', 'smooth', 'late']) B('grow-' + gs, P5, { growShape: gs, grow: 0.6, rate: 30 })
  B('n300', P5, { count: 20, flow: 2 }, { n: 300 })
  B('short', P3, { count: 3 }, { n: 9 })
  B('n2', P3, {}, { n: 2 })
  B('weighted', P5, { w: [5, 1, 3, 1, 2], rate: 30 })
  B('weighted-any', P4, { w: [2.5, 0.7, 1.3, 0.35], pick: 'any', rate: 30 })
  B('many', P5, { count: 40, rate: 120, flow: 5, turn: 30, wander: 1 })
  B('still', P3, { flow: 0, turn: 0, wander: 0 })
  B('flash-sparkle', P5, { flash: 1, sparkle: 1, gap: 1, grow: 2 })
}
