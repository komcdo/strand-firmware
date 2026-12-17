// Cases for the settings aurora, trail and eyes gained in fx.js (see golden.js for the helpers).
module.exports = ({ add, P5, P3, INF }) => {
  const AUR = ['00FF7F', '00BFFF', '8A2BE2']
  // aurora: Wobble (2-D noise), Drift randomness, Color blending, Wave randomness; stateless, sampled
  for (const [nm, o, n] of [
    ['wobble0-still', { wobble: 0, driftVar: 0 }], ['wobble1', { wobble: 1 }], ['wobble1-fast', { wobble: 1, drift: 20, scale: 0.3 }],
    ['driftvar0', { driftVar: 0 }], ['driftvar.3', { driftVar: 0.3 }], ['driftvar1', { driftVar: 1, drift: 5 }],
    ['blend0', { blend: 0 }], ['blend.3', { blend: 0.3, wobble: 0.8 }],
    ['chaos-flip', { chaos: 0.7, flip: true, wobble: 0.4 }], ['n300', { wobble: 0.7, driftVar: 0.5, chaos: 0.3 }, 300],
  ]) add('aurora/v6-' + nm, { fx: 'aurora', C: AUR, o }, { n })
  add('aurora/v6-weighted-wobble', { fx: 'aurora', C: P5, o: { wobble: 1, w: [5, 1, 3, 1, 2] } })

  // trail: comets keep their own pass (random spacing waits between passes, a random color each pass
  // unless keep); random sparkle, so compared through the shared random numbers
  const T = (nm, o, opt = {}) => add('trail/v6-' + nm, { fx: 'trail', C: P5, o }, { mode: 'rng', frames: 400, every: 20, ...opt })
  T('one', { heads: 1, speed: 80 })
  T('one-spread.5', { heads: 1, speed: 80, headSpread: 0.5 })
  T('one-spread1', { heads: 1, speed: 120, headSpread: 1, sparkle: 0 })
  T('spread1-keep', { heads: 4, speed: 90, headSpread: 1, keep: true })
  T('spread.5-new-colors', { heads: 3, speed: 90, headSpread: 0.5, keep: false, headSize: 3 })
  T('bounce-spread', { heads: 3, speed: 60, bounce: true, headSpread: 0.7 })
  T('both-spread', { heads: 6, speed: 70, dir: 'both', headSpread: 0.4, whiteHead: true })
  T('rev-variety', { heads: 5, speed: 50, dir: 'rev', headSpread: 0.3, speedVar: 0.6, peakVar: 0.5, sizeVar: 0.7, headSize: 5 })
  T('n300', { heads: 4, speed: 150, headSpread: 0.8 }, { n: 300 })
  T('weighted', { heads: 3, speed: 100, headSpread: 0.6, w: [5, 1, 3, 1, 2] })

  // eyes: a new pair only where it keeps a pair's width of dark to every other pair
  const E = (nm, C, o, opt = {}) => add('eyes/v6-' + nm, { fx: 'eyes', C, o }, { mode: 'rng', frames: 400, every: 20, ...opt })
  E('fill-up', ['FF2000', 'FFD000'], { count: 20, life: INF, blinkEvery: INF, size: 3, gap: 4 })
  E('fill-up-dying', ['FF2000', 'FFD000'], { count: 20, life: 2, size: 2, gap: 3, fadeIn: 0.2 })
  E('big', P3, { count: 8, size: 10, gap: 30, life: 6 })
  E('short-strand', ['FF2000'], { count: 5, size: 3, gap: 4, life: 1.5, fadeIn: 0.1 }, { n: 8 })
  E('one-slot', ['FF2000'], { count: 5, size: 3, gap: 4, life: 1.5, fadeIn: 0.1 }, { n: 10 })
  E('size-variety', P5, { count: 6, size: 6, gap: 3, sizeVar: 0.8, peakVar: 0.5 })
  E('n300', P5, { count: 10, size: 2, gap: 5 }, { n: 300 })
}
