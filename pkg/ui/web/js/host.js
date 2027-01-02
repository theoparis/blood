import { EV, WHEEL_PHASE, A11Y_ACT, ROLE, A11Y_FLAG, CTRL_OVERLAY, EDIT_OP, STRIDE } from './abi.js'
import { bindEditor } from './editor.js'
import { bindVisualViewport } from './viewport.js'
import { createTouchScroller } from './touch.js'
import { isWasmSource, openWindow } from './window.js'
import { isUrlObject, load, normalizeRendererOptions, renderer } from './render.js'

// Browsers wrap `setTimeout` delays past signed 32-bit int max to 1 ms.
export const MAX_TIMEOUT_MS = 2_147_483_647

export function clampTimeoutMs(delayMs) {
  if (typeof delayMs !== 'number' || Number.isNaN(delayMs) || delayMs <= 0) return 0
  if (!Number.isFinite(delayMs) || delayMs >= MAX_TIMEOUT_MS) return MAX_TIMEOUT_MS
  return Math.ceil(delayMs)
}

function applyOverlayBoxStyle(el) {
  el.style.position = 'absolute'
  el.style.inset = '0'
  el.style.width = '100%'
  el.style.height = '100%'
  el.style.pointerEvents = 'none'
}

// Mounts `#overlay`, `#overlay-labels`, and `#access-overlay` directly after `#access` so
// opaque overlays paint above base HTML inputs while overlay-owned controls stay visible
// above `#overlay-labels` and `pointer-events: none` keeps uncovered controls interactive.
export function ensureOverlayCanvases(surface, access) {
  const createdIds = []
  const placeAfter = (id, tag, ariaHidden, after) => {
    let c = document.getElementById(id)
    if (!c) {
      c = document.createElement(tag)
      c.id = id
      createdIds.push(id)
    }
    if (ariaHidden) c.setAttribute('aria-hidden', 'true')
    applyOverlayBoxStyle(c)
    const next = after?.parentNode === surface ? after.nextSibling : null
    if (next !== c) {
      if (next) surface.insertBefore(c, next)
      else if (c.parentNode !== surface || c.nextSibling !== null) surface.appendChild(c)
    }
    return c
  }
  const overlayBack = placeAfter('overlay', 'canvas', true, access)
  const overlayLabels = placeAfter('overlay-labels', 'canvas', true, overlayBack)
  const accessOverlay = placeAfter('access-overlay', 'div', false, overlayLabels)
  return { overlayBack, overlayLabels, accessOverlay, createdIds }
}

const HOST_STYLE_ID = 'blood-ui-host-style'
const HOST_STYLE_CSS = `@layer blood-ui-host {
  .blood-ui-surface { position: relative; touch-action: pan-y pinch-zoom; }
  .blood-ui-surface > :is(.blood-ui-back, .blood-ui-labels, .blood-ui-access, .blood-ui-overlay, .blood-ui-overlay-labels, .blood-ui-access-overlay),
  :is(.blood-ui-access, .blood-ui-access-overlay) button { position: absolute; inset: 0; width: 100%; height: 100%; pointer-events: none; }
  :is(.blood-ui-access, .blood-ui-access-overlay) button { margin: 0; background: none; border: 0; padding: 0; color: transparent; border-radius: 6px; }
  :is(.blood-ui-access, .blood-ui-access-overlay) button:focus-visible { outline: 1.5px solid var(--blood-ui-focus-color, #dee2e7); outline-offset: -5px; border-radius: 12px; }
  :is(.blood-ui-access, .blood-ui-access-overlay) input { position: absolute; top: 0; left: 0; margin: 0; pointer-events: auto; user-select: text; touch-action: auto; background: transparent; border: 0; padding: 0 10px; font: 13px system-ui; color: var(--blood-ui-input-color, #efeff1); caret-color: var(--blood-ui-caret-color, #b9d5ff); border-radius: 6px; min-width: 0; box-sizing: border-box; outline: none; }
  @media (pointer: coarse) {
    :is(.blood-ui-access, .blood-ui-access-overlay) input { font-size: 16px; }
  }
  :is(.blood-ui-access, .blood-ui-access-overlay):not(.blood-focus) input:focus-visible,
  :is(.blood-ui-access, .blood-ui-access-overlay).no-shapes input:focus-visible { outline: 1.5px solid var(--blood-ui-focus-color, #dee2e7); outline-offset: 2px; }
  @media (forced-colors: none) {
    :is(.blood-ui-access, .blood-ui-access-overlay).blood-focus:not(.no-shapes) button:focus-visible { outline: none; }
  }
  @media (forced-colors: active) {
    :is(.blood-ui-access, .blood-ui-access-overlay) input:focus { outline: 2px solid Highlight; }
  }
  :is(.blood-ui-access, .blood-ui-access-overlay).pointer-focus :is(input, button):focus { outline: none; }
  .blood-ui-sr-only { position: absolute; width: 1px; height: 1px; padding: 0; margin: -1px; overflow: hidden; clip-path: inset(50%); white-space: nowrap; border: 0; pointer-events: none; }
}`
const hostStyleState = new WeakMap()

// Prepends layered fallback CSS for the invisible accessibility mirror so host pages do not need
// to duplicate mirror positioning/hiding rules; both later host @layers and unlayered CSS win.
export function ensureHostStyle(doc = typeof document !== 'undefined' ? document : null) {
  if (!doc || !doc.head) return () => {}
  const head = doc.head
  let state = hostStyleState.get(doc)
  if (!state) {
    state = { refs: 0, ownedEl: null }
    hostStyleState.set(doc, state)
  }
  const existingStyle = doc.getElementById(HOST_STYLE_ID)
  if (!existingStyle) {
    const styleEl = doc.createElement('style')
    styleEl.id = HOST_STYLE_ID
    styleEl.textContent = HOST_STYLE_CSS
    head.insertBefore(styleEl, head.firstChild ?? null)
    state.ownedEl = styleEl
  } else if (state.ownedEl && existingStyle !== state.ownedEl) {
    state.ownedEl = null
  }
  state.refs++
  let released = false
  return () => {
    if (released) return
    released = true
    state.refs = Math.max(0, state.refs - 1)
    if (state.refs === 0) {
      if (state.ownedEl && state.ownedEl.isConnected !== false) state.ownedEl.remove()
      state.ownedEl = null
      hostStyleState.delete(doc)
    }
  }
}

function applySrOnlyStyle(el) {
  el.style.position = 'absolute'
  el.style.width = '1px'
  el.style.height = '1px'
  el.style.padding = '0'
  el.style.margin = '-1px'
  el.style.overflow = 'hidden'
  el.style.clipPath = 'inset(50%)'
  el.style.whiteSpace = 'nowrap'
  el.style.border = '0'
  el.style.pointerEvents = 'none'
}

const liveRegionState = new WeakMap()

// Pre-mounts polite/assertive live regions in a stable container of `surface.ownerDocument`
// (`doc.body`, else `doc.documentElement`, else `surface.parentNode`), outside `.blood-ui-access`,
// `.blood-ui-access-overlay`, and removable per-surface wrappers so modal `inert` masking or removing one
// surface's wrapper never silences remaining surfaces and `surface.children` stays unchanged.
// Refcounted per owning document like `ensureHostStyle`, sparing host-owned nodes.
export function ensureLiveRegions(surface) {
  const parent = surface?.parentNode
  const doc = surface?.ownerDocument ?? (typeof document !== 'undefined' ? document : null)
  if (!doc || !parent) {
    return { polite: null, assertive: null, release: () => {} }
  }
  const usable = node => !!node && node !== surface && !surface.contains?.(node)
  const container = usable(doc.body) ? doc.body : usable(doc.documentElement) ? doc.documentElement : parent
  const anchor = container === parent ? surface : (container.firstChild ?? null)
  let state = liveRegionState.get(doc)
  if (!state) {
    state = { refs: 0, owned: new Map() }
    liveRegionState.set(doc, state)
  }
  const created = []
  const mount = (id, politeness) => {
    let node = doc.getElementById(id)
    let isNew = false
    if (!node) {
      node = doc.createElement('div')
      node.id = id
      applySrOnlyStyle(node)
      created.push([id, node])
      isNew = true
    } else if (state.owned.has(id) && state.owned.get(id) !== node) {
      state.owned.delete(id)
    }
    if (node.classList && !node.classList.contains('blood-ui-sr-only')) node.classList.add('blood-ui-sr-only')
    if (node.getAttribute?.('aria-live') == null) node.setAttribute?.('aria-live', politeness)
    if (node.getAttribute?.('aria-atomic') == null) node.setAttribute?.('aria-atomic', 'true')
    if ((isNew || !node.parentNode) && node.parentNode !== container) container.insertBefore(node, anchor)
    return node
  }
  let polite, assertive
  try {
    polite = mount('blood-ui-live-polite', 'polite')
    assertive = mount('blood-ui-live-assertive', 'assertive')
  } catch (err) {
    for (const [, node] of created) node.remove?.()
    if (state.refs === 0) liveRegionState.delete(doc)
    throw err
  }
  for (const [id, node] of created) state.owned.set(id, node)
  state.refs++
  let released = false
  const release = () => {
    if (released) return
    released = true
    state.refs = Math.max(0, state.refs - 1)
    if (state.refs === 0) {
      for (const node of state.owned.values()) {
        if (node.isConnected !== false) node.remove()
      }
      state.owned.clear()
      liveRegionState.delete(doc)
    }
  }
  return { polite, assertive, release }
}

// Clears synchronously and writes on a 0 ms timer (not requestAnimationFrame, which suspends in
// hidden tabs) so repeated identical messages re-announce and same-tick messages coalesce.
export function createAnnouncer(politeEl, assertiveEl) {
  let destroyed = false
  const makeSlot = el => ({ el, pending: [], timer: null })
  const politeSlot = makeSlot(politeEl)
  const assertiveSlot = makeSlot(assertiveEl)
  const flush = slot => {
    slot.timer = null
    if (destroyed || !slot.el || !slot.pending.length) { slot.pending.length = 0; return }
    const msg = slot.pending.join('\n')
    slot.pending.length = 0
    slot.el.textContent = msg
  }
  const announce = (text, polite = true) => {
    if (destroyed || typeof text !== 'string') return false
    const cleaned = text.replace(/\u200B+$/g, '')
    if (!cleaned.trim()) return false
    const slot = polite ? politeSlot : assertiveSlot
    if (!slot.el) return false
    slot.pending.push(cleaned)
    if (slot.timer === null) {
      slot.el.textContent = ''
      if (typeof setTimeout === 'function') {
        slot.timer = setTimeout(() => flush(slot), 0)
      } else {
        flush(slot)
      }
    }
    return true
  }
  const destroy = () => {
    destroyed = true
    for (const slot of [politeSlot, assertiveSlot]) {
      if (slot.timer !== null && typeof clearTimeout === 'function') clearTimeout(slot.timer)
      slot.timer = null
      slot.pending.length = 0
    }
  }
  return { announce, destroy }
}

const encoder = new TextEncoder()

