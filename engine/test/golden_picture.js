// Picture (fx.js picture, pictureMeteors, picturePhoto): every pattern still and with Edge softness,
// Smallest patch, Tilt, Patch size, 1 to 5 colors and other strand lengths, in the look's colors (Colors
// "mine") and in its own (PIC_OWN); meteors through the shared random numbers; your own picture (pattern
// photo) from made-up images the test's files hold, in its own colors and matched to the look's.
const fs = require('fs'), path = require('path')
module.exports = ({ add, stack, fxPatched, P5, P3 }) => {
  // pquant's thresholds are numbers in strand_fx_picture.inc: they must still be fx.js's
  const F = fxPatched(src => src + '\nmodule.exports.__pq = pq; module.exports.__P = PICTURES')
  F.__P.camo(0, 0, 5); F.__P.digicamo(0, 0, 5)
  const inc = fs.readFileSync(path.join(__dirname, '../strand_fx_picture.inc'), 'utf8')
  for (const [name, pre] of [['CAMO_Q', 'camo'], ['DIGI_Q', 'digi']]) {
    const m = inc.match(new RegExp(name + '\\[3\\] = \\{([^}]*)\\}'))
    const got = m[1].split(',').map(x => Math.fround(parseFloat(x)))
    for (let j = 0; j < 3; j++) if (got[j] !== Math.fround(F.__pq[pre + j])) throw new Error(`strand_fx_picture.inc ${name}[${j}] is ${got[j]}, fx.js pquant('${pre}${j}') is ${F.__pq[pre + j]}: update it`)
  }
  // (Edge softness: a key on the other side of a patch's edge in float than in fx.js's double moves a light by a
  // third of its tap's share, in all 3 channels; 0.002 allows two such lights in 157 x 10 frames)
  const P = (nm, o, opt = {}, C = P5) => add('picture/' + nm, { fx: 'picture', C, o: { colors: 'mine', ...o } }, { outliers: o.soft > 0 ? 0.002 : 0.001, ...opt })
  const PATS = ['camo', 'digicamo', 'agate', 'glass', 'leopard', 'tartan', 'tiedye']
  for (const pattern of PATS) {
    P(pattern, { pattern })
    P(pattern + '-soft1.5', { pattern, soft: 1.5 })
    P(pattern + '-soft6', { pattern, soft: 6 })
    P(pattern + '-minrun1', { pattern, minRun: 1 })
    P(pattern + '-minrun5', { pattern, minRun: 5 })
    P(pattern + '-tilt30', { pattern, tilt: 30 })
    P(pattern + '-tilt-35-soft', { pattern, tilt: -35, soft: 2 })
    P(pattern + '-tilt-60-soft', { pattern, tilt: -60, soft: 0.5 })
    P(pattern + '-tilt60', { pattern, tilt: 60, minRun: 3 })
    P(pattern + '-size0.25', { pattern, size: 0.25 })
    P(pattern + '-size4', { pattern, size: 4, soft: 0.8 })
    for (const L of [1, 2, 3, 4]) P(pattern + '-C' + L, { pattern }, {}, P5.slice(0, L))
    P(pattern + '-n300', { pattern, soft: 1 }, { n: 300 })
    P(pattern + '-n60', { pattern, tilt: 15 }, { n: 60 })
    // frames in order (the caches carry over from frame to frame)
    P(pattern + '-run', { pattern, soft: 1.2, size: 1.3, tilt: 7 }, { mode: 'step', frames: 160, every: 16, dt: 0.0337 })
  }
  // Edge softness frame by frame at 43 and 60 frames a second: the next tap read a slice at a time
  const SP = ['camo', 'glass', 'tartan', 'tiedye', 'agate', 'leopard', 'digicamo']
  let sp = 0
  for (const soft of [0.3, 0.696, 1, 2]) for (const tilt of [0, 30]) {
    const pattern = SP[sp++ % SP.length], o = { pattern, soft, tilt, minRun: sp % 3 + 1 }
    P(`${pattern}-soft${soft}-tilt${tilt}-43fps`, o, { mode: 'step', frames: 220, every: 22, dt: 1 / 43 })
    P(`${pattern}-soft${soft}-tilt${tilt}-60fps`, o, { mode: 'step', frames: 300, every: 30, dt: 1 / 60, n: 100 })
  }
  // the controller's look: Picture over a solid color
  stack('solid-soft-camo', [{ fx: 'solid', C: ['0A1A40'], o: {} }, { fx: 'picture', C: P5, o: { pattern: 'camo', soft: 0.696, tilt: 30, minRun: 1 } }], { frames: 300, every: 20, dt: 1 / 43, outliers: 0.002 })
  // in their own colors (the default): the look's colors don't count, however many it has
  for (const pattern of PATS) {
    add('picture/' + pattern + '-own', { fx: 'picture', C: P5.slice(0, 2), o: { pattern } }, { outliers: 0.001 })
    add('picture/' + pattern + '-own-soft-tilt', { fx: 'picture', C: ['FF0000'], base: '0A1A40', o: { pattern, colors: 'own', soft: 1.5, tilt: -20, minRun: 3 } }, { outliers: 0.005, n: 90 }) // agate's bands at t > 100 s: float t
  }
  // meteor shower: random, so through the shared random numbers
  const M = (nm, o, opt = {}) => add('picture/meteors-' + nm, { fx: 'picture', C: P5, o: { pattern: 'meteors', colors: 'mine', ...o } }, { mode: 'rng', frames: 600, every: 30, ...opt })
  M('default', {})
  M('no-stars', { stars: 0 })
  M('size2', { size: 2, rate: 120 })
  M('size0.25', { size: 0.25, stars: 60 })
  M('n300', { rate: 100 }, { n: 300 })
  M('n60', {}, { n: 60 })
  add('picture/meteors-one-color', { fx: 'picture', C: ['FFD000'], o: { pattern: 'meteors', colors: 'mine', rate: 200 } }, { mode: 'rng', frames: 300, every: 20 })
  add('picture/meteors-own', { fx: 'picture', C: ['FFD000'], o: { pattern: 'meteors', rate: 100 } }, { mode: 'rng', frames: 300, every: 20 })

  // ---- your own picture (pattern photo). golden.js hands the C++ side each image as the file it reads.
  // Made-up images, every pixel different and some near black: w x h, rows top to bottom
  const image = (id, w, h, k) => {
    const data = []
    for (let y = 0; y < h; y++) for (let x = 0; x < w; x++) {
      const b = (x * x * k + y * 29) & 255
      data.push((x * 37 + y * 11 * k) & 255, (x * 7 + y * 53 + 40) & 255, b < 40 ? 0 : b)
    }
    return { id, w, h, data }
  }
  const IMG = image('0a1b2c3d', 23, 17, 1), TINY = { id: 'ffee0001', w: 5, h: 3, data: [255, 0, 0, 0, 255, 0, 0, 0, 255, 255, 255, 255, 0, 0, 0, 20, 20, 20, 255, 200, 0, 128, 0, 128, 0, 128, 128, 250, 240, 230, 10, 10, 10, 200, 30, 30, 30, 200, 30, 30, 30, 200, 90, 90, 90] }
  const WIDE = image('00c0ffee', 300, 6, 3), TALL = image('7a11fe11', 9, 480, 5)
  const PH = (nm, img, o, opt = {}, C = P3) => add('picture/photo-' + nm, { fx: 'picture', C, img, o: { pattern: 'photo', ...o } }, opt)
  PH('own', IMG, { dur: 5 })
  PH('own-n10', IMG, { dur: 12.5 }, { n: 10 })
  PH('own-n23', IMG, { dur: 300 }, { n: 23 })
  PH('own-default-dur', IMG, {}, { n: 60 })
  PH('own-run', IMG, { dur: 5 }, { mode: 'step', frames: 400, every: 10 })                  // frames in order: rows read as it moves on, wrapping twice
  PH('own-run-slow', IMG, { dur: 40 }, { mode: 'step', frames: 300, every: 15, n: 300 })
  PH('mine', IMG, { colors: 'mine', dur: 5 }, {}, P5)
  PH('mine-n10', IMG, { colors: 'mine', dur: 7.77 }, { n: 10 }, ['FF0000', 'FFF3E4', '2A5BFF', '00C040'])
  add('picture/photo-mine-one-color-base', { fx: 'picture', C: ['FFF3E4'], base: '0A1A40', img: IMG, o: { pattern: 'photo', colors: 'mine', dur: 6 } }) // dark shows the background
  PH('mine-dim', IMG, { colors: 'mine', dur: 9 }, { n: 40 }, ['FF0000*0.5', 'FFFFFF', '0000FF'])
  PH('mine-run', IMG, { colors: 'mine', dur: 5 }, { mode: 'step', frames: 400, every: 10 }, P5)
  PH('tiny', TINY, { dur: 6, size: 3, tilt: 40, soft: 4, minRun: 5 })                       // Size, Tilt, softness and Smallest patch don't apply
  PH('tiny-mine-run', TINY, { colors: 'mine', dur: 5 }, { mode: 'step', frames: 200, every: 5, n: 23 }, ['FF0000', 'FFFFFF', '0000FF*0.5'])
  PH('wide', WIDE, { dur: 5 })                                                                // 300 columns on 157 lights
  PH('wide-mine', WIDE, { colors: 'mine' }, { n: 300 }, P5)
  PH('tall-run', TALL, { dur: 20 }, { mode: 'step', frames: 400, every: 20, n: 30 })         // 480 rows
  // a stack: two pictures of your own and a pattern in its own colors over each other, each layer its own file
  stack('photos', [{ fx: 'picture', C: P3, img: IMG, o: { pattern: 'photo', dur: 5 } },
    { fx: 'picture', C: P5, img: TINY, o: { pattern: 'photo', colors: 'mine', dur: 3 }, at: [[20, 80]], lvl: 0.8 },
    { fx: 'picture', C: P3, o: { pattern: 'tartan' }, at: [[100, 140]] },
    { fx: 'picture', C: P3, img: IMG, o: { pattern: 'photo', colors: 'mine' }, at: [[141, 156]], speed: 3 }], { frames: 300, every: 20 })
}
