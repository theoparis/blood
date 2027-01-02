// Keeps a focused editable overlay control inside `#surface` visible on
// `visualViewport` resize or `focusin` when a soft keyboard has shrunk or
// shifted it, without hijacking full-height resizes, scrollbars, or pinch-zoom.
export function bindVisualViewport(surface, { listen, cleanups, isActive, inSurface, isEditable, onResize }) {
  const vv = typeof window !== 'undefined' && window.visualViewport
    && typeof window.visualViewport.addEventListener === 'function'
    ? window.visualViewport
    : null
  if (!vv) return

  let revealing = false
  let lastRevealEl = null
  let lastRevealKey = ''

  const isPinchZoomed = () => typeof vv.scale === 'number' && (!Number.isFinite(vv.scale) || vv.scale > 1)
  const offsetTop = () => (Number.isFinite(vv.offsetTop) ? vv.offsetTop : 0)
  // Prefer documentElement.clientHeight so a classic desktop horizontal
  // scrollbar (included in innerHeight, excluded from visualViewport.height)
  // is not mistaken for a soft keyboard.
  const layoutHeight = () => {
    const ch = typeof document !== 'undefined' ? document.documentElement?.clientHeight : 0
    if (Number.isFinite(ch) && ch > 0) return ch
    return typeof window !== 'undefined' ? window.innerHeight : 0
  }
  const isShrunkOrShifted = () => {
    const layoutH = layoutHeight()
    const vvH = vv.height
    if (!Number.isFinite(layoutH) || layoutH <= 0 || !Number.isFinite(vvH) || vvH <= 0) return false
    // Allow 1px for fractional-DPR rounding between integer clientHeight and float vv.height.
    return (layoutH - vvH) > 1 || offsetTop() > 1
  }

  const revealFocusedInput = () => {
    if (!isActive() || revealing) return
    if (!isShrunkOrShifted()) {
      lastRevealEl = null
      lastRevealKey = ''
      return
    }
    if (isPinchZoomed()) return
    const active = typeof document !== 'undefined' ? document.activeElement : null
    if (!isEditable(active) || active.disabled || active.readOnly
        || active.dataset?.offscreen === '1' || !inSurface(active)) {
      lastRevealEl = null
      lastRevealKey = ''
      return
    }
    if (typeof active.getBoundingClientRect !== 'function' || typeof active.scrollIntoView !== 'function') return
    const rect = active.getBoundingClientRect()
    if (!rect || !Number.isFinite(rect.top) || !Number.isFinite(rect.bottom) || rect.bottom <= rect.top) return
    const vvTop = offsetTop()
    const vvBottom = vvTop + vv.height
    const occluded = (rect.bottom > vvBottom || rect.top < vvTop)
      && !(rect.top <= vvTop && rect.bottom >= vvBottom)
    if (!occluded) {
      lastRevealEl = null
      lastRevealKey = ''
      return
    }
    const key = `${Math.round(vvTop)}:${Math.round(vvBottom)}:${Math.round(rect.top)}:${Math.round(rect.bottom)}`
    if (lastRevealEl === active && lastRevealKey === key) return
    lastRevealEl = active
    lastRevealKey = key
    revealing = true
    try {
      active.scrollIntoView({ block: 'nearest', inline: 'nearest' })
    } finally {
      revealing = false
    }
  }

  cleanups.push(() => {
    lastRevealEl = null
    lastRevealKey = ''
  })

  listen(vv, 'resize', () => {
    if (!isActive()) return
    onResize()
    revealFocusedInput()
  })

  listen(surface, 'focusin', () => {
    if (!isActive()) return
    // Keep the dedupe key when the same input is refocused at the same geometry
    // (e.g. insertPreservingFocus without moveBefore); reset only on a new target.
    const active = typeof document !== 'undefined' ? document.activeElement : null
    if (active !== lastRevealEl) {
      lastRevealEl = null
      lastRevealKey = ''
    }
    revealFocusedInput()
  })
}