const ev = { resize: EV.resize, move: EV.move, down: EV.down, up: EV.up, scroll: EV.scroll, key: EV.key, cancel: EV.blur, access: EV.a11yAction }
const press = A11Y_ACT.press, focus = A11Y_ACT.focus
const el = id => document.getElementById(id)
const setText = (id, text) => { const n = el(id); if (n) n.textContent = text }
const posFinite = v => Number.isFinite(v) && v > 0 ? v : 0
const clampI32 = v => v > 0x7fffffff ? 0x7fffffff : v < -0x80000000 ? -0x80000000 : (Math.round(v) || 0)
const isInputElement = node => !!node && (typeof HTMLInputElement !== 'undefined' ? node instanceof HTMLInputElement : node.tagName === 'INPUT')
const isEditableTarget = node => isInputElement(node) || (!!node && (node.tagName === 'TEXTAREA' || !!node.isContentEditable))
const isTextTarget = node => isEditableTarget(node) || (!!node && node.tagName === 'SELECT')
const isNodeComposing = node => typeof node?.isComposing === 'function' && !!node.isComposing()
const isFocusVisible = node => {
  if (typeof node?.matches !== 'function') return false
  try { return !!node.matches(':focus-visible') } catch { return false }
}
const INTERACTIVE_SELECTOR = 'a,button,summary,details,input,textarea,select,[contenteditable]:not([contenteditable="false"]),[tabindex]:not([tabindex="-1"])'
const INTERACTIVE_TAGS = new Set(['A', 'BUTTON', 'SUMMARY', 'DETAILS', 'INPUT', 'TEXTAREA', 'SELECT'])
const isInteractiveOutside = node => {
  for (let cur = node; cur; cur = cur.parentNode) {
    if (typeof cur.closest === 'function') return !!cur.closest(INTERACTIVE_SELECTOR)
    if (INTERACTIVE_TAGS.has(cur.tagName) || cur.isContentEditable) return true
    const ce = cur.attrs?.contenteditable
    if (ce !== undefined && ce !== 'false') return true
    const ti = cur.attrs?.tabindex ?? (typeof cur.tabIndex === 'number' && cur.tabIndex >= 0 ? String(cur.tabIndex) : undefined)
    if (ti !== undefined && ti !== '' && ti !== '-1') return true
  }
  return false
}
const f32Scratch = new Float32Array(1)
const u32Scratch = new Uint32Array(f32Scratch.buffer)

// Dual 32-bit FNV-1a snapshot of the rendered frame's geometry, text, and metadata planes,
// evaluated only around synchronous `EV.scroll` steps when `captureScroll` is false so unconsumed
// wheel/page-key events fall through to the host page without changing the ABI v2 wire contract.
function frameDigest(frame) {
  let h1 = 0x811c9dc5
  let h2 = 0x01000193
  const mix = v => {
    const x = v >>> 0
    h1 = Math.imul(h1 ^ x, 0x01000193) >>> 0
    h2 = Math.imul(h2 ^ ((x >>> 16) | (x << 16)), 0x85ebca6b) >>> 0
  }
  const mixF32 = v => { f32Scratch[0] = v; mix(u32Scratch[0]) }
  const mixBytes = (view, count, stride) => {
    const n = (count || 0) * stride
    mix(n)
    if (!n || !view) return
    const len = Math.min(n, view.byteLength)
    const u8 = view instanceof Uint8Array ? view : new Uint8Array(view.buffer, view.byteOffset, len)
    let i = 0
    for (; i + 4 <= len; i += 4) {
      mix(u8[i] | (u8[i + 1] << 8) | (u8[i + 2] << 16) | (u8[i + 3] << 24))
    }
    for (; i < len; i++) mix(u8[i])
  }
  const mixStr = s => {
    if (!s) { mix(0); return }
    mix(s.length)
    for (let i = 0; i < s.length; i++) mix(s.charCodeAt(i))
  }
  mixBytes(frame.quads, frame.count, STRIDE.quad)
  mixBytes(frame.tris, frame.triCount, STRIDE.tri)
  mixBytes(frame.icons, frame.iconCount, STRIDE.icon)
  mixBytes(frame.glyphs, frame.glyphCount, STRIDE.glyph)
  mixBytes(frame.strokes, frame.strokeCount, STRIDE.stroke)
  mixBytes(frame.images, frame.imageCount, STRIDE.image)
  mixBytes(frame.clips, frame.clipCount, STRIDE.clip)
  mixBytes(frame.text, frame.textBytes, 1)
  mixBytes(frame.names, frame.nameBytes, 1)
  mixBytes(frame.runBytes, frame.runBytes ? frame.runBytes.byteLength : 0, 1)
  const runs = frame.runs
  mix(runs ? runs.length : 0)
  if (runs) {
    for (let i = 0; i < runs.length; i++) {
      const r = runs[i]
      mixF32(r.x); mixF32(r.y); mixF32(r.w); mixF32(r.h)
      if (r.bounds) { mix(1); mixF32(r.bounds[0]); mixF32(r.bounds[1]); mixF32(r.bounds[2]); mixF32(r.bounds[3]) } else mix(0)
      if (r.radii) { mix(1); mixF32(r.radii[0]); mixF32(r.radii[1]); mixF32(r.radii[2]); mixF32(r.radii[3]) } else mix(0)
      mixF32(r.size); mix(r.face); mix(r.align); mix(r.overlay ? 1 : 0)
      mixStr(r.ink); mixStr(r.text)
    }
  }
  const ctrls = frame.controls
  mix(ctrls ? ctrls.length : 0)
  if (ctrls) {
    for (let i = 0; i < ctrls.length; i++) {
      const c = ctrls[i]
      mix(Number(c.id & 0xffffffffn)); mix(Number((c.id >> 32n) & 0xffffffffn))
      mix(c.role); mix(c.flags); mix(c.posInSet || 0); mix(c.setSize || 0)
      mixF32(c.rect[0]); mixF32(c.rect[1]); mixF32(c.rect[2]); mixF32(c.rect[3])
      mixStr(c.name); mixStr(c.value)
    }
  }
  mix(frame.modal ? 1 : 0)
  const surfs = frame.surfaces
  mix(surfs ? surfs.length : 0)
  if (surfs) {
    for (let i = 0; i < surfs.length; i++) {
      const s = surfs[i]
      mix(s.slotId); mix((s.visible ? 1 : 0) | (s.overlay ? 2 : 0))
      mixF32(s.rect[0]); mixF32(s.rect[1]); mixF32(s.rect[2]); mixF32(s.rect[3])
      mixF32(s.clip[0]); mixF32(s.clip[1]); mixF32(s.clip[2]); mixF32(s.clip[3])
      if (s.radii) { mix(1); mixF32(s.radii[0]); mixF32(s.radii[1]); mixF32(s.radii[2]); mixF32(s.radii[3]) } else mix(0)
    }
  }
  mix(frame.wakeup?.kind === 'now' ? 2 : frame.wakeup?.kind === 'at' ? 1 : 0)
  return `${h1}:${h2}`
}
const isNavKey = key => typeof key === 'string' && (
  key === 'Tab' || key === 'Enter' || key === ' ' ||
  key.startsWith('Arrow') || key === 'Home' || key === 'End' || key === 'PageUp' || key === 'PageDown'
)
const keyCode = key => key === 'Enter' ? 13
  : key === 'Escape' ? 27
  : typeof key === 'string' && key.length === 1 ? key.codePointAt(0)
  : 0

