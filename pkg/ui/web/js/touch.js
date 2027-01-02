// Single-finger touch scroll, momentum fling, and sticky-hover clearing for
// `pkg/ui/web/js/host.js`. Fling constants and wheel-phase lifecycle mirror
// `pkg/ui/ios/BloodViewController.m`.
import { WHEEL_PHASE, WHEEL_PHASE_SHIFT, WHEEL_MOMENTUM_SHIFT, WHEEL_PRECISE } from './abi.js'

const SLOP_PX = 8
const DECEL_PER_MS = 0.998
const LAMBDA = -1000 * Math.log(DECEL_PER_MS)
const MIN_DT_MS = 1
const STALE_DT_MS = 100
const MAX_STEP_DT_MS = 100
const VELOCITY_TAU_MS = 25
const MIN_FLING_VEL = 50
const STOP_VEL = 10
const MAX_VEL = 8000
const MAX_I32 = 0x7fffffff
const MIN_I32 = -0x80000000

const isTouch = e => e?.pointerType === 'touch'
const validPt = pt => Array.isArray(pt) && Number.isFinite(pt[0]) && Number.isFinite(pt[1])
const nowMs = () => (typeof performance !== 'undefined' && typeof performance.now === 'function' ? performance.now() : 0)
const readTime = ts => (ts === undefined ? nowMs() : (Number.isFinite(ts) ? ts : NaN))
const scrollMods = (phase, momentum) =>
  WHEEL_PRECISE | (phase << WHEEL_PHASE_SHIFT) | (momentum << WHEEL_MOMENTUM_SHIFT)

function takeI32(acc) {
  if (!Number.isFinite(acc)) return [0, 0]
  if (acc >= MAX_I32) return [MAX_I32, 0]
  if (acc <= MIN_I32) return [MIN_I32, 0]
  const whole = Math.trunc(acc) || 0
  return [whole, acc - whole]
}

