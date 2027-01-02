// Direct unit tests for `touch.js` (no DOM/Wasm mock harness).
// `start()`/`stop()` and `openWindow` integration run in `window_render_test.js`.
import assert from 'node:assert/strict'
import { WHEEL_PHASE, WHEEL_PHASE_SHIFT, WHEEL_MOMENTUM_SHIFT, WHEEL_PRECISE } from './abi.js'
import { createTouchScroller } from './touch.js'

const pt = (x, y) => [Math.round(x * 16), Math.round(y * 16)]
const te = (over = {}) => ({ pointerType: 'touch', pointerId: 1, isPrimary: true, target: null, ...over })
const sm = (p, m = WHEEL_PHASE.none) =>
  WHEEL_PRECISE | (p << WHEEL_PHASE_SHIFT) | (m << WHEEL_MOMENTUM_SHIFT)
const D_BEGAN = sm(WHEEL_PHASE.began)
const D_CHANGED = sm(WHEEL_PHASE.changed)
const D_ENDED = sm(WHEEL_PHASE.ended)
const D_CANCELLED = sm(WHEEL_PHASE.cancelled)
const M_BEGAN = sm(WHEEL_PHASE.none, WHEEL_PHASE.began)
const M_CHANGED = sm(WHEEL_PHASE.none, WHEEL_PHASE.changed)
const M_ENDED = sm(WHEEL_PHASE.none, WHEEL_PHASE.ended)
const M_CANCELLED = sm(WHEEL_PHASE.none, WHEEL_PHASE.cancelled)

function withScroller(opts = {}, fn) {
  const prevRaf = globalThis.requestAnimationFrame
  const prevCaf = globalThis.cancelAnimationFrame
  const prevNow = performance.now
  const rafs = new Map()
  let nextId = 1, clock = 1000, active = true
  let captured = !!opts.captured, reduced = !!opts.reduced
  const events = []
  globalThis.requestAnimationFrame = cb => { const id = nextId++; rafs.set(id, cb); return id }
  globalThis.cancelAnimationFrame = id => { rafs.delete(id) }
  performance.now = () => clock
  const scroller = createTouchScroller({
    isActive: () => active,
    isCaptured: () => captured,
    isReducedMotion: () => reduced,
    isEditable: t => !!t?.editable,
    onMove: (x, y) => events.push(['move', x, y]),
    onUp: (x, y) => { events.push(['up', x, y]); opts.afterUp?.(api) },
    onCancel: () => { events.push(['cancel']); opts.afterCancel?.(api) },
    onScroll: (mods, sx, sy, now) => {
      events.push(now === undefined ? ['scroll', mods, sx, sy] : ['scroll', mods, sx, sy, now])
      return opts.onScroll ? opts.onScroll(mods, sx, sy, api) : true
    },
    onLeave: () => events.push(['leave']),
  })
  const stepRaf = ts => {
    const first = rafs.entries().next()
    if (first.done) return false
    const [id, cb] = first.value
    rafs.delete(id)
    if (Number.isFinite(ts)) clock = ts
    cb(ts)
    return true
  }
  const api = {
    scroller, events, rafs, stepRaf,
    setClock: v => { clock = v },
    setActive: v => { active = v },
    setCaptured: v => { captured = v },
    setReduced: v => { reduced = v },
  }
  try {
    fn(api)
  } finally {
    if (prevRaf === undefined) delete globalThis.requestAnimationFrame; else globalThis.requestAnimationFrame = prevRaf
    if (prevCaf === undefined) delete globalThis.cancelAnimationFrame; else globalThis.cancelAnimationFrame = prevCaf
    performance.now = prevNow
  }
}