// The DOM is a keyboard and accessibility surface split between base (`#access`) and overlay
// (`#access-overlay`) containers. Pointer hits are resolved inside Window.input, even when
// controls cross in the middle of a spring.
export function semantics(
  access, accessOverlay, send, commit, getPointerMode = null, onUserFocus = null,
) {
  const containers = accessOverlay ? [access, accessOverlay] : [access]
  const nodes = new Map()
  const pendingMoves = new Map()
  const pendingBlurDrops = new Map()
  const parked = new Set()
  let syncing = false, destroyed = false, lastFocus = 0n, syncedFocus = 0n, heldFocusId = 0n, blurring = null
  let lastSyncOwned = false, hadExternalBlur = false
  let focusVisibleSupported = false, unverifiedPointerFocus = null
  const focusEl = (el, pointerMode = !!(getPointerMode && getPointerMode())) => {
    if (!el || typeof el.focus !== 'function') return
    if (!pointerMode) {
      unverifiedPointerFocus = null
      el.focus({ preventScroll: true })
      return
    }
    const wasActive = typeof document !== 'undefined' && document.activeElement === el
    let probing = !focusVisibleSupported
    try {
      el.focus(focusVisibleSupported
        ? { preventScroll: true, focusVisible: false }
        : {
          preventScroll: true,
          get focusVisible() { if (probing) focusVisibleSupported = true; return false },
        })
    } finally {
      probing = false
    }
    // Browsers without FocusOptions.focusVisible ignore it, and Chromium skips updating
    // :focus-visible when focus() targets the already-active element.
    const stale = !focusVisibleSupported || (wasActive && isFocusVisible(el))
    unverifiedPointerFocus = stale ? el : null
  }
  let pendingTab = null, pendingTabTimer = null
  const noteTab = evOrOn => {
    if (pendingTabTimer !== null && typeof clearTimeout === 'function') {
      clearTimeout(pendingTabTimer)
      pendingTabTimer = null
    }
    pendingTab = (evOrOn && !destroyed) ? evOrOn : null
    // Sequential focus navigation runs as the keydown default action (after microtasks,
    // before the next task), so expire an unconsumed Tab on a 0 ms timer.
    if (pendingTab && typeof setTimeout === 'function') {
      pendingTabTimer = setTimeout(() => {
        pendingTabTimer = null
        pendingTab = null
      }, 0)
    }
  }
  let modalOpen = false, modalReturnId = 0n, modalReturnEl = null
  let prevAccessInert = false, prevAccessAriaHidden = null
  let prevOverlayRole = null, prevOverlayAriaModal = null, prevOverlayTabIndex = null, prevOverlayAriaLabel = null
  const restoreModalAttrs = () => {
    if (!modalOpen || !accessOverlay) return
    modalOpen = false
    access.inert = !!prevAccessInert
    if (prevAccessAriaHidden === null) access.removeAttribute?.('aria-hidden')
    else access.setAttribute?.('aria-hidden', prevAccessAriaHidden)
    if (prevOverlayRole === null) accessOverlay.removeAttribute?.('role')
    else accessOverlay.setAttribute?.('role', prevOverlayRole)
    if (prevOverlayAriaModal === null) accessOverlay.removeAttribute?.('aria-modal')
    else accessOverlay.setAttribute?.('aria-modal', prevOverlayAriaModal)
    if (prevOverlayTabIndex === null) accessOverlay.removeAttribute?.('tabindex')
    else accessOverlay.setAttribute?.('tabindex', prevOverlayTabIndex)
    if (prevOverlayAriaLabel === null) accessOverlay.removeAttribute?.('aria-label')
    else accessOverlay.setAttribute?.('aria-label', prevOverlayAriaLabel)
  }
  const action = (kind, id) => send(ev.access, kind, Number(id & 0xffffffffn), Number(id >> 32n))
  const inAccess = target => !!target && containers.some(c => c.contains(target))
  const controlIdFor = node => {
    if (!inAccess(node)) return 0n
    for (const [id, b] of nodes) {
      if (b === node) return id
    }
    return 0n
  }
  const liveUsable = id => {
    const node = id !== 0n && !parked.has(id) ? nodes.get(id) ?? null : null
    return node && !node.disabled && (!modalOpen || !access.contains(node)) ? node : null
  }
  const setClass = (name, on) => { for (const c of containers) c.classList.toggle(name, on) }
  const parkNode = b => {
    b.dataset.offscreen = '1'
    b.style.position = 'fixed'
    b.style.left = '-9999px'
    b.style.top = '-9999px'
    b.style.width = '1px'
    b.style.height = '1px'
    b.style.opacity = '0'
    b.style.pointerEvents = 'none'
    b.style.overflow = 'hidden'
    b.style.transform = ''
  }
  const unparkNode = b => {
    delete b.dataset.offscreen
    b.style.position = ''
    b.style.left = ''
    b.style.top = ''
    b.style.width = ''
    b.style.height = ''
    b.style.opacity = ''
    b.style.pointerEvents = ''
    b.style.overflow = ''
  }
  const clearBlurDrop = b => {
    const entry = pendingBlurDrops.get(b)
    if (!entry) return undefined
    pendingBlurDrops.delete(b)
    if (entry.timer !== null && typeof clearTimeout === 'function') clearTimeout(entry.timer)
    return entry.id
  }
  const dropNode = (id, b) => {
    parked.delete(id)
    pendingMoves.delete(id)
    clearBlurDrop(b)
    if (unverifiedPointerFocus === b) unverifiedPointerFocus = null
    if (nodes.get(id) === b) nodes.delete(id)
    b.remove()
  }
  const scheduleBlurDrop = (id, b) => {
    if (!inAccess(b)) {
      const shouldClear = !syncing && lastFocus === id && !inAccess(document.activeElement)
      dropNode(id, b)
      if (shouldClear) action(focus, 0n)
      return
    }
    clearBlurDrop(b)
    // Keep `b` attached until `focusout` bubbles to `#access` / `#access-overlay` so an
    // external blur emits `action(focus, 0n)` before detaching; sweep on a macrotask (not a
    // microtask, which browsers run between `blur` and `focusout` while `activeElement` is
    // `body`) if a synthetic `blur` fires without a matching `focusout`.
    const entry = { id, timer: null }
    pendingBlurDrops.set(b, entry)
    if (typeof setTimeout === 'function') {
      entry.timer = setTimeout(() => {
        entry.timer = null
        if (destroyed || pendingBlurDrops.get(b) !== entry) return
        pendingBlurDrops.delete(b)
        if (!syncing && parked.has(id) && nodes.get(id) === b && !b.isComposing?.() && document.activeElement !== b) {
          const shouldClear = lastFocus === id && !inAccess(document.activeElement)
          dropNode(id, b)
          if (shouldClear) action(focus, 0n)
        }
      }, 0)
    }
  }
  const dropParked = (id, b) => {
    if (blurring === b) {
      scheduleBlurDrop(id, b)
      return
    }
    const shouldClear = !syncing && lastFocus === id && !inAccess(document.activeElement)
    dropNode(id, b)
    if (shouldClear) action(focus, 0n)
  }

  function insertPreservingFocus(b, host, ref, pointerMode) {
    const wasFocused = document.activeElement === b
    let saved = null, savedScroll = null
    if (wasFocused) {
      if (typeof b.setSelectionRange === 'function' && b.selectionStart != null && b.selectionEnd != null) {
        saved = { start: b.selectionStart, end: b.selectionEnd, dir: b.selectionDirection }
      }
      if (typeof b.scrollLeft === 'number') savedScroll = b.scrollLeft
    }
    b.setReparenting?.(true)
    try {
      host.insertBefore(b, ref)
      if (wasFocused) {
        focusEl(b, pointerMode)
        if (saved) b.setSelectionRange(saved.start, saved.end, saved.dir)
        if (savedScroll !== null) b.scrollLeft = savedScroll
      }
    } finally {
      b.setReparenting?.(false)
    }
  }

  function flushPendingMove(id, b) {
    const pending = pendingMoves.get(id)
    if (!pending || destroyed || nodes.get(id) !== b || b.isComposing?.()) return
    pendingMoves.delete(id)
    const { host, idx } = pending
    const ref = host.children[idx] ?? null
    if (b.parentNode === host && (ref === b || b.nextSibling === ref)) return
    const prevSyncing = syncing
    syncing = true
    try {
      insertPreservingFocus(b, host, ref === b ? b.nextSibling : ref)
    } finally {
      syncing = prevSyncing
    }
  }

  function create(id, input) {
    const b = document.createElement(input ? 'input' : 'button')
    if (input) {
      b.syncEditor = bindEditor(
        b,
        id,
        (cid, op, anchor, caret, text, basis) => {
          if (destroyed || nodes.get(id) !== b) return
          return commit(cid, op, anchor, caret, text, basis)
        },
        () => {
          if (destroyed || nodes.get(id) !== b) return
          if (parked.has(id) && !b.isComposing?.() && (document.activeElement !== b || lastFocus !== id)) {
            dropParked(id, b)
            return
          }
          flushPendingMove(id, b)
        },
      )
      const prevBlur = b.onblur
      b.onblur = e => {
        const prevBlurring = blurring
        blurring = b
        try {
          prevBlur?.(e)
        } finally {
          blurring = prevBlurring
        }
        if (!syncing && parked.has(id) && nodes.get(id) === b && !b.isComposing?.() && !pendingBlurDrops.has(b)) {
          scheduleBlurDrop(id, b)
        }
      }
    } else b.type = 'button'
    b.dataset.id = id.toString(16).padStart(16, '0')
    b.onfocus = () => {
      if (syncing) return
      const fromTab = !!pendingTab
        && !(typeof pendingTab === 'object' && pendingTab.defaultPrevented)
      noteTab(false)
      hadExternalBlur = false
      clearBlurDrop(b)
      for (const pid of [...parked]) {
        if (pid === id) continue
        const pb = nodes.get(pid)
        if (pb && !pb.isComposing?.()) dropNode(pid, pb)
      }
      const preValue = input ? b.value : ''
      const preSelectedAll = input && preValue.length > 0
        && b.selectionStart === 0 && b.selectionEnd === preValue.length
      const ambiguous = !fromTab && unverifiedPointerFocus === b
      if (fromTab || unverifiedPointerFocus !== b) unverifiedPointerFocus = null
      const focusMode = onUserFocus ? onUserFocus(b, input, fromTab, ambiguous) : null
      const pointerMode = focusMode
        ? focusMode.pointerMode
        : !!(getPointerMode && getPointerMode())
      const postBlur = !!(focusMode && focusMode.postBlur)
      setClass('pointer-focus', pointerMode)
      action(focus, id)
      if (input && !destroyed && nodes.get(id) === b && !b.readOnly && !b.isComposing?.()) {
        const end = encoder.encode(b.value).length
        const selectAll = (!pointerMode || postBlur)
          && (fromTab || (preSelectedAll && b.value === preValue))
        commit(id, EDIT_OP.select, selectAll ? 0 : end, end, '', b.syncEditor.rev())
      }
    }
    if (!input) b.onclick = () => action(press, id)
    nodes.set(id, b)
    return b
  }

  const onFocusOut = e => {
    const target = e.target
    const dropId = target ? clearBlurDrop(target) : undefined
    // Window blur keeps activeElement === target; in-page blur (e.g. clicking a div) moves it.
    const leftTarget = !!e.relatedTarget
      || (typeof document !== 'undefined' && document.activeElement !== target)
    if (!syncing && leftTarget && target === unverifiedPointerFocus) {
      unverifiedPointerFocus = null
    }
    if (!syncing && !inAccess(e.relatedTarget) && e.relatedTarget !== access.parentNode) {
      hadExternalBlur = true
    }
    const emitClear = !syncing && !inAccess(e.relatedTarget) && (dropId === undefined || lastFocus === dropId)
    if (dropId !== undefined && !syncing && parked.has(dropId) && !target.isComposing?.() && nodes.get(dropId) === target) {
      dropNode(dropId, target)
    }
    if (emitClear) action(focus, 0n)
  }
  const onKeyDown = e => {
    if (e.defaultPrevented || e.metaKey || e.altKey || e.ctrlKey || e.isComposing) {
      noteTab(false)
      return
    }
    const wasPointer = !!(getPointerMode && getPointerMode())
    if (isTextTarget(e.target)) {
      if (isNodeComposing(e.target) || e.keyCode === 229) {
        noteTab(false)
        return
      }
      const forward = inAccess(e.target) && (
        (e.key === 'Escape' && isEditableTarget(e.target)) ||
        (e.key === 'Enter' && isInputElement(e.target))
      )
      if (forward) {
        noteTab(false)
        e.preventDefault()
        setClass('pointer-focus', false)
        if (!e.repeat) send(ev.key, e.shiftKey ? 2 : 0, keyCode(e.key))
        else if (wasPointer) send(ev.key, 0, 0)
        return
      }
      if (e.key === 'Tab') {
        setClass('pointer-focus', false)
        noteTab(e)
        if (wasPointer) send(ev.key, 0, 0)
      } else {
        noteTab(false)
      }
      return
    }
    noteTab(e.key === 'Tab' && e.keyCode !== 229 ? e : false)
    const code = keyCode(e.key)
    if (code || isNavKey(e.key)) setClass('pointer-focus', false)
    if (!code) {
      // Emit zero-key sentinel when switching from pointer to keyboard so Blood clears
      // pointer modality without preventing native Tab/Shift+Tab or arrow navigation.
      if (wasPointer && isNavKey(e.key)) send(ev.key, 0, 0)
      return
    }
    e.preventDefault()
    if (!e.repeat) send(ev.key, e.shiftKey ? 2 : 0, code)
    else if (wasPointer) send(ev.key, 0, 0)
  }
  for (const c of containers) {
    c.addEventListener('focusout', onFocusOut)
    c.onkeydown = onKeyDown
  }

  const sync = (frame, pointerDown) => {
    const prevSyncing = syncing
    syncing = true
    let clearedParkedFocus = false
    let holdUsable = false
    let restoredFocusId = 0n
    const active = document.activeElement
    const prevFocus = lastFocus
    const nextFocus = frame.focus ?? 0n
    const surfaceEl = access.parentNode
    const isSurfaceOwned = node => !!node && (inAccess(node) || (surfaceEl != null && node === surfaceEl))
    const activeWasOwned = isSurfaceOwned(active)
    const activeWasInBase = !!(active && access.contains(active))
    const activeWasInAccess = inAccess(active)
    const activeComposing = !!(activeWasInAccess && active.isComposing?.())
    // Capture the active control's ID before control reconciliation drops occluded/removed nodes.
    const activeId = activeWasInAccess ? controlIdFor(active) : 0n
    if (activeWasOwned) hadExternalBlur = false
    try {
      lastFocus = nextFocus
      const pointerFocus = !!(pointerDown || frame.pointerFocus || (getPointerMode && getPointerMode()))
      setClass('blood-focus', !!frame.ring && !pointerFocus)
      if (pointerFocus) setClass('pointer-focus', true)
      else if (getPointerMode || frame.pointerFocus === false || frame.ring || !frame.focus) setClass('pointer-focus', false)
      const live = new Set()
      let baseIx = 0, ovIx = 0
      for (const c of frame.controls) {
        live.add(c.id)
        const isOverlay = !!(c.flags & CTRL_OVERLAY)
        const host = (isOverlay && accessOverlay) ? accessOverlay : access
        const idx = host === accessOverlay ? ovIx++ : baseIx++
        const input = c.role === ROLE.textField
        let b = nodes.get(c.id)
        if (b && input !== isInputElement(b)) { dropNode(c.id, b); b = null }
        b ??= create(c.id, input)
        if (parked.delete(c.id)) {
          clearBlurDrop(b)
          unparkNode(b)
        }
        const [x, y, w, h] = c.rect
        b.style.transform = `translate3d(${x}px,${y}px,0)`
        b.style.width = `${w}px`
        b.style.height = `${h}px`
        const disabled = !!(c.flags & A11Y_FLAG.disabled)
        if (b.disabled !== disabled) b.disabled = disabled
        const readOnly = !!(c.flags & A11Y_FLAG.readOnly)
        if (input) {
          if (b.readOnly !== readOnly) b.readOnly = readOnly
          // Match View.field: empty editable fields show their label as hint;
          // read-only fields stay blank. A11yNode carries field_label only.
          const placeholder = readOnly ? '' : (c.name ?? '')
          if (b.placeholder !== placeholder) b.placeholder = placeholder
        }
        if (b.ariaLabel !== c.name) b.ariaLabel = c.name
        if (input) b.syncEditor(c, frame)
        const isPlainButton = !input && c.role !== ROLE.switch
        if (isPlainButton && (c.flags & A11Y_FLAG.selectable)) b.ariaPressed = String(!!(c.flags & A11Y_FLAG.selected))
        else b.removeAttribute('aria-pressed')
        // Only emit aria-expanded="true" on plain buttons: the 6-bit A11Y_FLAG ABI has no EXPANDABLE
        // bit, and ARIA 1.2 disallows aria-expanded on textbox/switch (and aria-posinset/aria-setsize
        // on button/switch/checkbox/textbox; posInSet/setSize stay decoded for Phase 1 set roles).
        if (isPlainButton && (c.flags & A11Y_FLAG.expanded)) b.setAttribute('aria-expanded', 'true')
        else b.removeAttribute('aria-expanded')
        b.removeAttribute('aria-posinset')
        b.removeAttribute('aria-setsize')
        const isMixedSwitch = c.role === ROLE.switch && c.value === 'mixed'
        if (c.role === ROLE.switch) {
          const wantRole = isMixedSwitch ? 'checkbox' : 'switch'
          const checked = isMixedSwitch ? 'mixed' : String(!!(c.flags & A11Y_FLAG.checked))
          if (b.role !== wantRole) b.role = wantRole
          if (b.ariaChecked !== checked) b.ariaChecked = checked
        } else if (b.role) {
          b.removeAttribute('role')
          b.removeAttribute('aria-checked')
        }
        const desc = !input && c.value && c.value !== c.name && !isMixedSwitch ? c.value : ''
        if (desc) b.setAttribute('aria-description', desc)
        else b.removeAttribute('aria-description')
        const ref = host.children[idx] ?? null
        if (b.parentNode === host && (ref === b || b.nextSibling === ref)) {
          pendingMoves.delete(c.id)
        } else if (b.parentNode && typeof host.moveBefore === 'function' && b.isConnected && host.isConnected && (!b.getRootNode || !host.getRootNode || b.getRootNode() === host.getRootNode())) {
          pendingMoves.delete(c.id)
          b.setReparenting?.(true)
          try {
            host.moveBefore(b, ref === b ? b.nextSibling : ref)
          } finally {
            b.setReparenting?.(false)
          }
        } else if (b.parentNode && b.isComposing?.()) {
          pendingMoves.set(c.id, { host, idx })
        } else {
          pendingMoves.delete(c.id)
          insertPreservingFocus(b, host, ref === b ? b.nextSibling : ref, pointerFocus)
        }
      }
      for (const [id, b] of nodes) {
        if (live.has(id)) continue
        if (isInputElement(b) && frame.focus === id && frame.focusValue === null) {
          if (!b.readOnly) b.readOnly = true
          b.cancelComposition?.(false)
        }
        const composing = !!b.isComposing?.()
        if (isEditableTarget(b) && (composing || (document.activeElement === b && frame.focus === id))) {
          pendingMoves.delete(id)
          if (!parked.has(id)) {
            parked.add(id)
            parkNode(b)
          }
          if (frame.focus === id && frame.focusValue !== undefined && frame.focusValue !== null) {
            if (b.readOnly) b.readOnly = false
            b.syncEditor({ value: frame.focusValue }, frame)
          }
          continue
        }
        if (parked.has(id) && !composing && frame.focus === id && !inAccess(document.activeElement)) {
          clearedParkedFocus = true
        }
        dropNode(id, b)
      }
      const activeStillComposing = !!(activeWasInAccess && active.isComposing?.())
      const wantModal = !!(frame.modal && accessOverlay)
      let modalJustOpened = false
      let modalRestoreTarget = null
      let modalRestoreId = 0n
      if (wantModal && !modalOpen) {
        modalOpen = true
        modalJustOpened = true
        prevAccessInert = !!access.inert
        prevAccessAriaHidden = access.getAttribute?.('aria-hidden') ?? null
        prevOverlayRole = accessOverlay.getAttribute?.('role') ?? null
        prevOverlayAriaModal = accessOverlay.getAttribute?.('aria-modal') ?? null
        prevOverlayTabIndex = accessOverlay.getAttribute?.('tabindex') ?? null
        prevOverlayAriaLabel = accessOverlay.getAttribute?.('aria-label') ?? null
        modalReturnId = 0n
        modalReturnEl = null
        if (active && (activeWasInBase || (surfaceEl != null && active === surfaceEl))) {
          modalReturnEl = active
          modalReturnId = activeId
        } else if (activeWasInAccess) {
          modalReturnEl = surfaceEl ?? null
        }
        access.inert = true
        access.setAttribute?.('aria-hidden', 'true')
        accessOverlay.setAttribute?.('role', 'dialog')
        accessOverlay.setAttribute?.('aria-modal', 'true')
        if (prevOverlayAriaLabel === null && accessOverlay.getAttribute?.('aria-labelledby') == null) {
          accessOverlay.setAttribute?.('aria-label', 'Dialog')
        }
      } else if (!wantModal && modalOpen) {
        restoreModalAttrs()
        const savedId = modalReturnId
        const savedEl = modalReturnEl
        modalReturnId = 0n
        modalReturnEl = null
        const body = typeof document !== 'undefined' ? document.body : null
        const docEl = typeof document !== 'undefined' ? document.documentElement : null
        const canRestore = !activeStillComposing && (
          activeWasOwned || (lastSyncOwned && !hadExternalBlur && (active == null || active === body || active === docEl))
        )
        if (canRestore && (nextFocus === 0n || nextFocus === savedId)) {
          const byId = savedId !== 0n && !parked.has(savedId) ? nodes.get(savedId) ?? null : null
          let cand = savedId !== 0n ? byId : savedEl
          if (!cand || cand.dataset?.offscreen === '1' || cand.disabled || cand.isConnected === false || !isSurfaceOwned(cand)) {
            cand = surfaceEl ?? null
          }
          if (cand && typeof cand.focus === 'function') {
            modalRestoreTarget = cand
            if (byId && cand === byId) modalRestoreId = savedId
          }
        }
      }

      const focusMoved = nextFocus !== prevFocus
      if (focusMoved) syncedFocus = 0n
      const target = liveUsable(nextFocus)
      const targetUsable = !!target
      holdUsable = !!liveUsable(heldFocusId)
      const effectiveComposing = activeStillComposing && !(modalOpen && activeWasInBase)
      const focusDom = el => {
        if (!el || typeof el.focus !== 'function') return
        el.setReparenting?.(true)
        try {
          focusEl(el, pointerFocus)
        } finally {
          el.setReparenting?.(false)
        }
      }
      const focusOverlayFallback = () => {
        if (!accessOverlay) return
        const firstOv = [...(accessOverlay.children ?? [])].find(ch => !ch.disabled && !ch.dataset?.offscreen && typeof ch.focus === 'function')
        if (firstOv) {
          if (document.activeElement !== firstOv) focusDom(firstOv)
          for (const [id, b] of nodes) {
            if (b === firstOv) { syncedFocus = id; if (nextFocus !== id) restoredFocusId = id; break }
          }
        } else if (typeof accessOverlay.focus === 'function') {
          if (prevOverlayTabIndex === null) accessOverlay.setAttribute?.('tabindex', '-1')
          if (document.activeElement !== accessOverlay) focusDom(accessOverlay)
        } else if (surfaceEl && document.activeElement !== surfaceEl) {
          focusDom(surfaceEl)
        }
      }
      if (pointerDown) {
        if (targetUsable) {
          focusEl(target, true)
          syncedFocus = nextFocus
        } else if (modalJustOpened && activeWasInBase) {
          focusOverlayFallback()
        }
      } else if (!effectiveComposing && !holdUsable) {
        if (targetUsable && syncedFocus !== nextFocus && activeWasOwned) {
          if (document.activeElement !== target) focusDom(target)
          syncedFocus = nextFocus
        } else if (targetUsable && document.activeElement === target) {
          syncedFocus = nextFocus
        } else if (modalJustOpened && activeWasOwned && (!accessOverlay.contains(active) || active.isConnected === false)) {
          focusOverlayFallback()
        } else if (modalRestoreTarget && document.activeElement !== modalRestoreTarget) {
          focusDom(modalRestoreTarget)
          if (modalRestoreId !== 0n) {
            syncedFocus = modalRestoreId
            if (nextFocus === 0n) restoredFocusId = modalRestoreId
          }
        } else if (focusMoved && nextFocus === 0n && activeWasInAccess) {
          if (modalOpen) focusOverlayFallback()
          else if (surfaceEl && typeof surfaceEl.focus === 'function') focusDom(surfaceEl)
          else active.blur?.()
        } else if (modalOpen && activeWasOwned && (!accessOverlay.contains(document.activeElement) || document.activeElement?.isConnected === false)) {
          focusOverlayFallback()
        }
      }
      lastSyncOwned = isSurfaceOwned(document.activeElement)
    } finally {
      syncing = prevSyncing
    }
    if (clearedParkedFocus && !holdUsable && !destroyed && !syncing) action(focus, 0n)
    else if (restoredFocusId !== 0n && !destroyed && !syncing) action(focus, restoredFocusId)
  }
  sync.noteTab = noteTab
  sync.focusEl = focusEl
  const captureFocus = () => {
    if (destroyed || typeof document === 'undefined') return null
    const rawId = controlIdFor(document.activeElement)
    const docFocused = typeof document.hasFocus === 'function'
      ? document.hasFocus()
      : !hadExternalBlur
    return { rawId, activeId: docFocused && !parked.has(rawId) ? rawId : 0n }
  }
  sync.captureFocus = captureFocus
  sync.withHeldFocus = (id, fn) => {
    const prev = heldFocusId
    heldFocusId = id
    try { return fn() } finally { heldFocusId = prev }
  }
  sync.reconcileFocus = (intended = null, dropped = false) => {
    if (destroyed || syncing) return
    const snap = intended ?? captureFocus()
    if (!snap) return
    if (snap.activeId !== 0n) {
      if (liveUsable(snap.activeId)) {
        hadExternalBlur = false
        if (snap.activeId !== lastFocus) action(focus, snap.activeId)
        else syncedFocus = snap.activeId
      } else if (lastFocus !== 0n && syncedFocus !== 0n && !modalOpen
          && typeof document !== 'undefined' && controlIdFor(document.activeElement) === 0n) {
        action(focus, 0n)
      }
    } else if (lastFocus !== 0n && !(snap.rawId === lastFocus && parked.has(lastFocus))
        && (syncedFocus !== 0n || dropped)) {
      action(focus, 0n)
    }
  }
  sync.destroy = () => {
    destroyed = true
    heldFocusId = 0n
    unverifiedPointerFocus = null
    noteTab(false)
    restoreModalAttrs()
    lastSyncOwned = false
    hadExternalBlur = false
    modalReturnId = 0n
    modalReturnEl = null
    for (const c of containers) {
      c.removeEventListener('focusout', onFocusOut)
      c.onkeydown = null
    }
    for (const b of [...pendingBlurDrops.keys()]) clearBlurDrop(b)
    for (const id of [...parked]) nodes.get(id)?.remove()
    parked.clear()
    pendingMoves.clear()
    nodes.clear()
  }
  return sync
}

