// rblends (random start points): random, so every case runs frames in order through the shared PRNG.
// It eases in screen values like blends (kept as 1/256 screen steps on the controller, ~1e-4 of linear light).
// Long runs, so layers are born, grow, fade and are dropped.
module.exports = ({ add, P5, P3, P4, INF }) => {
  const RB = (nm, look, opt = {}) => add('rblends/' + nm, { fx: 'rblends', C: P5, ...look }, { mode: 'rng', frames: 600, every: 25, ...opt })
  RB('default', { o: {} }, { frames: 900, every: 30 })
  // the approved looks
  RB('approved-all-color', { base: '0A1A40', o: { front: 12, life: 2.48, rate: 60.1, reach: INF, send: 'all', spread: 2, under: 'color' } })
  RB('approved-slow-dark', { o: { ease: 'slow', fade: 3, front: 4, life: 8, rate: 30, reach: 15, reachVar: 0.5, under: 'dark' } })
  RB('approved-one-blends', { o: { flow: 1.5, front: 6.05, len: 40, life: 1.01, rate: 30, reach: 40.2, send: 'one', spread: 153, under: 'blends' } })
  // band width, crisp edges, the way the colors pour, hold
  RB('band', { o: { width: 6, rate: 60, spread: 10, front: 2 } })
  RB('band-crisp-reach', { o: { width: 4, rate: 50, spread: 6, reach: 30, front: 0, under: 'dark' } })
  RB('crisp', { o: { front: 0, rate: 40, spread: 5 } })
  RB('crisp-all-in', { o: { front: 0, rate: 40, send: 'all', way: 'in', len: 20 } })
  RB('all-in-blends', { o: { send: 'all', way: 'in', under: 'blends', rate: 30, flow: 3 } })
  RB('hold-half', { o: { send: 'all', hold: 0.5, rate: 30, len: 30 } })
  RB('hold-full', { o: { send: 'all', hold: 1, rate: 30, len: 30, under: 'blends' } })
  // picking the color
  RB('pick-next', { o: { pick: 'next', rate: 50, life: 4 } })
  RB('pick-any-all', { o: { pick: 'any', send: 'all', rate: 50 } })
  RB('pick-diff-two', { C: ['FF0000', '0033FF'], o: { pick: 'diff', rate: 50, life: 3, fade: 0.5 } })
  RB('one-color', { C: ['FF8000'], o: { rate: 50, life: 3, under: 'blends' } })
  // spread and reach
  RB('spread-inf', { o: { spread: INF, rate: 20, life: 2, fade: 1 } })
  RB('speed-reach-var', { o: { speedVar: 1, reachVar: 1, reach: 40, rate: 40, ease: 'slow' } })
  // smallest patch and softness
  RB('minrun-0', { o: { minRun: 0, rate: 60, front: 1 } })
  RB('minrun-2', { o: { minRun: 2, rate: 60, front: 0, life: 3, fade: 1, spread: 3 } })
  RB('minrun-8', { o: { minRun: 8, rate: 60, front: 2, life: 3, fade: 1 } })
  RB('soft-0', { o: { soft: 0, rate: 40 } })
  RB('soft-1', { o: { soft: 1, rate: 40, life: 3 } })
  RB('place-0', { o: { place: 0, rate: 30, life: 5 } })
  // other strands and palettes
  RB('n300', { o: { rate: 40, life: 6 } }, { n: 300 })
  RB('n7', { C: P3, o: { rate: 60, life: 2, spread: 3 } }, { n: 7 })
  RB('weighted', { C: P4, o: { w: [5, 1, 3, 1], rate: 40 } })
  // many layers: permanent colors that never roll off (band with a reach) reach fx.js's 80 and the oldest go;
  // permanent plain colors drop the ones hidden under newer ones
  RB('cap-80', { o: { rate: 240, width: 3, reach: 12, spread: 20, front: 1 } }, { frames: 900, every: 30 })
  RB('perm-hidden', { o: { rate: 240, spread: 15 } }, { frames: 700, every: 25 })
  RB('long-life-busy', { o: { rate: 240, life: 30, spread: 4, send: 'all' } }, { frames: 700, every: 25 })
}