// 1. Tap (including sub-slop jitter): no scroll, emits up then leave to clear sticky hover.
withScroller({}, ({ scroller, events, rafs }) => {
  assert.equal(scroller.begin(te({ timeStamp: 100 }), pt(40, 50)), true)
  assert.equal(scroller.move(te({ timeStamp: 110 }), pt(44, 53)), true) // hypot = 5 <= 8
  assert.equal(scroller.end(te({ timeStamp: 120 }), pt(44, 53)), true)
  assert.deepEqual(events, [['up', 44 * 16, 53 * 16], ['leave']])
  assert.equal(scroller.isTracking(), false)
  assert.equal(rafs.size, 0)
})

// 2. Swipe past slop: cancels press once, exact direct BEGAN/CHANGED/ENDED phases and
//    content-motion 1/16pt sign (up -> negative sy), both dx and dy, no up on release.
withScroller({ reduced: true }, ({ scroller, events, rafs }) => {
  assert.equal(scroller.begin(te({ timeStamp: 100 }), pt(50, 100)), true)
  assert.equal(scroller.move(te({ timeStamp: 116 }), pt(60, 80)), true)
  assert.equal(scroller.move(te({ timeStamp: 132 }), pt(60, 70)), true)
  assert.equal(scroller.end(te({ timeStamp: 140 }), pt(60, 70)), true)
  assert.deepEqual(events, [
    ['cancel'],
    ['scroll', D_BEGAN, 10 * 16, -20 * 16],
    ['scroll', D_CHANGED, 0, -10 * 16],
    ['scroll', D_ENDED, 0, 0],
    ['leave'],
  ])
  assert.equal(rafs.size, 0)
})

// 3. captured=true never hijacked into scroll (both set on down and set before move).
for (const onDown of [true, false]) {
  withScroller({ captured: onDown }, ({ scroller, events, setCaptured }) => {
    assert.equal(scroller.begin(te({ timeStamp: 10 }), pt(20, 20), onDown), true)
    if (!onDown) setCaptured(true)
    assert.equal(scroller.move(te({ timeStamp: 20 }), pt(20, 80)), true)
    setCaptured(false)
    assert.equal(scroller.move(te({ timeStamp: 30 }), pt(20, 120)), true)
    assert.equal(scroller.end(te({ timeStamp: 40 }), pt(20, 120)), true)
    assert.deepEqual(events, [
      ['move', 20 * 16, 80 * 16],
      ['move', 20 * 16, 120 * 16],
      ['up', 20 * 16, 120 * 16],
      ['leave'],
    ])
  })
}

// 4. Mouse/pen and editable targets are ignored.
withScroller({}, ({ scroller, events }) => {
  for (const pointerType of ['mouse', 'pen', undefined]) {
    assert.equal(scroller.begin(te({ pointerType }), pt(10, 10)), false)
    assert.equal(scroller.move(te({ pointerType }), pt(10, 90)), false)
  }
  assert.equal(scroller.begin(te({ target: { editable: true } }), pt(10, 10)), false)
  assert.equal(scroller.isTracking(), false)
  assert.deepEqual(events, [])
})

// 5. pointercancel, 2nd finger, and blur emit direct CANCELLED (0, 0) without fling.
withScroller({}, ({ scroller, events, rafs }) => {
  scroller.begin(te({ timeStamp: 10 }), pt(10, 10))
  scroller.cancel()
  assert.deepEqual(events, [['cancel']])
  events.length = 0

  scroller.begin(te({ timeStamp: 10 }), pt(10, 100))
  scroller.move(te({ timeStamp: 20 }), pt(10, 40))
  scroller.cancel()
  assert.deepEqual(events, [
    ['cancel'], ['scroll', D_BEGAN, 0, -60 * 16], ['scroll', D_CANCELLED, 0, 0], ['leave'],
  ])
  assert.equal(rafs.size, 0)
  events.length = 0

  scroller.begin(te({ pointerId: 1, timeStamp: 10 }), pt(10, 100))
  scroller.move(te({ pointerId: 1, timeStamp: 20 }), pt(10, 40))
  assert.equal(scroller.begin(te({ pointerId: 2, isPrimary: false, timeStamp: 25 }), pt(80, 100)), false)
  assert.equal(scroller.isTracking(), false)
  assert.equal(scroller.move(te({ pointerId: 1, timeStamp: 30 }), pt(10, 10)), false)
  assert.equal(scroller.end(te({ pointerId: 1, timeStamp: 35 }), pt(10, 10)), false)
  assert.deepEqual(events, [
    ['cancel'], ['scroll', D_BEGAN, 0, -60 * 16], ['scroll', D_CANCELLED, 0, 0], ['leave'],
  ])
  assert.equal(rafs.size, 0)
  events.length = 0

  // blur() during direct scroll emits direct CANCELLED without redundant leave/cancel.
  scroller.begin(te({ timeStamp: 10 }), pt(10, 100))
  scroller.move(te({ timeStamp: 20 }), pt(10, 40))
  events.length = 0
  scroller.blur()
  assert.deepEqual(events, [['scroll', D_CANCELLED, 0, 0]])
  assert.equal(scroller.isTracking(), false)
})