function normalizeHostOptions(surface, opts) {
  if (opts === null || typeof opts !== 'object') {
    throw TypeError('opts must be an object')
  }
  const dataset = surface.dataset
  const captureScroll = opts.captureScroll !== undefined
    ? !!opts.captureScroll : dataset?.captureScroll === 'true'
  const wheel = opts.wheel !== undefined ? opts.wheel : (dataset?.wheel || 'auto')
  if (wheel !== 'auto' && wheel !== 'focused' && wheel !== 'none') {
    throw RangeError("Invalid wheel mode: expected 'auto', 'focused', or 'none'")
  }
  const openFn = opts.open
  if (openFn !== undefined && typeof openFn !== 'function') {
    throw TypeError('opts.open must be a function')
  }
  const wasmOpt = opts.wasm !== undefined ? opts.wasm : 'surface.wasm'
  const isWasmUrl = typeof wasmOpt === 'string' || isUrlObject(wasmOpt)
  if (!isWasmUrl && !isWasmSource(wasmOpt)) {
    throw TypeError('opts.wasm must be a URL, string, BufferSource, or WebAssembly.Module')
  }
  const injectStyle = opts.injectStyle !== undefined ? opts.injectStyle : true
  if (typeof injectStyle !== 'boolean') {
    throw TypeError('opts.injectStyle must be a boolean')
  }
  const reservedKeys = new Set()
  if (opts.reservedKeys !== undefined) {
    const raw = opts.reservedKeys
    if (typeof raw === 'string' || raw === null || typeof raw[Symbol.iterator] !== 'function') {
      throw TypeError('opts.reservedKeys must be an iterable of strings')
    }
    for (const k of raw) {
      if (typeof k !== 'string') throw TypeError('opts.reservedKeys entries must be strings')
      reservedKeys.add(k)
    }
  }
  const rendererOpts = normalizeRendererOptions(opts)
  return { captureScroll, wheel, openFn, wasmOpt, isWasmUrl, injectStyle, onError: undefined, reservedKeys, rendererOpts }
}

