// Direct unit tests for `viewport.js` plus coarse-pointer / safe-area CSS checks.
// `start()`/`stop()` integration runs in `window_render_test.js` via `runHost`.
import assert from 'node:assert/strict'
import { readFile } from 'node:fs/promises'
import { bindVisualViewport } from './viewport.js'

const rectAt = (top, h = 32) => ({ top, bottom: top + h })
const nearest = { block: 'nearest', inline: 'nearest' }
const coarseRe = /@media\s*\(pointer:\s*coarse\)\s*\{\s*:is\(#access,\s*#access-overlay\)\s*input\s*\{\s*font-size:\s*(\d+)px;?\s*\}\s*\}/

function makeTarget(extra = {}) {
  const listeners = new Map()
  return Object.assign({
    listeners,
    addEventListener(t, fn) { if (!listeners.has(t)) listeners.set(t, new Set()); listeners.get(t).add(fn) },
    removeEventListener(t, fn) { listeners.get(t)?.delete(fn) },
    emit(t, e = {}) { for (const fn of [...(listeners.get(t) ?? [])]) fn(e) },
  }, extra)
}

function makeInput(extra = {}) {
  const el = {
    editable: true, inside: true, disabled: false, readOnly: false, dataset: {},
    rect: rectAt(600), calls: [], onScroll: null,
    getBoundingClientRect: () => el.rect,
    scrollIntoView(opts) { el.calls.push(opts); el.onScroll?.() },
    ...extra,
  }
  return el
}

function withEnv({ vv, innerHeight = 800, clientHeight = 800 }, fn) {
  const prevWin = globalThis.window, prevDoc = globalThis.document
  const win = { innerHeight, visualViewport: vv }
  const doc = { activeElement: null, documentElement: clientHeight === null ? null : { clientHeight } }
  const surface = makeTarget(), cleanups = []
  let active = true, resizes = 0
  const listen = (t, type, cb) => { t.addEventListener(type, cb); cleanups.push(() => t.removeEventListener(type, cb)) }
  globalThis.window = win; globalThis.document = doc
  try {
    bindVisualViewport(surface, {
      listen, cleanups,
      isActive: () => active,
      inSurface: el => !!el?.inside,
      isEditable: el => !!el?.editable,
      onResize: () => { resizes++ },
    })
    fn({ win, doc, surface, cleanups, setActive: v => { active = v }, resizes: () => resizes })
  } finally {
    if (prevWin === undefined) delete globalThis.window; else globalThis.window = prevWin
    if (prevDoc === undefined) delete globalThis.document; else globalThis.document = prevDoc
  }
}

// 1. Preview HTML: viewport-fit=cover, safe-area padding, root overscroll, >=16px coarse input, strict CSP.
const html = await readFile(new URL('../../../../tools/ui-preview/index.html', import.meta.url), 'utf8')
assert.match(html, /<meta name="viewport" content="width=device-width,initial-scale=1,viewport-fit=cover">/)
for (const side of ['top', 'right', 'bottom', 'left']) assert.ok(html.includes(`env(safe-area-inset-${side},0px)`))
assert.match(html, /:root\s*\{[^}]*overscroll-behavior:contain/)
assert.doesNotMatch(html, /body\s*\{[^}]*overscroll-behavior/)
assert.ok(Number(html.match(coarseRe)?.[1]) >= 16)
assert.doesNotMatch(html, /<script(?![^>]*\bsrc=)/i)
assert.doesNotMatch(html, /\son[a-z]+\s*=/i)

// 2. Absent visualViewport is a no-op.
withEnv({ vv: undefined }, ({ surface, cleanups }) => {
  assert.equal(surface.listeners.size, 0)
  assert.equal(cleanups.length, 0)
})

// 3. Full-height resize, horizontal scrollbar, fractional DPR, and URL-bar expansion never scroll.
{
  const vv = makeTarget({ height: 800, offsetTop: 0, scale: 1 })
  withEnv({ vv }, ({ win, doc, surface, resizes }) => {
    const inp = makeInput({ rect: rectAt(-1400) })
    doc.activeElement = inp
    surface.emit('focusin')
    // Desktop window resize / keyboard dismissal with offscreen focused input.
    win.innerHeight = 780; doc.documentElement.clientHeight = 780; vv.height = 780; vv.emit('resize')
    // Classic 15px desktop horizontal scrollbar (innerHeight includes it, clientHeight/vv exclude it).
    win.innerHeight = 800; doc.documentElement.clientHeight = 785; vv.height = 785; vv.emit('resize')
    surface.emit('focusin')
    // Fractional-DPR 0.5px rounding and collapsing mobile URL bar (vv taller than clientHeight).
    doc.documentElement.clientHeight = 800; vv.height = 799.5; vv.emit('resize')
    vv.height = 860; vv.emit('resize')
    assert.equal(inp.calls.length, 0)
    assert.equal(resizes(), 4)
  })
}

// 4. Shrunk/shifted viewport reveals occluded focused editable inputs with guards and clean teardown.
{
  const vv = makeTarget({ height: 500, offsetTop: 0, scale: 1 })
  withEnv({ vv, clientHeight: null }, ({ doc, surface, cleanups, setActive, resizes }) => {
    const inp = makeInput({ rect: rectAt(600) })
    const other = makeInput({ rect: rectAt(560) })
    // Unfocused, external, non-editable, disabled, readOnly, and parked targets are ignored.
    vv.emit('resize')
    for (const el of [
      makeInput({ inside: false }), makeInput({ editable: false }),
      makeInput({ disabled: true }), makeInput({ readOnly: true }),
      makeInput({ dataset: { offscreen: '1' } }),
      makeInput({ rect: rectAt(100) }), makeInput({ rect: rectAt(-10, 600) }),
    ]) { doc.activeElement = el; vv.emit('resize'); assert.equal(el.calls.length, 0) }

    // Occluded below bottom (innerHeight fallback) with re-entrant resize guard.
    doc.activeElement = inp
    inp.onScroll = () => { vv.height = 490; vv.emit('resize') }
    vv.emit('resize')
    assert.deepEqual(inp.calls, [nearest])
    inp.onScroll = null

    // Duplicate geometry and same-element refocus at same geometry do not re-scroll.
    vv.height = 500; vv.emit('resize'); surface.emit('focusin')
    assert.equal(inp.calls.length, 1)

    // Dismissing to full height clears the dedupe key so reopening at the same geometry reveals again.
    vv.height = 800; vv.emit('resize')
    assert.equal(inp.calls.length, 1)
    surface.emit('focusin'); vv.height = 500; vv.emit('resize')
    assert.equal(inp.calls.length, 2)
    vv.emit('resize')
    assert.equal(inp.calls.length, 2)

    // Pinch-zoom (scale > 1 or NaN) and inactive state never scroll.
    inp.rect = rectAt(620)
    vv.scale = 1.5; vv.emit('resize')
    vv.scale = NaN; vv.emit('resize')
    vv.scale = 1
    assert.equal(inp.calls.length, 2)

    // Shifted viewport (offsetTop > 1) reveals input occluded above offsetTop on resize.
    vv.height = 800; vv.offsetTop = 200; inp.rect = rectAt(100); vv.emit('resize')
    assert.equal(inp.calls.length, 3)

    // Focusing a new input while the viewport is shrunk reveals it immediately.
    vv.height = 500; vv.offsetTop = 0; doc.activeElement = other; surface.emit('focusin')
    assert.deepEqual(other.calls, [nearest])

    // Inactive is a no-op; cleanups detach both listeners (no scroll listener is attached).
    const rBefore = resizes()
    setActive(false); vv.emit('resize'); surface.emit('focusin')
    assert.equal(resizes(), rBefore)
    assert.equal(vv.listeners.get('scroll')?.size ?? 0, 0)
    for (const fn of cleanups.reverse()) fn()
    assert.equal(vv.listeners.get('resize')?.size ?? 0, 0)
    assert.equal(surface.listeners.get('focusin')?.size ?? 0, 0)
  })
}

console.log('mobile_viewport_test: ok (4 groups)')