// 6. Fling emits momentum BEGAN -> CHANGED* -> ENDED(0, 0) -> leave, and respects stop phases.
const startFling = ({ scroller, setClock }, endTs = 120) => {
  setClock(endTs)
  scroller.begin(te({ timeStamp: 100 }), pt(50, 200))
  scroller.move(te({ timeStamp: 116 }), pt(50, 160)) // -40 pt / 16 ms = -2500 pt/s
  scroller.end(te({ timeStamp: endTs }), pt(50, 160))
}

withScroller({}, api => {
  startFling(api)
  // Direct ENDED sent; leave deferred until fling completes so pointer_x/y stays at origin.
  assert.deepEqual(api.events, [
    ['cancel'], ['scroll', D_BEGAN, 0, -40 * 16], ['scroll', D_ENDED, 0, 0],
  ])
  assert.equal(api.rafs.size, 1)
  api.events.length = 0
  let t = 120, prevMag = Infinity, steps = 0
  while (api.rafs.size > 0 && steps < 400) {
    t += 16
    api.stepRaf(t)
    steps++
  }
  assert.equal(api.rafs.size, 0)
  assert.ok(steps > 5 && steps < 400)
  const scrolls = api.events.filter(e => e[0] === 'scroll')
  assert.ok(scrolls.length >= 3)
  scrolls.slice(0, -1).forEach((s, i) => {
    assert.equal(s[1], i === 0 ? M_BEGAN : M_CHANGED)
    assert.ok(s[3] < 0 && Math.abs(s[3]) <= prevMag + 1)
    prevMag = Math.abs(s[3])
  })
  assert.deepEqual(scrolls.at(-1), ['scroll', M_ENDED, 0, 0])
  assert.deepEqual(api.events.at(-1), ['leave'])
})