const activeSurfacesByDoc = new WeakMap()
const fallbackActiveSurfaces = new Set()
const getActiveSurfaces = doc => {
  if (!doc || (typeof doc !== 'object' && typeof doc !== 'function')) return fallbackActiveSurfaces
  let set = activeSurfacesByDoc.get(doc)
  if (!set) { set = new Set(); activeSurfacesByDoc.set(doc, set) }
  return set
}
let cachedNodeCtor = null
let cachedParentGet = null
let cachedNodeContains = null
let cachedNodeTypeGet = null
let cachedOwnerDocGet = null
// Read Node.prototype accessors directly so named <form> controls (e.g. name="parentNode",
// "contains", "nodeType", or "ownerDocument") cannot shadow DOM lookups or create a cycle.
// Rely on WebIDL's native brand check (via try/catch) rather than `instanceof Node` so adopted
// same-origin iframe nodes that retain their original realm's prototype still traverse cleanly.
const syncNodeAccessors = () => {
  if (typeof Node !== 'function') {
    cachedNodeCtor = cachedParentGet = cachedNodeContains = cachedNodeTypeGet = cachedOwnerDocGet = null
    return null
  }
  if (cachedNodeCtor !== Node) {
    const proto = Node.prototype
    const parentGet = proto ? Object.getOwnPropertyDescriptor(proto, 'parentNode')?.get ?? null : null
    const nodeContainsFn = typeof proto?.contains === 'function' ? proto.contains : null
    const nodeTypeGet = proto ? Object.getOwnPropertyDescriptor(proto, 'nodeType')?.get ?? null : null
    const ownerDocGet = proto ? Object.getOwnPropertyDescriptor(proto, 'ownerDocument')?.get ?? null : null
    cachedParentGet = parentGet
    cachedNodeContains = nodeContainsFn
    cachedNodeTypeGet = nodeTypeGet
    cachedOwnerDocGet = ownerDocGet
    cachedNodeCtor = Node
  }
  return Node
}
const callNodeGetter = (getter, node) => {
  if (!getter) return undefined
  try { return getter.call(node) } catch { return undefined }
}
const getParentNode = (node, NodeCtor) => (
  NodeCtor ? (callNodeGetter(cachedParentGet, node) ?? null) : node.parentNode
)
const getNodeType = node => (
  syncNodeAccessors() ? callNodeGetter(cachedNodeTypeGet, node) : node.nodeType
)
const getOwnerDocument = node => (
  syncNodeAccessors() ? (callNodeGetter(cachedOwnerDocGet, node) ?? null) : node.ownerDocument
)
const nodeContains = (a, b) => {
  if (!a || !b || typeof b !== 'object') return false
  if (a === b) return true
  const NodeCtor = syncNodeAccessors()
  if (NodeCtor) {
    if (cachedNodeContains) {
      try { return !!cachedNodeContains.call(a, b) } catch { return false }
    }
  } else if (typeof a.contains === 'function') {
    return !!a.contains(b)
  }
  for (let cur = getParentNode(b, NodeCtor); cur && typeof cur === 'object'; cur = getParentNode(cur, NodeCtor)) {
    if (cur === a) return true
  }
  return false
}
const nearestSurface = (surfaces, node) => {
  if (!node || typeof node !== 'object' || surfaces.size === 0) return null
  if (surfaces.has(node)) return node
  const NodeCtor = syncNodeAccessors()
  for (let cur = getParentNode(node, NodeCtor); cur && typeof cur === 'object'; cur = getParentNode(cur, NodeCtor)) {
    if (surfaces.has(cur)) return cur
  }
  return null
}

export async function mount(root, opts = {}) {
  if (root === null || typeof root !== 'object' || getNodeType(root) !== 1) {
    throw TypeError('mount root must be an Element')
  }
  const cfg = normalizeHostOptions(root, opts)
  if (opts.onError !== undefined && typeof opts.onError !== 'function') {
    throw TypeError('opts.onError must be a function')
  }
  cfg.onError = opts.onError
  const { pause, resume, teardown, kind } = await attachHost(root, cfg, null)
  return { pause, resume, destroy: teardown, kind }
}

export async function start(opts = {}) {
  const surface = el('surface'), access = el('access'), back = el('back'), labelsEl = el('labels')
  const missing = [
    ['#surface', surface],
    ['#access', access],
    ['#back', back],
    ['#labels', labelsEl],
  ].filter(([, node]) => !node).map(([id]) => id)
  if (missing.length) {
    throw Error(`Missing required surface element: ${missing.join(', ')}`)
  }
  const cfg = normalizeHostOptions(surface, opts)
  const { teardown } = await attachHost(surface, cfg, { access, back, labelsEl })
  return teardown
}