// Coordinates `pt` are `[x, y]` in 1/16 logical pt (matching `host.js` `readPoint`).
// Emitted `onScroll(mods, sx, sy, now)` deltas are 1/16 logical pt in content-motion
// sign (`+sx` content right, `+sy` content down, matching `EV_SCROLL`).
export function createTouchScroller({
  isActive, isCaptured, isReducedMotion, isEditable,
  onMove, onUp, onCancel, onScroll, onLeave,
}) {
  let activeId = null
  let mode = 'idle' // 'idle' | 'pending' | 'drag' | 'scroll'
  let scrollStarted = false
  let originX = 0, originY = 0
  let prevX = 0, prevY = 0
  let sampleX = 0, sampleY = 0
  let lastSampleMs = NaN, lastMoveMs = NaN
  let hasVel = false, vx = 0, vy = 0
  let remX = 0, remY = 0
  let flingActive = false, flingStarted = false
  let flingRaf = 0, flingGen = 0, flingLastMs = NaN
  let flingVx = 0, flingVy = 0

  function clearGesture() {
    activeId = null
    mode = 'idle'
    scrollStarted = false
    hasVel = false
    vx = 0; vy = 0
    lastSampleMs = NaN; lastMoveMs = NaN
  }

  function clearFling() {
    flingGen++
    if (flingRaf) {
      const id = flingRaf
      flingRaf = 0
      if (typeof cancelAnimationFrame === 'function') cancelAnimationFrame(id)
    }
    flingActive = false
    flingStarted = false
    flingVx = 0; flingVy = 0
    flingLastMs = NaN
    remX = 0; remY = 0
  }

  function emitScroll(mods, sx, sy, now) {
    if (!isActive()) return false
    return onScroll(mods, sx, sy, now) !== false && isActive()
  }

  // Stops any scheduled fling. Sends a terminal zero-delta momentum event only
  // when momentum BEGAN was already delivered (matching BloodViewController.m).
  function stopFling(momentumPhase = WHEEL_PHASE.none, now) {
    const notify = flingActive && flingStarted && momentumPhase !== WHEEL_PHASE.none
    clearFling()
    if (!notify) return true
    return emitScroll(scrollMods(WHEEL_PHASE.none, momentumPhase), 0, 0, now)
  }

  function reset() {
    clearFling()
    clearGesture()
  }

  // Terminates an active direct scroll or started fling before host window blur
  // sends EV_BLUR (no extra onCancel/onLeave).
  function blur() {
    const endDirect = mode === 'scroll' && scrollStarted
    clearGesture()
    if (endDirect) {
      clearFling()
      emitScroll(scrollMods(WHEEL_PHASE.cancelled, WHEEL_PHASE.none), 0, 0)
    } else {
      stopFling(WHEEL_PHASE.ended)
    }
  }

  function recordVelocity(x, y, t) {
    if (!Number.isFinite(t) || !Number.isFinite(lastSampleMs) || t < lastSampleMs) {
      hasVel = false; vx = 0; vy = 0
      if (Number.isFinite(t)) { sampleX = x; sampleY = y; lastSampleMs = t }
      return
    }
    const dtMs = t - lastSampleMs
    if (dtMs > STALE_DT_MS) {
      hasVel = false; vx = 0; vy = 0
      sampleX = x; sampleY = y; lastSampleMs = t
      return
    }
    if (dtMs < MIN_DT_MS) return
    const dx = x - sampleX, dy = y - sampleY
    if (dx === 0 && dy === 0) {
      if (!Number.isFinite(lastMoveMs) || t - lastMoveMs > STALE_DT_MS) {
        hasVel = false; vx = 0; vy = 0
      }
      return
    }
    let ivx = (dx * 1000) / dtMs
    let ivy = (dy * 1000) / dtMs
    if (!Number.isFinite(ivx) || !Number.isFinite(ivy)) {
      hasVel = false; vx = 0; vy = 0
      sampleX = x; sampleY = y; lastSampleMs = t
      return
    }
    const speed = Math.hypot(ivx, ivy)
    if (speed > MAX_VEL) {
      const s = MAX_VEL / speed
      ivx *= s; ivy *= s
    }
    if (hasVel) {
      const alpha = 1 - Math.exp(-dtMs / VELOCITY_TAU_MS)
      vx += (ivx - vx) * alpha
      vy += (ivy - vy) * alpha
    } else {
      vx = ivx; vy = ivy; hasVel = true
    }
    sampleX = x; sampleY = y; lastSampleMs = t; lastMoveMs = t
  }

  function takeDelta(dxPt, dyPt) {
    const [sx, rx] = takeI32(remX + dxPt * 16)
    const [sy, ry] = takeI32(remY + dyPt * 16)
    remX = rx; remY = ry
    return [sx, sy]
  }

  function scheduleFling() {
    const gen = ++flingGen
    flingRaf = requestAnimationFrame(ts => {
      if (gen !== flingGen) return
      flingRaf = 0
      if (!isActive()) { clearFling(); return }
      const cur = Number.isFinite(ts) ? ts : nowMs()
      if (!Number.isFinite(cur) || !Number.isFinite(flingLastMs)) {
        if (stopFling(WHEEL_PHASE.ended) && isActive()) onLeave()
        return
      }
      const rawDt = cur - flingLastMs
      flingLastMs = cur
      if (!Number.isFinite(rawDt) || rawDt <= 0) {
        scheduleFling()
        return
      }
      const dtMs = Math.min(rawDt, MAX_STEP_DT_MS)
      const factor = Math.pow(DECEL_PER_MS, dtMs)
      const vx1 = flingVx * factor
      const vy1 = flingVy * factor
      const dx = (flingVx - vx1) / LAMBDA
      const dy = (flingVy - vy1) / LAMBDA
      if (!Number.isFinite(vx1) || !Number.isFinite(vy1) || !Number.isFinite(dx) || !Number.isFinite(dy)) {
        if (stopFling(WHEEL_PHASE.ended) && isActive()) onLeave()
        return
      }
      const [sx, sy] = takeDelta(dx, dy)
      if (Math.hypot(vx1, vy1) < STOP_VEL) {
        let started = flingStarted
        clearFling()
        const endGen = flingGen
        if (sx !== 0 || sy !== 0) {
          const mp = started ? WHEEL_PHASE.changed : WHEEL_PHASE.began
          started = true
          if (!emitScroll(scrollMods(WHEEL_PHASE.none, mp), sx, sy) || flingGen !== endGen) return
        }
        if (started) {
          if (!emitScroll(scrollMods(WHEEL_PHASE.none, WHEEL_PHASE.ended), 0, 0) || flingGen !== endGen) return
        }
        if (isActive()) onLeave()
        return
      }
      flingVx = vx1; flingVy = vy1
      if (sx !== 0 || sy !== 0) {
        const mp = flingStarted ? WHEEL_PHASE.changed : WHEEL_PHASE.began
        flingStarted = true
        if (!emitScroll(scrollMods(WHEEL_PHASE.none, mp), sx, sy) || gen !== flingGen) {
          if (gen === flingGen) clearFling()
          return
        }
      }
      scheduleFling()
    })
  }

  function cancel() {
    const hadActive = activeId !== null
    const wasScroll = mode === 'scroll'
    const wasStarted = scrollStarted
    clearGesture()
    if (!stopFling(WHEEL_PHASE.ended) || !hadActive || !isActive()) return
    if (wasScroll) {
      if (wasStarted && !emitScroll(scrollMods(WHEEL_PHASE.cancelled, WHEEL_PHASE.none), 0, 0)) return
      if (isActive()) onLeave()
    } else {
      onCancel()
    }
  }

  function begin(e, pt, captured = false) {
    if (!isTouch(e)) return false
    if (!e.isPrimary || (activeId !== null && e.pointerId !== activeId)) {
      cancel()
      return false
    }
    if (!stopFling(WHEEL_PHASE.cancelled)) return false
    if (isEditable(e.target) || !validPt(pt) || !isActive()) return false
    const x = pt[0] / 16, y = pt[1] / 16
    const t = readTime(e.timeStamp)
    activeId = e.pointerId
    mode = (captured || isCaptured()) ? 'drag' : 'pending'
    scrollStarted = false
    originX = prevX = sampleX = x
    originY = prevY = sampleY = y
    lastSampleMs = lastMoveMs = t
    hasVel = false; vx = 0; vy = 0
    remX = 0; remY = 0
    return true
  }

  function move(e, pt) {
    if (!isTouch(e) || activeId === null || e.pointerId !== activeId) return false
    if (!isActive()) { reset(); return true }
    if (!validPt(pt)) { hasVel = false; vx = 0; vy = 0; return true }
    const x = pt[0] / 16, y = pt[1] / 16
    if (mode === 'pending' && isCaptured()) mode = 'drag'
    if (mode === 'drag') {
      if (x !== prevX || y !== prevY) {
        prevX = x; prevY = y
        onMove(pt[0], pt[1])
        if (!isActive()) reset()
      }
      return true
    }
    recordVelocity(x, y, readTime(e.timeStamp))
    if (mode === 'pending') {
      if (Math.hypot(x - originX, y - originY) <= SLOP_PX) return true
      mode = 'scroll'
      scrollStarted = false
      // Cancel the active press (EV_BLUR -> Input.Cancel) without clearing focus
      // or overwriting Scene's pointer_x/pointer_y so EV_SCROLL hits the origin.
      onCancel()
      if (!isActive() || activeId === null) { reset(); return true }
    }
    const [sx, sy] = takeDelta(x - prevX, y - prevY)
    prevX = x; prevY = y
    if (!scrollStarted || sx !== 0 || sy !== 0) {
      const phase = scrollStarted ? WHEEL_PHASE.changed : WHEEL_PHASE.began
      scrollStarted = true
      if (!emitScroll(scrollMods(phase, WHEEL_PHASE.none), sx, sy)) reset()
    }
    return true
  }

  function end(e, pt) {
    if (activeId === null || e?.pointerId !== activeId) return false
    if (validPt(pt)) move(e, pt)
    if (activeId === null) return true
    const wasScroll = mode === 'scroll'
    const wasStarted = scrollStarted
    const endHasVel = hasVel, endVx = vx, endVy = vy, endMoveMs = lastMoveMs
    const endT = readTime(e.timeStamp)
    clearGesture()
    remX = 0; remY = 0
    if (!isActive()) { clearFling(); return true }
    if (!wasScroll) {
      if (validPt(pt)) {
        onUp(pt[0], pt[1])
        if (isActive()) onLeave()
      } else {
        onCancel()
      }
      return true
    }
    if (wasStarted && !emitScroll(scrollMods(WHEEL_PHASE.ended, WHEEL_PHASE.none), 0, 0)) {
      clearFling()
      return true
    }
    const fresh = endHasVel && Number.isFinite(endT) && Number.isFinite(endMoveMs)
      && endT >= endMoveMs && (endT - endMoveMs) <= STALE_DT_MS
    const speed = Math.hypot(endVx, endVy)
    if (fresh && Number.isFinite(speed) && speed >= MIN_FLING_VEL
        && !isReducedMotion() && typeof requestAnimationFrame === 'function') {
      flingActive = true
      flingStarted = false
      flingVx = endVx; flingVy = endVy
      flingLastMs = nowMs()
      scheduleFling()
    } else {
      onLeave()
    }
    return true
  }

  return {
    begin,
    move,
    end,
    cancel,
    blur,
    reset,
    stopFling,
    isTracking: id => activeId !== null && (id === undefined || activeId === id),
  }
}