withScroller({}, api => {
  // Before first rAF tick (!flingStarted): stopFling sends NO terminal momentum event.
  startFling(api)
  api.events.length = 0
  api.scroller.stopFling(WHEEL_PHASE.cancelled, 125)
  assert.deepEqual(api.events, [])
  assert.equal(api.rafs.size, 0)

  // After momentum BEGAN: stop-tap passes CANCELLED with exact caller timestamp.
  startFling(api)
  api.stepRaf(136)
  api.events.length = 0
  api.scroller.stopFling(WHEEL_PHASE.cancelled, 142.5)
  assert.deepEqual(api.events, [['scroll', M_CANCELLED, 0, 0, 142.5]])
  assert.equal(api.rafs.size, 0)

  // New pointerdown via begin() stops fling immediately (before and after momentum BEGAN).
  for (const started of [false, true]) {
    startFling(api)
    assert.equal(api.rafs.size, 1)
    if (started) api.stepRaf(136)
    api.events.length = 0
    assert.equal(api.scroller.begin(te({ pointerId: 3, timeStamp: 140 }), pt(50, 160)), true)
    assert.deepEqual(api.events, started ? [['scroll', M_CANCELLED, 0, 0]] : [])
    assert.equal(api.rafs.size, 0)
    api.scroller.reset()
  }

  // Wheel / non-touch move passes ENDED; blur() also emits momentum ENDED.
  startFling(api)
  api.stepRaf(136)
  api.events.length = 0
  api.scroller.stopFling(WHEEL_PHASE.ended)
  assert.deepEqual(api.events, [['scroll', M_ENDED, 0, 0]])
  assert.equal(api.rafs.size, 0)
  startFling(api)
  api.stepRaf(136)
  api.events.length = 0
  api.scroller.blur()
  assert.deepEqual(api.events, [['scroll', M_ENDED, 0, 0]])
  assert.equal(api.rafs.size, 0)

  // Teardown reset() and inactive stopFling() emit nothing and leak 0 rAFs.
  startFling(api)
  api.stepRaf(136)
  api.events.length = 0
  api.scroller.reset()
  assert.deepEqual(api.events, [])
  assert.equal(api.rafs.size, 0)
  startFling(api)
  api.stepRaf(136)
  api.events.length = 0
  api.setActive(false)
  api.scroller.stopFling(WHEEL_PHASE.cancelled, 150)
  assert.deepEqual(api.events, [])
  assert.equal(api.rafs.size, 0)
  api.setActive(true)

  // Stale pause (> 100 ms) before lift suppresses fling and clears hover immediately.
  api.events.length = 0
  startFling(api, 250)
  assert.equal(api.rafs.size, 0)
  assert.deepEqual(api.events.slice(-2), [['scroll', D_ENDED, 0, 0], ['leave']])
})

// 7. onScroll returning false (FLAG_QUIT / ui.dead) and non-finite / huge dt guards.
withScroller({ onScroll: (mods) => mods !== M_BEGAN }, api => {
  startFling(api)
  api.stepRaf(136)
  assert.equal(api.rafs.size, 0)
  assert.notDeepEqual(api.events.at(-1), ['leave'])
})

withScroller({}, api => {
  api.scroller.begin(te({ timeStamp: 100 }), pt(0, 100))
  api.scroller.move(te({ timeStamp: NaN }), pt(0, 50))
  api.scroller.end(te({ timeStamp: Infinity }), pt(0, 50))
  assert.equal(api.rafs.size, 0)
  assert.deepEqual(api.events, [
    ['cancel'], ['scroll', D_BEGAN, 0, -50 * 16], ['scroll', D_ENDED, 0, 0], ['leave'],
  ])

  api.events.length = 0
  api.setClock(102)
  api.scroller.begin(te({ timeStamp: 100 }), pt(0, 100000))
  api.scroller.move(te({ timeStamp: 102 }), pt(0, 0))
  api.scroller.end(te({ timeStamp: 102 }), pt(0, 0))
  api.events.length = 0
  api.stepRaf(100) // dt <= 0: no scroll, stays scheduled
  assert.deepEqual(api.events, [])
  assert.equal(api.rafs.size, 1)
  api.stepRaf(100_000) // huge dt clamped to 100 ms -> <= 800 pt = 12800 units
  assert.equal(api.events.length, 1)
  assert.equal(api.events[0][1], M_BEGAN)
  assert.ok(api.events[0][3] < 0 && Math.abs(api.events[0][3]) <= 800 * 16)
  api.scroller.reset()
  assert.equal(api.rafs.size, 0)
})

// 8. Inactive mid-cancel (e.g. FLAG_QUIT during EV_BLUR) skips scroll and fling.
withScroller({ afterCancel: api => api.setActive(false) }, ({ scroller, events, rafs }) => {
  scroller.begin(te({ timeStamp: 10 }), pt(0, 100))
  scroller.move(te({ timeStamp: 20 }), pt(0, 40))
  scroller.end(te({ timeStamp: 25 }), pt(0, 40))
  assert.deepEqual(events, [['cancel']])
  assert.equal(rafs.size, 0)
})

console.log('touch_scroll_test: ok (8 groups)')