async function attachHost(surface, cfg, previewNodes) {
  const preview = previewNodes !== null
  const { captureScroll, wheel, openFn, wasmOpt, isWasmUrl, injectStyle, onError, reservedKeys, rendererOpts } = cfg
  const doc = getOwnerDocument(surface) ?? (typeof document !== 'undefined' ? document : null)
  if (!preview && !doc) throw Error('mount root has no ownerDocument')
  const surfaces = getActiveSurfaces(doc)
  for (const other of surfaces) {
    if (other === surface || nodeContains(other, surface) || nodeContains(surface, other)) {
      throw Error(other === surface
        ? 'surface root already has an active host'
        : 'surface root cannot be nested inside or contain another active host')
    }
  }
  const rawHeight = surface.dataset?.height
  const fixedHeight = rawHeight && rawHeight !== 'auto' ? posFinite(Number(rawHeight)) : 0
  let restoreHeight = null
  const addedClasses = []
  const addClassOnce = (node, cls) => {
    if (node?.classList && !node.classList.contains(cls)) {
      node.classList.add(cls)
      addedClasses.push([node, cls])
      return true
    }
    return false
  }
  const createdNodes = []
  let createdOverlayIds = []
  let back, labelsEl, access, overlayBack, overlayLabels, accessOverlay
  let liveBack = null, liveOverlayBack = null
  let addedBackClass = false, addedOverlayClass = false
  let ink, overlayInk
  let releaseHostStyle = () => {}
  let releaseLiveRegions = () => {}
  let announcer = createAnnouncer(null, null)
  const removeCreatedOverlays = () => {
    surfaces.delete(surface)
    announcer.destroy()
    if (preview) {
      for (const id of createdOverlayIds) el(id)?.remove()
    } else {
      for (const node of createdNodes) node.remove?.()
      if (liveBack && liveBack !== back) liveBack.remove?.()
      if (liveOverlayBack && liveOverlayBack !== overlayBack) liveOverlayBack.remove?.()
    }
    while (addedClasses.length) {
      const [node, cls] = addedClasses.pop()
      node.classList?.remove(cls)
    }
    restoreHeight?.()
    restoreHeight = null
    releaseLiveRegions()
    releaseHostStyle()
  }
  surfaces.add(surface)
  try {
    if (fixedHeight > 0 && surface.style) {
      if (!preview) {
        const hadHeight = Object.prototype.hasOwnProperty.call(surface.style, 'height')
        const prevHeight = surface.style.height
        restoreHeight = () => {
          if (hadHeight || prevHeight !== undefined) surface.style.height = prevHeight
          else delete surface.style.height
        }
      }
      surface.style.height = `${fixedHeight}px`
    }
    if (preview) {
      ;({ access, back, labelsEl } = previewNodes)
      ink = labelsEl.getContext('2d')
      ;({ overlayBack, overlayLabels, accessOverlay, createdIds: createdOverlayIds } = ensureOverlayCanvases(surface, access))
      overlayInk = overlayLabels.getContext('2d')
    } else {
      const makeLayer = (tag, ariaHidden) => {
        const node = doc.createElement(tag)
        if (ariaHidden) node.setAttribute?.('aria-hidden', 'true')
        surface.appendChild(node)
        createdNodes.push(node)
        return node
      }
      back = makeLayer('canvas', true)
      labelsEl = makeLayer('canvas', true)
      access = makeLayer('div', false)
      overlayBack = makeLayer('canvas', true)
      overlayLabels = makeLayer('canvas', true)
      accessOverlay = makeLayer('div', false)
      ink = labelsEl.getContext('2d')
      overlayInk = overlayLabels.getContext('2d')
    }
    liveBack = back
    liveOverlayBack = overlayBack
    addClassOnce(surface, 'blood-ui-surface')
    addedBackClass = addClassOnce(back, 'blood-ui-back')
    addClassOnce(labelsEl, 'blood-ui-labels')
    addClassOnce(access, 'blood-ui-access')
    addedOverlayClass = addClassOnce(overlayBack, 'blood-ui-overlay')
    addClassOnce(overlayLabels, 'blood-ui-overlay-labels')
    addClassOnce(accessOverlay, 'blood-ui-access-overlay')
    if (injectStyle) releaseHostStyle = ensureHostStyle(doc)
    const live = ensureLiveRegions(surface)
    releaseLiveRegions = live.release
    announcer = createAnnouncer(live.polite, live.assertive)
  } catch (err) {
    removeCreatedOverlays()
    throw err
  }
  // Canvas 2D renderer() reports each cloned canvas right after replaceWith(), including on partial failure.
  const onReplaceCanvas = (prev, next) => {
    if (next === prev) return
    let cls = null
    if (prev === back) {
      liveBack = next
      if (addedBackClass) cls = 'blood-ui-back'
    } else if (prev === overlayBack) {
      liveOverlayBack = next
      if (addedOverlayClass) cls = 'blood-ui-overlay'
    } else {
      return
    }
    if (cls && next?.classList) {
      if (!next.classList.contains(cls)) next.classList.add(cls)
      addedClasses.push([next, cls])
    }
  }
  const ownCanvases = () => [liveBack, labelsEl, liveOverlayBack, overlayLabels]

  let startupLoss = null
  let runtimeReady = false
  const onDeviceLost = err => {
    if (!runtimeReady) {
      startupLoss ??= err
      return
    }
    failRuntime(err, true)
  }
  const [wasmRes, renRes] = await Promise.allSettled([
    isWasmUrl ? Promise.resolve().then(() => load(wasmOpt)).then(r => r.arrayBuffer()) : Promise.resolve(wasmOpt),
    renderer(back, onDeviceLost, overlayBack, { ...rendererOpts, onReplaceCanvas }),
  ])
  let destroyRenderer = renRes.status === 'fulfilled' ? renRes.value[2] : () => {}
  if (wasmRes.status === 'rejected') { destroyRenderer(); removeCreatedOverlays(); throw wasmRes.reason }
  if (renRes.status === 'rejected') { removeCreatedOverlays(); throw renRes.reason }
  if (startupLoss) { destroyRenderer(); removeCreatedOverlays(); throw startupLoss }
  const wasmSource = wasmRes.value
  const [kind, draw] = renRes.value
  let width = 0, height = fixedHeight || posFinite(surface.clientHeight) || 134
  let scale = 1, serial = 0, sendSeq = 0, raf = 0, rafGen = 0, rafStep = false, timer = 0, pointer = null, pointerCaptured = false
  let detachWindowPointer = null, observer = null, sync = null, touch = null, tornDown = false
  let paused = false, resizeWhilePaused = false, pendingWake = false, cancelOnResume = false, focusDroppedWhilePaused = false
  let mounted = false, hasStartupErr = false, startupErr = null
  let lastInputWasPointer = false, bloodPointerMode = false
  let blurredSinceInput = false, syncKeyModeOnFocus = false
  let lastFrame = null, lastStepNow = 0, needsPaint = true, lastPaintedPointerFocus = false
  let showShapes = !preview || el('back-toggle')?.checked !== false
  let showLabels = !preview || el('labels-toggle')?.checked !== false
  let lastInterleaved = false
  const reportError = preview ? fail : (onError ?? (err => console.error(err)))
  function applyShapesVis() {
    const vis = showShapes ? 'visible' : 'hidden'
    const backEl = el('back')
    if (backEl) backEl.style.visibility = vis
    const ov = el('overlay')
    if (ov) ov.style.visibility = vis
    access.classList.toggle('no-shapes', !showShapes)
    accessOverlay.classList.toggle('no-shapes', !showShapes)
  }
  function applyLabelsVis() {
    const vis = showLabels ? 'visible' : 'hidden'
    const lbl = el('labels')
    if (lbl) lbl.style.visibility = vis
    const ovl = el('overlay-labels')
    if (ovl) ovl.style.visibility = vis
  }
  const cleanups = []
  const listen = (target, type, fn, opts) => {
    if (!target) return
    target.addEventListener(type, fn, opts)
    cleanups.push(() => target.removeEventListener(type, fn, opts))
  }
  let ui
  try {
    ui = await openWindow(
      wasmSource,
      posFinite(surface.clientWidth),
      height,
      matchMedia('(prefers-reduced-motion: reduce)').matches,
      openFn ? { open: openFn } : undefined,
    )
  } catch (err) {
    destroyRenderer()
    removeCreatedOverlays()
    throw err
  }
  if (startupLoss) {
    destroyRenderer()
    removeCreatedOverlays()
    try { ui?.close() } catch {}
    throw startupLoss
  }
  runtimeReady = true

  function clearRaf() {
    if (raf) { cancelAnimationFrame(raf); raf = 0 }
    rafGen++
    rafStep = false
  }

  function clearSchedule() {
    clearRaf()
    if (timer) { clearTimeout(timer); timer = 0 }
  }

  function paintDirty(frame) {
    // render.js suppresses the focus-ring quad from frame.pointerFocus, so repaint on modality flips.
    return needsPaint || !!frame.pointerFocus !== lastPaintedPointerFocus
  }

  function paint(frame) {
    if (raf && !rafStep) clearRaf()
    lastInterleaved = !!draw(frame, width, height, scale, { baseInk: ink, overlayInk, showShapes, showLabels })
    lastPaintedPointerFocus = !!frame.pointerFocus
    needsPaint = false
  }

  function flushPaint() {
    if (tornDown || paused || ui.dead || !lastFrame || !(width > 0 && height > 0)) return
    if (!paintDirty(lastFrame)) return
    try {
      paint(lastFrame)
    } catch (err) {
      failRuntime(err)
    }
  }

  function ensureRaf(step) {
    if (paused || tornDown || ui.dead) {
      if (paused) pendingWake = true
      return
    }
    rafStep = step
    if (raf) return
    const gen = ++rafGen
    raf = requestAnimationFrame(() => {
      if (gen !== rafGen || paused || tornDown) return
      const runStep = rafStep
      raf = 0
      rafStep = false
      if (runStep) send(0, 0, 0, 0, performance.now(), false, true)
      else flushPaint()
    })
  }

  function scheduleFrame(frame) {
    if (timer) { clearTimeout(timer); timer = 0 }
    if (paused || tornDown || ui.dead) {
      clearRaf()
      if (paused && frame && (frame.wakeup.kind !== 'idle' || paintDirty(frame))) pendingWake = true
      return
    }
    if (frame.wakeup.kind === 'now') {
      // Reuse any pending rAF so repeated or alternating inputs cannot starve painting;
      // the animation-frame step paints the latest frame, flushing any pending dirty state.
      ensureRaf(true)
    } else {
      if (frame.wakeup.kind === 'at') {
        const waitMs = clampTimeoutMs(frame.wakeup.deadline - performance.now())
        timer = setTimeout(() => { timer = 0; if (!paused) send() }, waitMs)
      }
      if (paintDirty(frame) && width > 0 && height > 0) ensureRaf(false)
      else clearRaf()
    }
  }

  function releasePointer() {
    if (detachWindowPointer) {
      const detach = detachWindowPointer
      detachWindowPointer = null
      detach()
    }
    if (pointer === null) return
    const id = pointer
    const wasCaptured = pointerCaptured
    pointer = null
    pointerCaptured = false
    if (!wasCaptured || typeof surface.releasePointerCapture !== 'function') return
    try {
      if (typeof surface.hasPointerCapture !== 'function' || surface.hasPointerCapture(id)) {
        surface.releasePointerCapture(id)
      }
    } catch {}
  }

  function teardown() {
    if (tornDown) return
    tornDown = true
    lastFrame = null
    lastInterleaved = false
    needsPaint = true
    releasePointer()
    observer?.disconnect()
    clearSchedule()
    sync?.destroy()
    while (cleanups.length) cleanups.pop()()
    destroyRenderer()
    while (access.firstChild) access.firstChild.remove()
    while (accessOverlay.firstChild) accessOverlay.firstChild.remove()
    removeCreatedOverlays()
    try { ui?.close() } catch {}
  }

  function pause() {
    if (tornDown || paused) return
    const hadPointer = pointer !== null
    if (!ui.dead) touch?.blur()
    else touch?.reset()
    if (tornDown || paused) return
    releasePointer()
    if (hadPointer && !ui.dead) send(ev.cancel)
    if (tornDown || paused) return
    paused = true
    if (raf || timer) pendingWake = true
    clearSchedule()
    touch?.reset()
  }

  function resume() {
    if (tornDown || !paused) return
    paused = false
    const hadResize = resizeWhilePaused
    const hadWake = pendingWake
    const hadCancel = cancelOnResume
    const hadFocusKeyMode = syncKeyModeOnFocus
    const hadDroppedFocus = focusDroppedWhilePaused
    resizeWhilePaused = false
    pendingWake = false
    cancelOnResume = false
    focusDroppedWhilePaused = false
    syncKeyModeOnFocus = false
    if (ui.dead) return
    const prevSeq = sendSeq
    const intended = sync?.captureFocus() ?? null
    if (hadCancel) {
      if (sync && intended?.activeId) sync.withHeldFocus(intended.activeId, () => send(ev.cancel))
      else send(ev.cancel)
      if (tornDown || ui.dead || paused) return
    }
    syncKeyModeOnFocus = hadFocusKeyMode
    sync?.reconcileFocus(intended, hadDroppedFocus)
    syncKeyModeOnFocus = false
    if (tornDown || ui.dead || paused) return
    if (hadFocusKeyMode && intended?.activeId && bloodPointerMode && !lastInputWasPointer) {
      send(ev.key, 0, 0)
      if (tornDown || ui.dead || paused) return
    }
    resize()
    if (tornDown || ui.dead || paused || sendSeq !== prevSeq) return
    if (lastFrame && (hadWake || hadResize || paintDirty(lastFrame) || lastFrame.wakeup.kind !== 'idle')) {
      if (typeof requestAnimationFrame !== 'function') {
        if (paintDirty(lastFrame)) flushPaint()
        if (!tornDown && !ui.dead && !paused && lastFrame && lastFrame.wakeup.kind === 'at') {
          scheduleFrame(lastFrame)
        }
      } else {
        scheduleFrame(lastFrame)
      }
    }
  }

  function failRuntime(err, forceTeardown = false) {
    if (tornDown) return
    lastFrame = null
    lastInterleaved = false
    needsPaint = true
    if (!preview && !mounted) {
      if (!hasStartupErr) { hasStartupErr = true; startupErr = err }
      teardown()
      return
    }
    if (forceTeardown || ui?.dead) teardown()
    else clearSchedule()
    reportError(err)
  }

  function send(type = 0, mods = 0, a = 0, b = 0, now = performance.now(), deferCommit = false, paintNow = false) {
    if (tornDown || ui.dead) { syncKeyModeOnFocus = false; return null }
    if (paused) {
      if (type === ev.access && mods === focus) focusDroppedWhilePaused = true
      return null
    }
    const syncFocusKeyMode = syncKeyModeOnFocus
    syncKeyModeOnFocus = false
    const mySeq = ++sendSeq
    const prevInterleaved = lastInterleaved
    let frame
    lastFrame = null
    lastInterleaved = false
    try {
      let preQuit = false
      if (type === ev.down) {
        bloodPointerMode = true
        blurredSinceInput = false
      } else if (type === ev.key) {
        lastInputWasPointer = false
        bloodPointerMode = false
        blurredSinceInput = false
      } else if (type === ev.access && mods === focus && syncFocusKeyMode && bloodPointerMode
          && (a !== 0 || b !== 0)) {
        // Post-blur keyboard focus (such as address-bar Tab with no keydown) drops JS
        // pointer mode inside onfocus; sync Blood's last_was_pointer before focusing.
        bloodPointerMode = false
        frame = ui.step(now, ev.key, 0, 0, 0)
        preQuit = !!frame.quit
        if (!preQuit && !frame.planesReused) needsPaint = true
      }
      lastStepNow = now
      if (!preQuit) frame = ui.step(now, type, mods, a, b)
      if (frame.quit) {
        const n = ++serial
        if (preview) {
          setText('status', 'Closed')
          setText('counter', `${n} \u00b7 closed`)
        }
        teardown()
        return null
      }
      if (!frame.planesReused) needsPaint = true
      lastFrame = frame
      frame.pointerFocus = lastInputWasPointer
      if (deferCommit) {
        lastInterleaved = prevInterleaved
        return frame
      }
      // Paint synchronously on first mount (fatal startup error path), resize (canvas bitmap was
      // just cleared; ResizeObserver runs after rAF), inside the rAF tick, or without rAF. Other
      // events keep DOM/focus sync synchronous and coalesce canvas paints to one rAF.
      const syncPaint = paintNow || serial === 0 || type === ev.resize
        || typeof requestAnimationFrame !== 'function'
      if (syncPaint && paintDirty(frame)) paint(frame)
      else lastInterleaved = prevInterleaved
      sync(frame, type === ev.down)
    } catch (err) {
      failRuntime(err, serial === 0)
      return null
    }
    if (tornDown || ui.dead) return null
    if (sendSeq !== mySeq) return lastFrame
    const n = ++serial
    if (preview) {
      const state = frame.wakeup.kind === 'now' ? 'moving' : frame.wakeup.kind === 'at' ? 'waiting' : 'at rest'
      setText('counter', `${n} \u00b7 ${state}`)
      setText('stats', `${frame.count} shapes \u00b7 ${frame.runs.length} labels \u00b7 ${frame.controls.length} HTML controls`)
    }
    scheduleFrame(frame)
    return frame
  }

  function repaintIfInterleaved() {
    if (!lastInterleaved || !lastFrame || tornDown || ui.dead || !(width > 0 && height > 0)) return
    try {
      paint(lastFrame)
    } catch (err) {
      failRuntime(err)
    }
  }

  // Reuses the same timestamp for the preceding `EV.move` and `EV.scroll` so `route_event_tick`
  // never injects a `Tick` between them; an unconsumed scroll leaves `FrameBuffers` untouched.
  function dispatchScroll(movePt, sx, sy) {
    const now = movePt ? performance.now() : lastStepNow
    if (movePt && !send(ev.move, 0, movePt[0], movePt[1], now, true)) return false
    if (tornDown || ui.dead) return false
    const before = !captureScroll && lastFrame ? frameDigest(lastFrame) : null
    const scrollSeq = sendSeq + 1
    const after = send(ev.scroll, 0, sx, sy, now)
    if (!after) return false
    if (captureScroll) return true
    // A reentrant send() inside sync() returns the nested frame, not the scroll step's own frame.
    if (sendSeq === scrollSeq && after.unchanged) return false
    return before !== null && frameDigest(after) !== before
  }

  function resize() {
    if (tornDown || ui.dead) return
    if (paused) { resizeWhilePaused = true; return }
    const nextW = posFinite(surface.clientWidth)
    const nextH = fixedHeight || posFinite(surface.clientHeight)
    const rawDpr = typeof devicePixelRatio === 'number' ? posFinite(devicePixelRatio) : 0
    const nextS = Math.min(rawDpr || 1, 3)
    if (!nextW || !nextH || (nextW === width && nextH === height && nextS === scale)) return
    width = nextW
    height = nextH
    scale = nextS
    for (const canvas of ownCanvases()) {
      canvas.width = Math.round(width * scale)
      canvas.height = Math.round(height * scale)
    }
    // Resizing a canvas clears its backing store even on DPR-only changes with unchanged logical size.
    needsPaint = true
    send(ev.resize, 0, Math.round(width * 16), Math.round(height * 16))
  }

  function readPoint(e) {
    const box = surface.getBoundingClientRect()
    const bw = posFinite(box?.width)
    const bh = posFinite(box?.height)
    if (!bw || !bh) return null
    const x = Math.round(16 * (e.clientX - box.left) * width / bw)
    const y = Math.round(16 * (e.clientY - box.top) * height / bh)
    return Number.isFinite(x) && Number.isFinite(y) ? [x, y] : null
  }

  function point(type, e, now) {
    const pt = readPoint(e)
    if (!pt) return false
    send(type, 0, pt[0], pt[1], now)
    return true
  }

  try {
    const hasTabIndex = (typeof surface.getAttribute === 'function'
      ? surface.getAttribute('tabindex')
      : surface.attrs?.tabindex) != null
    const addAttrOnce = (node, name, val) => {
      const had = (typeof node.getAttribute === 'function' ? node.getAttribute(name) : node.attrs?.[name]) != null
      if (!had && typeof node.setAttribute === 'function') {
        node.setAttribute(name, val)
        cleanups.push(() => node.removeAttribute?.(name))
      }
    }
    if (!hasTabIndex && typeof surface.setAttribute === 'function') {
      surface.setAttribute('tabindex', '-1')
      cleanups.push(() => surface.removeAttribute?.('tabindex'))
    }
    if (captureScroll && surface.style) {
      const hadTouchAction = Object.prototype.hasOwnProperty.call(surface.style, 'touchAction')
      const prevTouchAction = surface.style.touchAction
      surface.style.touchAction = 'pinch-zoom'
      cleanups.push(() => {
        if (hadTouchAction || prevTouchAction !== undefined) surface.style.touchAction = prevTouchAction
        else delete surface.style.touchAction
      })
    }
    addAttrOnce(back, 'aria-hidden', 'true')
    addAttrOnce(labelsEl, 'aria-hidden', 'true')
    for (const c of [access, accessOverlay]) {
      addAttrOnce(c, 'translate', 'no')
      if (c.classList && !c.classList.contains('notranslate')) {
        c.classList.add('notranslate')
        cleanups.push(() => c.classList.remove('notranslate'))
      }
    }
    const resolveFocusMode = (node, input, fromTab, ambiguous = false) => {
      const postBlur = blurredSinceInput
      blurredSinceInput = false
      if (lastInputWasPointer
          && (fromTab || (postBlur && !input && !ambiguous && isFocusVisible(node)))) {
        lastInputWasPointer = false
        syncKeyModeOnFocus = bloodPointerMode
      }
      return { pointerMode: lastInputWasPointer, postBlur }
    }
    sync = semantics(access, accessOverlay, send, (id, op, anchor, caret, text, basis) => {
      if (tornDown || ui.dead || paused) return false
      const prevInterleaved = lastInterleaved
      lastFrame = null
      lastInterleaved = false
      try {
        const ok = ui.edit(performance.now(), id, op, anchor, caret, text, basis)
        lastInterleaved = prevInterleaved
        send()
        return ok
      } catch (err) {
        failRuntime(err)
        return false
      }
    }, () => lastInputWasPointer, resolveFocusMode)
    if (preview) {
      setText('status', `Blood / Wasm / ${kind}`)
      setText('renderer', kind === 'WebGPU' ? 'WebGPU uses the shared WGSL shader' : 'Canvas 2D draws the shapes here')
    }
    touch = createTouchScroller({
      isActive: () => !tornDown && !paused && !ui.dead,
      isCaptured: () => !!lastFrame?.pointerCapture,
      isReducedMotion: () => typeof matchMedia === 'function' && !!matchMedia('(prefers-reduced-motion: reduce)').matches,
      isEditable: isEditableTarget,
      onMove: (x, y) => { send(ev.move, 0, x, y) },
      onUp: (x, y) => { send(ev.up, 0, x, y) },
      onCancel: () => { send(ev.cancel) },
      onScroll: (mods, sx, sy, now) => !!send(ev.scroll, mods, sx, sy, now),
      onLeave: () => { send(ev.move, 0, -16, -16) },
    })
    cleanups.push(() => touch.reset())
    const onPointerUp = e => {
      if (pointer === null || pointer !== e.pointerId) return
      releasePointer()
      if (touch.end(e, readPoint(e))) return
      if (!point(ev.up, e)) send(ev.cancel)
    }
    const onPointerCancel = e => {
      if (pointer === null || e.pointerId !== pointer) return
      releasePointer()
      if (touch.isTracking(e.pointerId)) { touch.cancel(); return }
      send(ev.cancel)
    }
    // Clear post-blur and pending-Tab state on any pointerdown (including outside #surface)
    // without forwarding external clicks to Blood.
    listen(window, 'pointerdown', () => {
      if (tornDown) return
      blurredSinceInput = false
      sync?.noteTab(false)
    }, { capture: true })
    const inSurface = node => nodeContains(surface, node) || nodeContains(access, node) || nodeContains(accessOverlay, node)
    const ownedByOther = node => {
      const owner = nearestSurface(surfaces, node)
      return owner !== null && owner !== surface
    }
    const ownsNode = node => {
      if (!node) return false
      const owner = nearestSurface(surfaces, node)
      return owner === surface || (owner === null && inSurface(node))
    }
    listen(surface, 'pointerdown', e => {
      if (tornDown || paused || ownedByOther(e.target)) return
      lastInputWasPointer = true
      blurredSinceInput = false
      sync?.noteTab(false)
      access.classList.add('pointer-focus')
      accessOverlay.classList.add('pointer-focus')
      // Share one timestamp between momentum CANCELLED and EV_DOWN so Scene's
      // stop-tap latch (is_fling_cancel_down) matches time_ns exactly.
      const now = performance.now()
      const isPrimaryLeft = pointer === null && e.button === 0 && e.isPrimary
      const stopPhase = isPrimaryLeft ? WHEEL_PHASE.cancelled : WHEEL_PHASE.ended
      touch.stopFling(stopPhase, now)
      if (tornDown || ui.dead) return
      if (e.pointerType === 'touch' && (!e.isPrimary || (pointer !== null && e.pointerId !== pointer))) {
        if (touch.isTracking()) { releasePointer(); touch.cancel() }
        return
      }
      if (!isPrimaryLeft) return
      if (isInputElement(e.target)) {
        if (point(ev.down, e, now)) send(ev.cancel)
        return
      }
      if (e.pointerType === 'touch' && isEditableTarget(e.target)) return
      e.preventDefault()
      const pt = readPoint(e)
      if (!pt) return
      let captured = false
      if (typeof surface.setPointerCapture === 'function') {
        try {
          surface.setPointerCapture(e.pointerId)
          captured = true
        } catch {}
      }
      pointer = e.pointerId
      pointerCaptured = captured
      if (!captured) {
        const capture = { capture: true }
        window.addEventListener('pointerup', onPointerUp, capture)
        window.addEventListener('pointercancel', onPointerCancel, capture)
        detachWindowPointer = () => {
          window.removeEventListener('pointerup', onPointerUp, capture)
          window.removeEventListener('pointercancel', onPointerCancel, capture)
        }
      }
      const frame = send(ev.down, 0, pt[0], pt[1], now)
      if (frame && !tornDown && !ui.dead && pointer === e.pointerId) {
        touch.begin(e, pt, !!frame.pointerCapture)
      }
      if (frame && !tornDown && !access.contains(e.target) && !accessOverlay.contains(e.target)
          && (!frame.focus || (!access.contains(document.activeElement) && !accessOverlay.contains(document.activeElement)))
          && document.activeElement !== surface) {
        sync?.focusEl(surface, true)
      }
    })
    listen(surface, 'pointermove', e => {
      if (tornDown || paused || (pointer === null && ownedByOther(e.target))) return
      if (e.pointerType === 'touch') {
        if (pointer !== null && e.pointerId === pointer) touch.move(e, readPoint(e))
        return
      }
      if (isInputElement(e.target)) return
      if (e.isPrimary && (pointer === null || e.pointerId === pointer)) {
        // Phased momentum still hit-tests Scene's pointer_x/pointer_y; end any
        // active touch fling before a mouse/pen move overwrites that anchor.
        touch.stopFling(WHEEL_PHASE.ended)
        if (tornDown || ui.dead) return
        point(ev.move, e)
      }
    })
    listen(surface, 'pointerup', onPointerUp)
    // Touch hover clearing is owned by touch.js so synthetic post-up pointerleave
    // cannot overwrite Scene's pointer_x/pointer_y to (-1, -1) during a fling.
    listen(surface, 'pointerleave', e => {
      if (tornDown || paused || pointer !== null || e?.pointerType === 'touch') return
      touch.stopFling(WHEEL_PHASE.ended)
      if (!tornDown && !ui.dead) send(ev.move, 0, -16, -16)
    })
    listen(surface, 'lostpointercapture', onPointerCancel)
    listen(surface, 'pointercancel', onPointerCancel)
    if (wheel !== 'none') {
      listen(surface, 'wheel', e => {
        if (tornDown || ui.dead || paused || ownedByOther(e.target)) return
        if (wheel === 'focused' && !ownsNode(document.activeElement)) return
        touch.stopFling(WHEEL_PHASE.ended)
        if (tornDown || ui.dead) return
        if (e.defaultPrevented || e.ctrlKey || e.metaKey) return
        if (!Number.isFinite(e.deltaX) || !Number.isFinite(e.deltaY)) return
        const mult = e.deltaMode === 1 ? 24 : e.deltaMode === 2 ? (height || 600) : 1
        // EV_SCROLL uses content-motion sign (+a content right, +b content down); DOM wheel is viewport-offset.
        const dx = -e.deltaX * mult
        const dy = -e.deltaY * mult
        if (!Number.isFinite(dx) || !Number.isFinite(dy)) return
        const sx = clampI32(dx * 16)
        const sy = clampI32(dy * 16)
        if ((dx === 0 && dy === 0) || (sx === 0 && sy === 0)) return
        if (dispatchScroll(readPoint(e), sx, sy)) e.preventDefault()
      }, { passive: false })
    }
    const isRootTarget = node => !node || node === window || node === document
      || (document.body != null && node === document.body)
      || (document.documentElement != null && node === document.documentElement)
    listen(window, 'keydown', e => {
      if (tornDown || ui.dead || paused) return
      const noMod = !e.metaKey && !e.ctrlKey && !e.altKey
      const isTab = noMod && !e.isComposing && !e.defaultPrevented && e.key === 'Tab'
        && e.keyCode !== 229 && !isNodeComposing(e.target)
      sync?.noteTab(isTab ? e : false)
      const active = document.activeElement
      const targetOwner = nearestSurface(surfaces, e.target)
      const activeOwner = active === e.target ? targetOwner : nearestSurface(surfaces, active)
      const targetIn = targetOwner === surface || (targetOwner === null && inSurface(e.target))
      const activeIn = active === e.target
        ? targetIn
        : (activeOwner === surface || (activeOwner === null && inSurface(active)))
      const otherOwns = (targetOwner !== null && targetOwner !== surface)
        || (activeOwner !== null && activeOwner !== surface)
      const allowRoot = preview && captureScroll && !otherOwns
      const ownsKeys = !otherOwns
        && (targetIn || (allowRoot && isRootTarget(e.target)))
        && (!active || activeIn || (allowRoot && isRootTarget(active)))
        && (targetIn || !isInteractiveOutside(e.target))
        && (!active || activeIn || !isInteractiveOutside(active))
      // Only the single-preview start() host keeps document-level modality sync (yielding to
      // any mounted surface that owns target or focus); mount() embeds require ownsKeys.
      if (!ownsKeys && !(preview && !otherOwns)) return
      let needKeyModeSync = false
      const textTarget = isTextTarget(e.target)
      const reserved = !textTarget && reservedKeys.has(e.key)
      if (noMod && !e.isComposing && !e.defaultPrevented && !reserved && (e.key === 'Tab' || (!textTarget && isNavKey(e.key)))) {
        needKeyModeSync = lastInputWasPointer || bloodPointerMode
        lastInputWasPointer = false
        blurredSinceInput = false
        access.classList.remove('pointer-focus')
        accessOverlay.classList.remove('pointer-focus')
      }
      const syncKeyMode = () => {
        if (needKeyModeSync && !tornDown && !ui.dead) {
          needKeyModeSync = false
          send(ev.key, 0, 0)
        }
      }
      if (e.defaultPrevented || !noMod || e.isComposing) return
      if (textTarget) { syncKeyMode(); return }
      if (reserved) return
      if (!ownsKeys) { syncKeyMode(); return }
      if (e.key === 'PageDown' || e.key === 'PageUp') {
        syncKeyMode()
        if (e.shiftKey) return
        // PageDown scrolls the viewport down -> negative EV_SCROLL content-motion delta.
        const delta = (e.key === 'PageDown' ? -1 : 1) * Math.round((height || 600) * 0.85)
        const sy = clampI32(delta * 16)
        if (sy === 0) return
        if (dispatchScroll([Math.round(width * 8), Math.round(height * 8)], 0, sy)) {
          e.preventDefault()
        }
        return
      }
      if (nodeContains(access, e.target) || nodeContains(accessOverlay, e.target)) { syncKeyMode(); return }
      if (e.key === 'Escape') {
        e.preventDefault()
        if (!e.repeat) send(ev.key, e.shiftKey ? 2 : 0, 27)
        else syncKeyMode()
      } else if (typeof e.key === 'string' && e.key.length === 1) {
        e.preventDefault()
        if (!e.repeat) send(ev.key, e.shiftKey ? 2 : 0, e.key.codePointAt(0))
        else syncKeyMode()
      } else {
        syncKeyMode()
      }
    })
    listen(window, 'blur', () => {
      if (tornDown) return
      sync?.noteTab(false)
      if (paused) {
        releasePointer()
        blurredSinceInput = true
        cancelOnResume = true
        return
      }
      touch.blur()
      releasePointer()
      send(ev.cancel)
      blurredSinceInput = true
    })
    observer = new ResizeObserver(resize)
    observer.observe(surface)
    listen(window, 'resize', resize)
    bindVisualViewport(surface, {
      listen, cleanups, isActive: () => !tornDown && !paused && !ui.dead,
      inSurface: ownsNode, isEditable: isEditableTarget, onResize: resize,
    })
    // Canvas 2D context restoration clears the backing bitmap without firing resize.
    const onContextRestored = () => {
      if (tornDown || ui.dead) return
      needsPaint = true
      if (paused || !lastFrame || !(width > 0 && height > 0)) return
      try { paint(lastFrame) } catch (err) { failRuntime(err) }
    }
    for (const canvas of ownCanvases()) {
      listen(canvas, 'contextrestored', onContextRestored)
    }
    listen(window, 'pagehide', e => {
      if (e.persisted) return
      teardown()
    })
    if (preview) {
      listen(el('back-toggle'), 'change', e => {
        showShapes = !!e.target.checked
        applyShapesVis()
        repaintIfInterleaved()
      })
      listen(el('labels-toggle'), 'change', e => {
        showLabels = !!e.target.checked
        applyLabelsVis()
        repaintIfInterleaved()
      })
      showShapes = el('back-toggle')?.checked !== false
      showLabels = el('labels-toggle')?.checked !== false
      listen(el('inspect'), 'change', e => {
        access.classList.toggle('inspect', e.target.checked)
        accessOverlay.classList.toggle('inspect', e.target.checked)
      })
      teardown.announce = announcer.announce
      if (!showShapes) applyShapesVis()
      if (!showLabels) applyLabelsVis()
    }
    resize()
    if (!preview && hasStartupErr) {
      teardown()
      throw startupErr
    }
    mounted = true
    return { pause, resume, teardown, kind }
  } catch (err) {
    teardown()
    throw err
  }
}

function fail(err) {
  setText('status', 'Preview unavailable')
  const errEl = el('error')
  if (errEl) {
    errEl.hidden = false
    errEl.textContent = err?.message ?? String(err)
  }
}

if (typeof document !== 'undefined' && document.getElementById('surface')) {
  start().catch(fail)
}
