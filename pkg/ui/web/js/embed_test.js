// Regression tests for shared-module `openWindow`, refcounted `ensureLiveRegions`,
// `start()` embedding options (`wasm`, `open`, `wheel`), and `renderer()` options (`backend`, `wgslUrl`, `device`).
// Run directly with `bun pkg/ui/web/js/embed_test.js` (also imported by `replay.js`).
import assert from 'node:assert/strict'
import vm from 'node:vm'
import { A11Y, A11Y_ACT, EV, FLAG_ANIMATING, FLAG_HAS_DEADLINE, HEADER, ROLE, STRIDE } from './abi.js'
import { isWasmSource, openWindow } from './window.js'
import { ensureHostStyle, ensureLiveRegions, mount, start } from './host.js'
import { isUrlObject, normalizeRendererOptions, renderer } from './render.js'
import { emitEvent, makeFakeWasm, makeMockDom } from './test_fixtures.js'

const EMPTY_WASM = new Uint8Array([0x00, 0x61, 0x73, 0x6d, 0x01, 0x00, 0x00, 0x00])
const IMPORT_WASM = new Uint8Array([
  0x00, 0x61, 0x73, 0x6d, 0x01, 0x00, 0x00, 0x00,
  0x01, 0x04, 0x01, 0x60, 0x00, 0x00,
  0x02, 0x09, 0x01, 0x03, 0x65, 0x6e, 0x76, 0x01, 0x66, 0x00, 0x00,
])
const foreignModule = bytes => vm.runInNewContext(`new WebAssembly.Module(new Uint8Array([${bytes.join(',')}]))`)
const foreignBuffer = () => vm.runInNewContext('new ArrayBuffer(8)')
const foreignView = () => vm.runInNewContext('new Uint8Array(8)')

function makeDoc(opts) {
  const { doc, root, makeEl } = makeMockDom(opts)
  const head = makeEl('head')
  const body = makeEl('body')
  root.appendChild(head)
  root.appendChild(body)
  doc.head = head
  doc.body = body
  doc.documentElement = root
  doc.activeElement = body
  return { doc, body, makeEl }
}

function makeDemoWasm(overrides = {}) {
  const opens = []
  const closes = []
  const fake = makeFakeWasm({
    open_surface(w, h, r) { opens.push(['default', w, h, r]); return 1n },
    open_demo(id, w, h, r) { opens.push(['demo', id, w, h, r]); return 7n },
    close_surface(h) { closes.push(h); return 1 },
    ...overrides,
  })
  return { fake, opens, closes }
}

// 1. openWindow & isWasmSource handle same- and foreign-realm Modules/BufferSources, check
//    imports before instantiate, enforce synchronous handles, and format opts.open traps.
{
  const mod = new WebAssembly.Module(EMPTY_WASM)
  const fMod = foreignModule(EMPTY_WASM)
  const fBadMod = foreignModule(IMPORT_WASM)
  const fAb = foreignBuffer()
  const fU8 = foreignView()
  assert.equal(fMod instanceof WebAssembly.Module, false)
  assert.equal(fAb instanceof ArrayBuffer, false)
  assert.equal(isWasmSource(mod), true)
  assert.equal(isWasmSource(fMod), true)
  assert.equal(isWasmSource(fAb), true)
  assert.equal(isWasmSource(fU8), true)
  assert.equal(isWasmSource({}), false)
  assert.equal(isWasmSource('surface.wasm'), false)

  const origInst = WebAssembly.instantiate
  let instCalls = 0
  const seen = []
  const { fake, opens, closes } = makeDemoWasm()
  let activeExports = fake.exports
  WebAssembly.instantiate = async src => {
    instCalls++
    seen.push(src)
    return { exports: activeExports }
  }
  try {
    await assert.rejects(() => openWindow(mod, 100, 50, false, { open: 42 }), TypeError)
    await assert.rejects(() => openWindow(new WebAssembly.Module(IMPORT_WASM), 100, 50, false), /Unexpected imports/)
    await assert.rejects(() => openWindow(fBadMod, 100, 50, false), /Unexpected imports/)
    assert.equal(instCalls, 0)

    const win = await openWindow(fMod, 240, 80, true, {
      open: (e, w, h, r) => e.open_demo(3, w, h, r),
    })
    assert.equal(instCalls, 1)
    assert.equal(seen[0], fMod)
    assert.deepEqual(opens, [['demo', 3, 240, 80, 1]])
    win.step(1)
    assert.equal(fake.calls.steps[0].handle, 7n)
    win.close()
    assert.deepEqual(closes, [7n])

    // 0n, non-safe-integer, and async (incl. rejecting) openers reject without unhandled rejections.
    await assert.rejects(() => openWindow(mod, 100, 50, false, { open: () => 0n }), /Failed to open window/)
    for (const bad of [async () => 1n, async () => { throw Error('late') }, () => 1.5, () => Infinity, () => Number.MAX_SAFE_INTEGER + 1]) {
      await assert.rejects(() => openWindow(mod, 100, 50, false, { open: bad }), TypeError)
    }
    await new Promise(r => setImmediate(r))

    // RuntimeError from opts.open runs through callExport and decodes __blood_last_trap_ptr.
    const trapFake = makeFakeWasm({
      __blood_last_trap_ptr() { return 64 },
      open_demo() {
        const dv = new DataView(trapFake.memory.buffer)
        const name = new TextEncoder().encode('open_demo')
        new Uint8Array(trapFake.memory.buffer, 128, name.length).set(name)
        dv.setUint32(64, 6, true)
        dv.setUint32(68, 19, true)
        dv.setUint32(72, 128, true)
        dv.setUint32(76, name.length, true)
        throw new WebAssembly.RuntimeError('unreachable')
      },
    })
    activeExports = trapFake.exports
    await assert.rejects(
      () => openWindow(mod, 100, 50, false, { open: e => e.open_demo() }),
      /Blood Wasm trap kind=6 expr=19 in open_demo/,
    )
  } finally {
    WebAssembly.instantiate = origInst
  }
}

// 2. ensureLiveRegions anchors in surface.ownerDocument.body (surviving wrapper removal),
//    keys by ownerDocument (not ambient global document), is refcounted/idempotent, spares
//    host-owned and host-replaced nodes, and rolls back on partial mount failure.
{
  const origDoc = globalThis.document
  const { doc, body, makeEl } = makeDoc()
  const w1 = makeEl('div'); const s1 = makeEl('div'); w1.appendChild(s1); body.appendChild(w1)
  const w2 = makeEl('div'); const s2 = makeEl('div'); w2.appendChild(s2); body.appendChild(w2)
  globalThis.document = doc
  try {
    const r1 = ensureLiveRegions(s1)
    const r2 = ensureLiveRegions(s2)
    assert.equal(r1.polite, r2.polite)
    assert.equal(r1.assertive, r2.assertive)
    assert.equal(r1.polite.parentNode, body)
    assert.equal(r1.assertive.parentNode, body)

    // Releasing r1 (twice) and removing s1's wrapper leaves shared regions connected for s2.
    r1.release()
    r1.release()
    w1.remove()
    assert.equal(r2.polite.isConnected, true)
    assert.equal(r2.assertive.isConnected, true)
    assert.equal(doc.getElementById('blood-ui-live-polite'), r2.polite)
    assert.equal(doc.getElementById('blood-ui-live-assertive'), r2.assertive)

    // A surface from another document mounts into its own ownerDocument, not ambient document.
    const frame = makeDoc()
    const fs = frame.makeEl('div'); frame.body.appendChild(fs)
    const rf = ensureLiveRegions(fs)
    assert.notEqual(rf.polite, r2.polite)
    assert.equal(rf.polite.parentNode, frame.body)
    assert.equal(frame.doc.getElementById('blood-ui-live-polite'), rf.polite)
    rf.release()
    assert.equal(frame.doc.getElementById('blood-ui-live-polite'), null)
    assert.equal(doc.getElementById('blood-ui-live-polite'), r2.polite)

    // Release tolerates unset global document.
    globalThis.document = undefined
    r2.release()
    assert.equal(doc.getElementById('blood-ui-live-polite'), null)
    assert.equal(doc.getElementById('blood-ui-live-assertive'), null)

    // Host-owned polite region stays after release; owned assertive region is removed.
    globalThis.document = doc
    const hostPolite = makeEl('div', 'blood-ui-live-polite')
    body.appendChild(hostPolite)
    const r3 = ensureLiveRegions(s2)
    assert.equal(r3.polite, hostPolite)
    r3.release()
    assert.equal(doc.getElementById('blood-ui-live-polite'), hostPolite)
    assert.equal(doc.getElementById('blood-ui-live-assertive'), null)
    hostPolite.remove()

    // Host replacing an owned node before a second mount clears ownership of the replacement.
    const r4 = ensureLiveRegions(s2)
    r4.polite.remove()
    const replacement = makeEl('div', 'blood-ui-live-polite')
    body.appendChild(replacement)
    const r5 = ensureLiveRegions(s2)
    r4.release(); r5.release()
    assert.equal(doc.getElementById('blood-ui-live-polite'), replacement)
    assert.equal(doc.getElementById('blood-ui-live-assertive'), null)
    replacement.remove()

    // Partial failure on second region removes the first created node and leaves no stale ref.
    const origCreate = doc.createElement
    let n = 0
    doc.createElement = tag => {
      if (++n === 2) throw Error('create failed')
      return origCreate(tag)
    }
    assert.throws(() => ensureLiveRegions(s2), /create failed/)
    doc.createElement = origCreate
    assert.equal(doc.getElementById('blood-ui-live-polite'), null)
    ensureLiveRegions(s2).release()
    assert.equal(doc.getElementById('blood-ui-live-polite'), null)
  } finally {
    globalThis.document = origDoc
  }
}

function mountSurface(dataset = {}, docOpts) {
  const { doc, body, makeEl } = makeDoc(docOpts)
  const surface = makeEl('div', 'surface')
  surface.getBoundingClientRect = () => ({ left: 0, top: 0, width: 200, height: 120 })
  Object.assign(surface.dataset, dataset)
  const access = makeEl('div', 'access')
  const btn = makeEl('button')
  access.appendChild(btn)
  surface.appendChild(makeEl('canvas', 'back'))
  surface.appendChild(makeEl('canvas', 'labels'))
  surface.appendChild(access)
  body.appendChild(surface)
  return { doc, body, makeEl, surface, btn }
}

function installHostEnv(setG, dataset = {}, { docOpts, instantiate } = {}) {
  const env = mountSurface(dataset, docOpts)
  const demo = makeDemoWasm()
  setG('document', env.doc)
  setG('window', env.makeEl('window'))
  setG('devicePixelRatio', 1)
  setG('matchMedia', () => ({ matches: false }))
  setG('requestAnimationFrame', () => 1)
  setG('cancelAnimationFrame', () => {})
  setG('ResizeObserver', class { observe() {} disconnect() {} })
  WebAssembly.instantiate = instantiate
    ? src => instantiate(src, demo)
    : async () => ({ exports: demo.fake.exports })
  return { ...env, ...demo }
}

// 3. start() validates options before mutating DOM, forwards wasm (incl. foreign-realm Module,
//    foreign-realm ArrayBuffer, and URL string) and open, and honors wheel modes & data-wheel.
{
  const mod = new WebAssembly.Module(EMPTY_WASM)
  const fMod = foreignModule(EMPTY_WASM)
  const fAb = foreignBuffer()
  const keys = ['document', 'window', 'navigator', 'fetch', 'matchMedia', 'requestAnimationFrame', 'cancelAnimationFrame', 'ResizeObserver', 'devicePixelRatio']
  const saved = Object.fromEntries(keys.map(k => [k, Object.getOwnPropertyDescriptor(globalThis, k)]))
  const origInst = WebAssembly.instantiate
  const setG = (k, v) => Object.defineProperty(globalThis, k, { value: v, configurable: true, writable: true })

  async function withHost(dataset, opts, fn) {
    const fetches = []
    const env = installHostEnv(setG, dataset, {
      instantiate: async (src, demo) => (
        src === mod || src === fMod
          ? { exports: demo.fake.exports }
          : { module: mod, instance: { exports: demo.fake.exports } }
      ),
    })
    setG('navigator', {})
    setG('fetch', async url => {
      fetches.push(String(url))
      return { ok: true, arrayBuffer: async () => EMPTY_WASM.buffer.slice(0) }
    })
    const stop = await start(opts)
    try {
      await fn({ ...env, fetches })
    } finally {
      stop()
    }
  }

  try {
    const { doc } = mountSurface()
    setG('document', doc)
    await assert.rejects(() => start({ wheel: 'bogus' }), RangeError)
    await assert.rejects(() => start({ open: 'nope' }), TypeError)
    await assert.rejects(() => start({ wasm: 123 }), TypeError)
    assert.equal(doc.getElementById('overlay'), null)
    assert.equal(doc.getElementById('blood-ui-live-polite'), null)

    // Foreign-realm Module skips fetch; opts.open receives exports; wheel: 'none' omits listener.
    await withHost({}, { wasm: fMod, open: (e, w, h, r) => e.open_demo(9, w, h, r), wheel: 'none' }, ({ surface, fetches, opens }) => {
      assert.deepEqual(fetches, [])
      assert.deepEqual(opens, [['demo', 9, 200, 120, 0]])
      assert.equal(surface.listeners.get('wheel')?.size ?? 0, 0)
    })

    // Foreign-realm ArrayBuffer skips fetch; URL object and string fetch their target; data-wheel works.
    await withHost({ wheel: 'none' }, { wasm: fAb }, ({ surface, fetches }) => {
      assert.deepEqual(fetches, [])
      assert.equal(surface.listeners.get('wheel')?.size ?? 0, 0)
    })
    for (const [wasm, want] of [
      ['custom/demo.wasm', 'custom/demo.wasm'],
      [new URL('https://example.invalid/demo.wasm'), 'https://example.invalid/demo.wasm'],
    ]) {
      await withHost({ wheel: 'none' }, { wasm }, ({ surface, fetches }) => {
        assert.deepEqual(fetches, [want])
        assert.equal(surface.listeners.get('wheel')?.size ?? 0, 0)
      })
    }

    // wheel: 'focused' ignores wheel while unfocused and dispatches when focus is inside.
    await withHost({}, { wasm: mod, wheel: 'focused', captureScroll: true }, ({ doc, body, surface, btn, fake }) => {
      assert.equal(surface.listeners.get('wheel')?.size ?? 0, 1)
      const scrolls = () => fake.calls.steps.filter(s => s.kind === EV.scroll).length
      const mkEvt = () => ({ clientX: 10, clientY: 10, deltaX: 0, deltaY: 20, deltaMode: 0, defaultPrevented: false, prevented: false, preventDefault() { this.prevented = true } })
      doc.activeElement = body
      const e1 = mkEvt(); emitEvent(surface, 'wheel', e1)
      assert.equal(scrolls(), 0)
      assert.equal(e1.prevented, false)
      doc.activeElement = btn
      const e2 = mkEvt(); emitEvent(surface, 'wheel', e2)
      assert.equal(scrolls(), 1)
      assert.equal(e2.prevented, true)
    })

    // opts.wheel: 'auto' overrides data-wheel="none" and dispatches when focus is on body.
    await withHost({ wheel: 'none' }, { wasm: mod, wheel: 'auto' }, ({ doc, body, surface, fake }) => {
      doc.activeElement = body
      emitEvent(surface, 'wheel', { clientX: 10, clientY: 10, deltaX: 0, deltaY: 20, deltaMode: 0, defaultPrevented: false, preventDefault() {} })
      assert.equal(fake.calls.steps.filter(s => s.kind === EV.scroll).length, 1)
    })
  } finally {
    WebAssembly.instantiate = origInst
    for (const k of keys) {
      if (saved[k]) Object.defineProperty(globalThis, k, saved[k])
      else delete globalThis[k]
    }
  }
}

// 4. renderer() and start() validate and honor `backend`, `wgslUrl`, and borrowed `device`.
{
  const keys = ['document', 'window', 'navigator', 'fetch', 'GPUBufferUsage', 'matchMedia', 'requestAnimationFrame', 'cancelAnimationFrame', 'ResizeObserver', 'devicePixelRatio']
  const saved = Object.fromEntries(keys.map(k => [k, Object.getOwnPropertyDescriptor(globalThis, k)]))
  const origWarn = console.warn
  const origInst = WebAssembly.instantiate
  const setG = (k, v) => Object.defineProperty(globalThis, k, { value: v, configurable: true, writable: true })

  function makeMockDevice({ failBindGroup = false } = {}) {
    const state = {
      destroyed: 0, buffersCreated: 0, buffersDestroyed: 0,
      lostThenCalls: 0, lostReactions: [], resolveLost: null,
    }
    const lostPromise = new Promise(r => { state.resolveLost = r })
    const device = {
      createShaderModule() { return {} },
      async createRenderPipelineAsync() { return { getBindGroupLayout() { return {} } } },
      createBuffer() {
        state.buffersCreated++
        let freed = false
        return { destroy() { if (!freed) { freed = true; state.buffersDestroyed++ } } }
      },
      createBindGroup() {
        if (failBindGroup) throw Error('bind group failed')
        return {}
      },
      queue: { writeBuffer() {}, submit() {} },
      destroy() { state.destroyed++ },
      lost: {
        then(onFulfilled, onRejected) {
          state.lostThenCalls++
          const p = lostPromise.then(onFulfilled, onRejected)
          state.lostReactions.push(p)
          return p
        },
      },
    }
    return { device, state }
  }

  function makeCanvas({ webgpu = true, onUnconfigure = () => {}, onConfigure = () => {} } = {}) {
    const ctx2d = { setTransform() {}, clearRect() {}, save() {}, restore() {} }
    const node = {
      width: 100,
      height: 100,
      cloneNode() { return makeCanvas({ webgpu: false }) },
      replaceWith() {},
      getContext(kind) {
        if (kind === '2d') return ctx2d
        if (kind === 'webgpu' && webgpu) {
          return {
            configure() { onConfigure() },
            unconfigure() { onUnconfigure() },
            getCurrentTexture() { return { createView() { return {} } } },
          }
        }
        return null
      },
    }
    return node
  }

  const flushMicrotasks = async () => { await Promise.resolve(); await Promise.resolve() }

  try {
    setG('GPUBufferUsage', { UNIFORM: 1, STORAGE: 2, COPY_DST: 4 })
    let adapterCalls = 0
    let fetches = []
    let warns = []
    let owned = null
    console.warn = (...args) => { warns.push(args.join(' ')) }
    setG('fetch', async url => {
      fetches.push(String(url))
      return { ok: true, async text() { return '' }, async arrayBuffer() { return EMPTY_WASM.buffer.slice(0) } }
    })
    const installGpu = () => setG('navigator', {
      gpu: {
        async requestAdapter() {
          adapterCalls++
          return { async requestDevice() { owned = makeMockDevice(); return owned.device } }
        },
        getPreferredCanvasFormat() { return 'bgra8unorm' },
      },
    })
    const reset = () => { adapterCalls = 0; fetches = []; warns = []; owned = null; installGpu() }

    // 4a. Validation rejects before entering WebGPU fallback try.
    reset()
    assert.equal(isUrlObject(new URL('https://example.test/ui.wgsl')), true)
    assert.equal(isUrlObject({ href: 'https://example.test/ui.wgsl' }), false)
    assert.deepEqual(normalizeRendererOptions(), { backend: 'auto', wgslUrl: undefined, device: undefined })
    for (const bad of ['webgpu', '', null, 123, Symbol('b'), Object.create(null)]) {
      await assert.rejects(() => renderer(makeCanvas(), () => {}, null, { backend: bad }), RangeError)
    }
    for (const bad of [null, 123, { href: 'https://example.test/a.wgsl' }]) {
      await assert.rejects(() => renderer(makeCanvas(), () => {}, null, { wgslUrl: bad }), TypeError)
    }
    for (const bad of [null, 'gpu', 42, () => {}]) {
      await assert.rejects(() => renderer(makeCanvas(), () => {}, null, { device: bad }), TypeError)
    }
    for (const bad of [null, 'cb', 42, {}]) {
      await assert.rejects(() => renderer(makeCanvas(), () => {}, null, { onReplaceCanvas: bad }), TypeError)
    }
    assert.equal(adapterCalls, 0)
    assert.equal(fetches.length, 0)
    assert.equal(warns.length, 0)

    // 4b. backend: 'canvas2d' skips WebGPU, wgslUrl fetch, and warnings, and ignores device.
    reset()
    const ignored = makeMockDevice()
    const [k2d, _d2d, stop2d] = await renderer(
      makeCanvas(), () => assert.fail('unexpected fail'), makeCanvas(),
      { backend: 'canvas2d', wgslUrl: 'https://example.test/hashed.wgsl', device: ignored.device },
    )
    assert.equal(k2d, 'Canvas 2D')
    stop2d()
    assert.equal(adapterCalls, 0)
    assert.equal(fetches.length, 0)
    assert.equal(warns.length, 0)
    assert.equal(ignored.state.buffersCreated, 0)
    assert.equal(ignored.state.destroyed, 0)

    // 4c. wgslUrl accepts string and URL, and defaults to sibling ui.wgsl.
    reset()
    const [, , stopStr] = await renderer(makeCanvas(), () => {}, null, { wgslUrl: '/assets/ui-abc.wgsl' })
    stopStr()
    assert.deepEqual(fetches, ['/assets/ui-abc.wgsl'])
    assert.equal(owned.state.destroyed, 1)

    reset()
    const urlObj = new URL('https://example.test/assets/ui-def.wgsl')
    const [, , stopUrl] = await renderer(makeCanvas(), () => {}, null, { wgslUrl: urlObj })
    stopUrl()
    assert.deepEqual(fetches, [urlObj.href])

    reset()
    const [, , stopDef] = await renderer(makeCanvas(), () => {}, null)
    stopDef()
    assert.equal(fetches.length, 1)
    assert.ok(fetches[0].endsWith('/ui.wgsl'))

    // 4d. Borrowed device is shared without requestAdapter, attaches one pending `lost.then`
    //     reaction across repeated mount/stop cycles, and is never destroyed on teardown.
    reset()
    const shared = makeMockDevice()
    let staleFails = 0
    for (let i = 0; i < 5; i++) {
      const [k, , stop] = await renderer(makeCanvas(), () => { staleFails++ }, null, { device: shared.device })
      assert.equal(k, 'WebGPU')
      stop()
    }
    assert.equal(shared.state.lostThenCalls, 1)
    assert.equal(shared.state.buffersCreated, 20)
    assert.equal(shared.state.buffersDestroyed, 20)
    let unconf1 = 0, unconf2 = 0, fail1 = 0, fail2 = 0, fail3 = 0
    let stop3 = () => {}
    const [ks1, , stop1] = await renderer(
      makeCanvas({ onUnconfigure: () => unconf1++ }), () => { fail1++ },
      makeCanvas({ onUnconfigure: () => unconf1++ }), { device: shared.device },
    )
    const [ks2, , stop2] = await renderer(
      makeCanvas({ onUnconfigure: () => unconf2++ }), () => { fail2++; stop3() },
      makeCanvas({ onUnconfigure: () => unconf2++ }), { device: shared.device },
    )
    const [, , s3] = await renderer(makeCanvas(), () => { fail3++ }, null, { device: shared.device })
    stop3 = s3
    assert.equal(ks1, 'WebGPU')
    assert.equal(ks2, 'WebGPU')
    assert.equal(adapterCalls, 0)
    assert.equal(shared.state.lostThenCalls, 1)
    assert.equal(shared.state.buffersCreated, 32)
    stop1()
    stop1()
    assert.equal(unconf1, 2)
    assert.equal(unconf2, 0)
    assert.equal(shared.state.buffersDestroyed, 24)
    assert.equal(shared.state.destroyed, 0)
    shared.state.resolveLost({ reason: 'unknown' })
    await flushMicrotasks()
    assert.equal(staleFails, 0)
    assert.equal(fail1, 0)
    assert.equal(fail2, 1)
    assert.equal(fail3, 0)
    stop2()
    assert.equal(unconf2, 2)
    assert.equal(shared.state.buffersDestroyed, 32)
    assert.equal(shared.state.destroyed, 0)

    // Mounting on an already-lost shared device still notifies the new subscriber;
    // a throwing subscriber does not suppress later active subscribers.
    let failAfter = 0
    const [, , stopAfter] = await renderer(makeCanvas(), () => { failAfter++ }, null, { device: shared.device })
    await flushMicrotasks()
    assert.equal(shared.state.lostThenCalls, 2)
    assert.equal(failAfter, 1)
    stopAfter()

    const errDev = makeMockDevice()
    let failB = 0
    const [, , stopA] = await renderer(makeCanvas(), () => { throw Error('sub A boom') }, null, { device: errDev.device })
    const [, , stopB] = await renderer(makeCanvas(), () => { failB++ }, null, { device: errDev.device })
    assert.equal(errDev.state.lostThenCalls, 1)
    const reaction = assert.rejects(errDev.state.lostReactions[0], /sub A boom/)
    errDev.state.resolveLost({ reason: 'unknown' })
    await reaction
    assert.equal(failB, 1)
    stopA()
    stopB()

    // When `globalThis.gc` is exposed (`node --expose-gc`), verify stopped
    // renderers' `fail` closures (including the first subscriber) are
    // collectable while the shared device's `lost` promise stays pending.
    if (typeof globalThis.gc === 'function') {
      class LostPayload {}
      const gcDev = makeMockDevice()
      const refs = []
      const mountAndStop = async () => {
        const payload = new LostPayload()
        refs.push(new WeakRef(payload))
        const [, , stop] = await renderer(makeCanvas(), () => payload, null, { device: gcDev.device })
        stop()
      }
      for (let i = 0; i < 5; i++) await mountAndStop()
      assert.equal(gcDev.state.lostThenCalls, 1)
      for (let i = 0; i < 3; i++) {
        await new Promise(r => setTimeout(r, 0))
        globalThis.gc()
      }
      assert.deepEqual(refs.map(r => r.deref()), [undefined, undefined, undefined, undefined, undefined])
      assert.equal(typeof gcDev.device.lost.then, 'function')
      assert.equal(gcDev.state.destroyed, 0)
    }

    // 4e. Missing navigator.gpu falls back to Canvas 2D without fetching or destroying device.
    reset()
    setG('navigator', {})
    const noGpuDev = makeMockDevice()
    const [kNoGpu, , stopNoGpu] = await renderer(makeCanvas(), () => {}, null, { device: noGpuDev.device })
    assert.equal(kNoGpu, 'Canvas 2D')
    stopNoGpu()
    assert.equal(fetches.length, 0)
    assert.equal(noGpuDev.state.destroyed, 0)

    // 4f. Overlay context failure cleans up configured back context & buffers; destroys device iff owned.
    reset()
    const fbDev = makeMockDevice()
    let fbUnconf = 0, fbFail = 0
    const [kFb] = await renderer(
      makeCanvas({ onUnconfigure: () => fbUnconf++ }), () => { fbFail++ },
      makeCanvas({ webgpu: false }), { device: fbDev.device },
    )
    assert.equal(kFb, 'Canvas 2D')
    assert.equal(fbUnconf, 1)
    assert.equal(fbDev.state.buffersCreated, 4)
    assert.equal(fbDev.state.buffersDestroyed, 4)
    assert.equal(fbDev.state.destroyed, 0)
    assert.equal(fbDev.state.lostThenCalls, 0)
    assert.equal(warns.length, 1)
    fbDev.state.resolveLost({ reason: 'unknown' })
    await flushMicrotasks()
    assert.equal(fbFail, 0)

    reset()
    let ownedUnconf = 0
    const [kOwnedFb] = await renderer(
      makeCanvas({ onUnconfigure: () => ownedUnconf++ }), () => {},
      makeCanvas({ webgpu: false }),
    )
    assert.equal(kOwnedFb, 'Canvas 2D')
    assert.equal(ownedUnconf, 1)
    assert.equal(owned.state.buffersDestroyed, 4)
    assert.equal(owned.state.destroyed, 1)

    // 4g. Partial shapePass failure destroys already-allocated buffers without destroying borrowed device.
    reset()
    const partDev = makeMockDevice({ failBindGroup: true })
    const [kPart] = await renderer(makeCanvas(), () => {}, null, { device: partDev.device })
    assert.equal(kPart, 'Canvas 2D')
    assert.equal(partDev.state.buffersCreated, 4)
    assert.equal(partDev.state.buffersDestroyed, 4)
    assert.equal(partDev.state.destroyed, 0)

    // 4h. start() validates before DOM mutation/fetch and forwards backend, wgslUrl, and device.
    const mod = new WebAssembly.Module(EMPTY_WASM)
    const gpuCtx2d = { setTransform() {}, clearRect() {}, save() {}, restore() {}, fillRect() {}, beginPath() {}, rect() {}, clip() {}, fillText() {} }
    const gpuDocOpts = {
      getContext(kind) {
        if (kind === '2d') return gpuCtx2d
        if (kind === 'webgpu') {
          return {
            configure() {},
            unconfigure() {},
            getCurrentTexture() { return { createView() { return {} } } },
          }
        }
        return null
      },
    }
    const mountGpuHost = (dataset = {}) => installHostEnv(setG, dataset, { docOpts: gpuDocOpts })

    reset()
    const badEnv = mountGpuHost({ height: '240' })
    await assert.rejects(() => start({ wasm: '/app.wasm', backend: 'webgpu' }), RangeError)
    await assert.rejects(() => start({ wasm: '/app.wasm', wgslUrl: 99 }), TypeError)
    await assert.rejects(() => start({ wasm: '/app.wasm', device: null }), TypeError)
    assert.equal(badEnv.surface.style.height, undefined)
    assert.equal(badEnv.doc.getElementById('overlay'), null)
    assert.equal(fetches.length, 0)
    assert.equal(adapterCalls, 0)

    reset()
    mountGpuHost()
    const hostDev = makeMockDevice()
    const stopHost2d = await start({ wasm: mod, backend: 'canvas2d', wgslUrl: '/assets/x.wgsl', device: hostDev.device })
    stopHost2d()
    assert.equal(adapterCalls, 0)
    assert.equal(fetches.length, 0)
    assert.equal(hostDev.state.buffersCreated, 0)
    assert.equal(hostDev.state.destroyed, 0)

    reset()
    mountGpuHost()
    const stopHostGpu = await start({ wasm: mod, wgslUrl: '/assets/ui-host.wgsl', device: hostDev.device })
    assert.equal(adapterCalls, 0)
    assert.deepEqual(fetches, ['/assets/ui-host.wgsl'])
    assert.equal(hostDev.state.buffersCreated, 4)
    stopHostGpu()
    assert.equal(hostDev.state.buffersDestroyed, 4)
    assert.equal(hostDev.state.destroyed, 0)

    // Wasm fetch failure during start() still preserves a borrowed device and frees its buffers.
    reset()
    mountGpuHost()
    const failWasmDev = makeMockDevice()
    setG('fetch', async url => {
      const s = String(url)
      fetches.push(s)
      if (s.endsWith('.wasm')) return { ok: false, status: 500 }
      return { ok: true, async text() { return '' } }
    })
    await assert.rejects(() => start({ wasm: '/missing.wasm', wgslUrl: '/assets/ui-host.wgsl', device: failWasmDev.device }), /HTTP 500/)
    assert.equal(failWasmDev.state.buffersDestroyed, 4)
    assert.equal(failWasmDev.state.destroyed, 0)
  } finally {
    console.warn = origWarn
    WebAssembly.instantiate = origInst
    for (const k of keys) {
      if (saved[k]) Object.defineProperty(globalThis, k, saved[k])
      else delete globalThis[k]
    }
  }
}

// 5. mount(root, opts), class-scoped ensureHostStyle(doc), injectStyle, reservedKeys,
//    pause/resume/destroy, error routing, and start() class cleanup/announce parity.
{
  const mod = new WebAssembly.Module(EMPTY_WASM)
  const keys = [
    'document', 'window', 'navigator', 'fetch', 'matchMedia',
    'requestAnimationFrame', 'cancelAnimationFrame', 'setTimeout', 'clearTimeout',
    'ResizeObserver', 'devicePixelRatio', 'GPUBufferUsage',
  ]
  const saved = Object.fromEntries(keys.map(k => [k, Object.getOwnPropertyDescriptor(globalThis, k)]))
  const origInst = WebAssembly.instantiate
  const origError = console.error
  const setG = (k, v) => Object.defineProperty(globalThis, k, { value: v, configurable: true, writable: true })
  const LAYER_CLASSES = [
    'blood-ui-back', 'blood-ui-labels', 'blood-ui-access',
    'blood-ui-overlay', 'blood-ui-overlay-labels', 'blood-ui-access-overlay',
  ]

  function setupEnv({ docOpts, wasmFactory } = {}) {
    const { doc, body, makeEl } = makeDoc(docOpts)
    const win = makeEl('window')
    const fetches = []
    const rafs = new Map()
    const timers = new Map()
    const observers = []
    let nextRaf = 1, nextTimer = 1
    setG('document', doc)
    setG('window', win)
    setG('navigator', {})
    setG('devicePixelRatio', 1)
    setG('matchMedia', () => ({ matches: false }))
    setG('fetch', async url => {
      fetches.push(String(url))
      return { ok: true, async text() { return '' }, async arrayBuffer() { return EMPTY_WASM.buffer.slice(0) } }
    })
    setG('requestAnimationFrame', cb => { const id = nextRaf++; rafs.set(id, cb); return id })
    setG('cancelAnimationFrame', id => { rafs.delete(id) })
    setG('setTimeout', (cb, ms) => { const id = nextTimer++; timers.set(id, { cb, ms }); return id })
    setG('clearTimeout', id => { timers.delete(id) })
    setG('ResizeObserver', class {
      constructor(cb) { this.cb = cb; this.disconnected = false; observers.push(this) }
      observe() {}
      disconnect() { this.disconnected = true }
    })
    const demos = []
    WebAssembly.instantiate = async src => {
      const demo = wasmFactory ? wasmFactory(demos.length) : makeDemoWasm()
      demos.push(demo)
      const instance = { exports: demo.fake.exports }
      return src instanceof WebAssembly.Module ? instance : { module: mod, instance }
    }
    const addDecoys = () => {
      const decoys = {}
      for (const [tag, id, text] of [
        ['div', 'surface', 'decoy-surface'],
        ['strong', 'status', 'decoy-status'],
        ['span', 'counter', 'decoy-counter'],
        ['span', 'stats', 'decoy-stats'],
        ['span', 'renderer', 'decoy-renderer'],
        ['p', 'error', ''],
        ['input', 'back-toggle', ''],
        ['input', 'labels-toggle', ''],
        ['input', 'inspect', ''],
      ]) {
        const n = makeEl(tag, id)
        n.textContent = text
        if (id === 'error') n.hidden = true
        if (id === 'back-toggle' || id === 'labels-toggle') n.checked = false
        body.appendChild(n)
        decoys[id] = n
      }
      return decoys
    }
    const makeRoot = (w = 200, h = 120) => {
      const r = makeEl('div')
      r.clientWidth = w
      r.clientHeight = h
      r.getBoundingClientRect = () => ({ left: 0, top: 0, width: r.clientWidth, height: r.clientHeight })
      body.appendChild(r)
      return r
    }
    return { doc, body, makeEl, win, fetches, rafs, timers, observers, demos, addDecoys, makeRoot }
  }

  const assertDecoysUntouched = decoys => {
    assert.equal(decoys.surface.children.length, 0)
    assert.equal(decoys.surface.classList.contains('blood-ui-surface'), false)
    assert.equal(decoys.status.textContent, 'decoy-status')
    assert.equal(decoys.counter.textContent, 'decoy-counter')
    assert.equal(decoys.stats.textContent, 'decoy-stats')
    assert.equal(decoys.renderer.textContent, 'decoy-renderer')
    assert.equal(decoys.error.hidden, true)
    assert.equal(decoys.error.textContent, '')
    for (const id of ['back-toggle', 'labels-toggle', 'inspect']) {
      assert.equal(decoys[id].listeners.get('change')?.size ?? 0, 0)
    }
  }

  try {
    // 5a. ensureHostStyle(doc) scopes per document, uses class-only selectors, and exposes 3 CSS vars.
    {
      const env = setupEnv()
      const other = makeDoc()
      assert.doesNotThrow(() => ensureHostStyle(null)())
      const relOther = ensureHostStyle(other.doc)
      assert.equal(env.doc.getElementById('blood-ui-host-style'), null)
      const styleEl = other.doc.getElementById('blood-ui-host-style')
      assert.ok(styleEl)
      const css = styleEl.textContent
      assert.doesNotMatch(css, /#(?:surface|back|labels|access|overlay|overlay-labels|access-overlay)\b/)
      for (const cls of ['blood-ui-surface', ...LAYER_CLASSES, 'blood-ui-sr-only']) {
        assert.ok(css.includes(`.${cls}`), `missing .${cls}`)
      }
      assert.ok(css.includes('var(--blood-ui-input-color, #efeff1)'))
      assert.ok(css.includes('var(--blood-ui-caret-color, #b9d5ff)'))
      assert.ok(css.includes('var(--blood-ui-focus-color, #dee2e7)'))
      relOther()
      assert.equal(other.doc.getElementById('blood-ui-host-style'), null)
    }

    // 5b. mount() validates root and all opts before any DOM mutation or fetch.
    {
      const env = setupEnv()
      const root = env.makeRoot()
      root.dataset.height = '240'
      for (const badRoot of [null, undefined, 'div', 42, {}, { nodeType: 3 }, { nodeType: 9 }]) {
        await assert.rejects(() => mount(badRoot, { wasm: '/a.wasm' }), TypeError)
      }
      for (const badOpts of [null, 'x', 7]) {
        await assert.rejects(() => mount(root, badOpts), TypeError)
      }
      for (const bad of [
        { injectStyle: 'yes' }, { injectStyle: 0 }, { injectStyle: null },
        { onError: 'nope' }, { onError: null },
        { reservedKeys: 'jk' }, { reservedKeys: '' }, { reservedKeys: 123 },
        { reservedKeys: null }, { reservedKeys: {} }, { reservedKeys: ['j', 1] },
        { reservedKeys: new Set([Symbol('k')]) },
        { open: 1 }, { wasm: 1 },
      ]) {
        await assert.rejects(() => mount(root, { wasm: '/a.wasm', ...bad }), TypeError)
      }
      await assert.rejects(() => mount(root, { wasm: '/a.wasm', backend: Object.create(null) }), RangeError)
      await assert.rejects(() => mount(root, { wasm: '/a.wasm', wheel: Object.create(null) }), RangeError)
      assert.equal(root.children.length, 0)
      assert.equal(root.style.height, undefined)
      assert.equal(root.classList.contains('blood-ui-surface'), false)
      assert.equal(env.doc.getElementById('blood-ui-host-style'), null)
      assert.equal(env.doc.getElementById('blood-ui-live-polite'), null)
      assert.deepEqual(env.fetches, [])
    }

    // 5c. Multi-instance mount(): 0 per-instance IDs, decoys untouched, pre-existing child/class
    //     preserved, missing dataset tolerated, shared style/live regions refcounted, injectStyle: false.
    {
      const env = setupEnv()
      const decoys = env.addDecoys()
      const rA = env.makeRoot(200, 100)
      rA.classList.add('host-card')
      const siblingCanvas = env.makeEl('canvas')
      siblingCanvas.width = 77
      siblingCanvas.height = 33
      rA.appendChild(siblingCanvas)
      const rB = env.makeRoot(160, 80)
      rB.classList.add('blood-ui-surface')
      delete rB.dataset

      const hA = await mount(rA, { wasm: mod })
      const hB = await mount(rB, { wasm: mod })
      assert.deepEqual(Object.keys(hA).sort(), ['destroy', 'kind', 'pause', 'resume'])
      assert.equal(hA.kind, 'Canvas 2D')
      assert.equal(hB.kind, 'Canvas 2D')
      assert.equal(hA.destroy.announce, undefined)
      assertDecoysUntouched(decoys)

      // rA keeps siblingCanvas untouched (not resized) followed by 6 ID-less layers in order.
      assert.equal(rA.children.length, 7)
      assert.equal(rA.children[0], siblingCanvas)
      assert.equal(siblingCanvas.width, 77)
      assert.equal(siblingCanvas.height, 33)
      const layersA = rA.children.slice(1)
      assert.deepEqual(layersA.map(n => n.tagName), ['CANVAS', 'CANVAS', 'DIV', 'CANVAS', 'CANVAS', 'DIV'])
      for (let i = 0; i < 6; i++) {
        assert.equal(layersA[i].id, '')
        assert.equal(layersA[i].classList.contains(LAYER_CLASSES[i]), true)
        assert.equal(rB.children[i].id, '')
        assert.equal(rB.children[i].classList.contains(LAYER_CLASSES[i]), true)
      }
      assert.equal(layersA[0].width, 200)
      assert.equal(layersA[0].height, 100)
      assert.equal(layersA[0].style.visibility, undefined)
      assert.equal(rA.classList.contains('blood-ui-surface'), true)
      assert.ok(env.doc.getElementById('blood-ui-host-style'))
      assert.ok(env.doc.getElementById('blood-ui-live-polite'))
      assert.ok(env.doc.getElementById('blood-ui-live-assertive'))

      // Destroying A preserves shared style/live regions for B, removes only A's created nodes/classes.
      hA.destroy()
      hA.destroy()
      assert.deepEqual(rA.children, [siblingCanvas])
      assert.equal(rA.classList.contains('host-card'), true)
      assert.equal(rA.classList.contains('blood-ui-surface'), false)
      assert.ok(env.doc.getElementById('blood-ui-host-style'))
      assert.ok(env.doc.getElementById('blood-ui-live-polite'))
      assert.equal(env.demos[0].closes.length, 1)
      assert.equal(env.demos[1].closes.length, 0)

      // Destroying B releases shared style/live regions and preserves pre-existing blood-ui-surface.
      hB.destroy()
      assert.equal(rB.children.length, 0)
      assert.equal(rB.classList.contains('blood-ui-surface'), true)
      assert.equal(env.doc.getElementById('blood-ui-host-style'), null)
      assert.equal(env.doc.getElementById('blood-ui-live-polite'), null)
      assert.equal(env.doc.getElementById('blood-ui-live-assertive'), null)
      assertDecoysUntouched(decoys)

      // injectStyle: false skips <style id="blood-ui-host-style">.
      const rC = env.makeRoot()
      const hC = await mount(rC, { wasm: mod, injectStyle: false })
      assert.equal(env.doc.getElementById('blood-ui-host-style'), null)
      assert.equal(rC.classList.contains('blood-ui-surface'), true)
      hC.destroy()
    }

    // 5d. reservedKeys: snapshot semantics, case-sensitive, blocks PageDown/PageUp/Escape/char,
    //     and runs after isTextTarget.
    {
      const env = setupEnv()
      const root = env.makeRoot()
      const list = ['j', 'PageDown', 'PageUp', 'Escape']
      const h = await mount(root, { wasm: mod, reservedKeys: list, captureScroll: true })
      list.push('k')
      list.shift()
      const steps = env.demos[0].fake.calls.steps
      const mkKey = (key, target = root, extra = {}) => ({
        key, target, defaultPrevented: false, prevented: false,
        metaKey: false, ctrlKey: false, altKey: false, shiftKey: false, isComposing: false, repeat: false,
        preventDefault() { this.prevented = true; this.defaultPrevented = true },
        ...extra,
      })
      env.doc.activeElement = root
      const before = steps.length
      for (const k of ['j', 'PageDown', 'PageUp', 'Escape']) {
        const e = mkKey(k)
        emitEvent(env.win, 'keydown', e)
        assert.equal(e.prevented, false, `${k} should not be prevented`)
      }
      assert.equal(steps.length, before)

      // Case-sensitive ('J' is not 'j') and post-mount mutation ('k') has no effect.
      const eUpper = mkKey('J', root, { shiftKey: true })
      emitEvent(env.win, 'keydown', eUpper)
      assert.equal(eUpper.prevented, true)
      const eK = mkKey('k')
      emitEvent(env.win, 'keydown', eK)
      assert.equal(eK.prevented, true)
      assert.deepEqual(
        steps.slice(before).filter(s => s.kind === EV.key).map(s => s.a),
        ['J'.codePointAt(0), 'k'.codePointAt(0)],
      )

      // Text target (e.g. Tab modality sync when 'Tab' is reserved) runs before reservedKeys.
      h.destroy()
      const hTab = await mount(root, { wasm: mod, reservedKeys: new Set(['Tab']) })
      const tabSteps = env.demos[1].fake.calls.steps
      emitEvent(root, 'pointerdown', {
        pointerId: 1, button: 0, isPrimary: true, clientX: 5, clientY: 5, target: root, preventDefault() {},
      })
      emitEvent(root, 'pointerup', { pointerId: 1, clientX: 5, clientY: 5, target: root })
      const extInp = env.makeEl('input')
      env.body.appendChild(extInp)
      env.doc.activeElement = extInp
      const beforeExt = tabSteps.length
      emitEvent(env.win, 'keydown', mkKey('Tab', extInp))
      assert.equal(tabSteps.length, beforeExt)
      const inp = env.makeEl('input')
      root.appendChild(inp)
      env.doc.activeElement = inp
      emitEvent(env.win, 'keydown', mkKey('Tab', inp))
      assert.equal(tabSteps.slice(beforeExt).some(s => s.kind === EV.key && s.a === 0), true)
      hTab.destroy()
    }

    // 5e. pause() / resume() / destroy(): cancels rAF/timer, detaches window pointer listeners,
    //     suppresses work while paused, re-syncs resize and pending wake on resume, idempotent.
    {
      const env = setupEnv({
        wasmFactory: () => {
          const d = makeDemoWasm()
          d.fake.headerState.flags = FLAG_ANIMATING
          return d
        },
      })
      const root = env.makeRoot(200, 100)
      const h = await mount(root, { wasm: mod })
      const fake = env.demos[0].fake
      assert.equal(env.rafs.size, 1)

      // Start a pointer drag without setPointerCapture so window capture listeners attach.
      emitEvent(root, 'pointerdown', {
        pointerId: 7, button: 0, isPrimary: true, clientX: 10, clientY: 10, target: root, preventDefault() {},
      })
      assert.equal(env.win.listeners.get('pointerup')?.size ?? 0, 1)
      assert.equal(env.win.listeners.get('pointercancel')?.size ?? 0, 1)

      // pause() cancels the held press, cancels rAF, detaches window pointer listeners, and is idempotent.
      h.pause()
      assert.equal(fake.calls.steps.at(-1).kind, EV.blur)
      const stepsAfterFirstPause = fake.calls.steps.length
      h.pause()
      assert.equal(fake.calls.steps.length, stepsAfterFirstPause)
      assert.equal(env.rafs.size, 0)
      assert.equal(env.win.listeners.get('pointerup')?.size ?? 0, 0)
      assert.equal(env.win.listeners.get('pointercancel')?.size ?? 0, 0)

      // Events and resize while paused do not step Wasm or schedule rAF/timers.
      const stepsAtPause = fake.calls.steps.length
      emitEvent(root, 'pointerdown', {
        pointerId: 8, button: 0, isPrimary: true, clientX: 20, clientY: 20, target: root, preventDefault() {},
      })
      assert.equal(env.win.listeners.get('pointerup')?.size ?? 0, 0)
      emitEvent(root, 'wheel', { clientX: 10, clientY: 10, deltaX: 0, deltaY: 20, deltaMode: 0, defaultPrevented: false, preventDefault() {} })
      root.clientWidth = 320
      root.clientHeight = 180
      emitEvent(env.win, 'resize', {})
      assert.equal(fake.calls.steps.length, stepsAtPause)
      assert.equal(env.rafs.size, 0)
      assert.equal(root.children[0].width, 200)

      // resume() runs resize() and re-arms rAF; second resume() is a no-op.
      h.resume()
      assert.equal(root.children[0].width, 320)
      assert.equal(root.children[0].height, 180)
      assert.equal(fake.calls.steps.at(-1).kind, EV.resize)
      assert.equal(env.rafs.size, 1)
      const stepsAfterResume = fake.calls.steps.length
      h.resume()
      assert.equal(fake.calls.steps.length, stepsAfterResume)

      // Timer wakeup is cancelled on pause() and re-armed on resume() without a resize.
      fake.headerState.flags = FLAG_HAS_DEADLINE
      fake.headerState.deadlineNs = BigInt(Math.round((performance.now() + 500) * 1e6))
      const [rafCb] = env.rafs.values()
      env.rafs.clear()
      rafCb()
      assert.equal(env.timers.size, 1)
      h.pause()
      assert.equal(env.timers.size, 0)
      h.resume()
      assert.equal(env.timers.size, 1)

      // destroy() while paused cleans up, and resume()/pause() after destroy() are no-ops.
      h.pause()
      h.destroy()
      h.resume()
      h.pause()
      h.destroy()
      assert.equal(env.rafs.size, 0)
      assert.equal(env.timers.size, 0)
      assert.equal(root.children.length, 0)
      assert.equal(env.observers[0].disconnected, true)
      assert.equal(env.demos[0].closes.length, 1)
    }

    // 5f. Error handling: startup failures reject & clean up without calling onError or touching
    //     decoys; post-mount errors call onError (or console.error when omitted); none after destroy.
    {
      const env = setupEnv()
      const decoys = env.addDecoys()
      const root = env.makeRoot()
      root.classList.add('keep')
      root.dataset.height = '150'
      const seen = []

      // openWindow failure.
      await assert.rejects(
        () => mount(root, { wasm: mod, open: () => { throw Error('open boom') }, onError: e => seen.push(e) }),
        /open boom/,
      )
      assert.deepEqual(seen, [])
      assert.equal(root.children.length, 0)
      assert.equal(root.style.height, undefined)
      assert.equal(root.classList.contains('keep'), true)
      assert.equal(root.classList.contains('blood-ui-surface'), false)
      assert.equal(env.doc.getElementById('blood-ui-host-style'), null)
      assert.equal(env.doc.getElementById('blood-ui-live-polite'), null)
      assertDecoysUntouched(decoys)

      // Initial resize()/step failure (bad ABI) rejects mount() instead of calling onError.
      const envBad = setupEnv({
        wasmFactory: () => {
          const d = makeDemoWasm()
          d.fake.headerState.abi = 1
          return d
        },
      })
      const decoysBad = envBad.addDecoys()
      const rootBad = envBad.makeRoot()
      await assert.rejects(
        () => mount(rootBad, { wasm: mod, onError: e => seen.push(e) }),
        /Unsupported ui_web ABI version 1/,
      )
      assert.deepEqual(seen, [])
      assert.equal(rootBad.children.length, 0)
      assert.equal(rootBad.classList.contains('blood-ui-surface'), false)
      assert.equal(envBad.doc.getElementById('blood-ui-host-style'), null)
      assert.equal(envBad.doc.getElementById('blood-ui-live-polite'), null)
      assert.equal(envBad.demos[0].closes.length, 1)
      assertDecoysUntouched(decoysBad)

      // Post-mount Wasm error invokes onError(err) without touching #status/#error.
      const envPost = setupEnv()
      const decoysPost = envPost.addDecoys()
      const rootPost = envPost.makeRoot()
      const hPost = await mount(rootPost, { wasm: mod, onError: e => seen.push(e) })
      envPost.demos[0].fake.headerState.abi = 99
      rootPost.clientWidth = 250
      emitEvent(envPost.win, 'resize', {})
      assert.equal(seen.length, 1)
      assert.match(seen[0].message, /Unsupported ui_web ABI version 99/)
      assertDecoysUntouched(decoysPost)
      hPost.destroy()

      // Omitted onError logs via console.error without touching #status/#error.
      const logged = []
      console.error = (...args) => logged.push(args[0])
      const rootLog = envPost.makeRoot()
      const hLog = await mount(rootLog, { wasm: mod })
      envPost.demos[1].fake.headerState.abi = 98
      rootLog.clientWidth = 260
      emitEvent(envPost.win, 'resize', {})
      assert.equal(logged.length, 1)
      assert.match(logged[0].message, /Unsupported ui_web ABI version 98/)
      assertDecoysUntouched(decoysPost)
      hLog.destroy()
      console.error = origError

      // WebGPU kind + post-destroy device.lost does not invoke onError.
      const ctx2d = { setTransform() {}, clearRect() {}, save() {}, restore() {} }
      const envGpu = setupEnv({
        docOpts: {
          getContext(_node, kind) {
            if (kind === '2d') return ctx2d
            if (kind === 'webgpu') {
              return { configure() {}, unconfigure() {}, getCurrentTexture() { return { createView() { return {} } } } }
            }
            return null
          },
        },
      })
      let resolveLost
      const gpuDevice = {
        createShaderModule() { return {} },
        async createRenderPipelineAsync() { return { getBindGroupLayout() { return {} } } },
        createBuffer() { return { destroy() {} } },
        createBindGroup() { return {} },
        createCommandEncoder() {
          return {
            beginRenderPass() {
              return { setPipeline() {}, setBindGroup() {}, draw() {}, end() {} }
            },
            finish() { return {} },
          }
        },
        queue: { writeBuffer() {}, submit() {} },
        destroy() {},
        lost: new Promise(r => { resolveLost = r }),
      }
      setG('GPUBufferUsage', { UNIFORM: 1, STORAGE: 2, COPY_DST: 4 })
      setG('navigator', { gpu: { getPreferredCanvasFormat: () => 'bgra8unorm' } })
      const gpuErrs = []
      const hGpu = await mount(envGpu.makeRoot(), {
        wasm: mod, device: gpuDevice, wgslUrl: '/ui.wgsl', onError: e => gpuErrs.push(e),
      })
      assert.equal(hGpu.kind, 'WebGPU')
      hGpu.destroy()
      resolveLost({ reason: 'destroyed' })
      await Promise.resolve()
      await Promise.resolve()
      assert.deepEqual(gpuErrs, [])
    }

    // 5g. Canvas 2D replacement tracking uses exact renderer identities across deferred fetch and
    //     partial getContext('2d') failure, leaving host-inserted sibling canvases untouched.
    {
      for (const outcome of ['resolve', 'reject']) {
        const env = setupEnv()
        let finishFetch
        setG('fetch', () => new Promise((res, rej) => { finishFetch = { res, rej } }))
        const root = env.makeRoot(200, 120)
        const pending = mount(root, { wasm: '/slow.wasm', backend: 'canvas2d' })
        // renderer() has already replaced back and overlay synchronously before fetch settles.
        const labelsEl = root.children.find(n => n.classList.contains('blood-ui-labels'))
        const overlayLabels = root.children.find(n => n.classList.contains('blood-ui-overlay-labels'))
        const hostBack = env.makeEl('canvas')
        hostBack.width = 17; hostBack.height = 19
        const hostOv = env.makeEl('canvas')
        hostOv.width = 23; hostOv.height = 29
        root.insertBefore(hostBack, labelsEl)
        root.insertBefore(hostOv, overlayLabels)
        await Promise.resolve()
        if (outcome === 'resolve') {
          finishFetch.res({ ok: true, async arrayBuffer() { return EMPTY_WASM.buffer.slice(0) } })
          const h = await pending
          const ownedBack = root.children.find(n => n.classList.contains('blood-ui-back'))
          const ownedOv = root.children.find(n => n.classList.contains('blood-ui-overlay'))
          assert.equal(ownedBack.width, 200)
          assert.equal(ownedBack.height, 120)
          assert.equal(ownedOv.width, 200)
          assert.equal(ownedOv.height, 120)
          assert.equal(hostBack.width, 17)
          assert.equal(hostBack.height, 19)
          assert.equal(hostBack.classList.contains('blood-ui-back'), false)
          assert.equal(hostOv.width, 23)
          assert.equal(hostOv.height, 29)
          assert.equal(hostOv.classList.contains('blood-ui-overlay'), false)
          h.destroy()
        } else {
          finishFetch.rej(Error('net down'))
          await assert.rejects(() => pending, /net down/)
        }
        assert.deepEqual(root.children, [hostBack, hostOv])
      }

      for (const failClass of ['blood-ui-back', 'blood-ui-overlay']) {
        const ctx2d = { setTransform() {}, clearRect() {}, save() {}, restore() {} }
        const env = setupEnv({
          docOpts: {
            getContext(node, kind) {
              assert.equal(kind, '2d')
              if (node.classList.contains(failClass)) throw Error(`ctx boom: ${failClass}`)
              return ctx2d
            },
          },
        })
        const root = env.makeRoot(200, 120)
        await assert.rejects(() => mount(root, { wasm: mod, backend: 'canvas2d' }), /ctx boom/)
        assert.equal(root.children.length, 0)
        assert.equal(root.classList.contains('blood-ui-surface'), false)
      }
    }

    // 5h. resume() reconciles mirrored DOM focus changes that occurred while paused before
    //     accepting keyboard input (A -> B + Enter, B -> outside, outside -> A, idle, window blur).
    {
      const ID_A = 0x101n, ID_B = 0x202n
      const makeTwoButtonWasm = (initialFocus = 0n) => {
        const activated = []
        const names = new TextEncoder().encode('AB')
        let demo
        demo = makeDemoWasm({
          read_surface_controls(_h, ptr, cap) {
            const ids = [ID_A, ID_B]
            const n = Math.min(ids.length, cap)
            for (let i = 0; i < n; i++) {
              const off = ptr + i * STRIDE.control
              new Uint8Array(demo.fake.memory.buffer, off, STRIDE.control).fill(0)
              const dv = new DataView(demo.fake.memory.buffer, off, STRIDE.control)
              dv.setBigUint64(A11Y.id, ids[i], true)
              dv.setFloat32(A11Y.x, i * 60, true)
              dv.setFloat32(A11Y.w, 50, true)
              dv.setFloat32(A11Y.h, 24, true)
              dv.setUint32(A11Y.labelAt, i, true)
              dv.setUint32(A11Y.labelLen, 1, true)
              dv.setUint8(A11Y.role, ROLE.button)
            }
            return n
          },
          read_surface_names(_h, ptr, cap) {
            const n = Math.min(names.length, cap)
            new Uint8Array(demo.fake.memory.buffer, ptr, n).set(names.subarray(0, n))
            return n
          },
        })
        demo.fake.headerState.focus = initialFocus
        const origStep = demo.fake.exports.step_surface
        demo.fake.exports.step_surface = (handle, nowNs, kind, mods, a, b, headerPtr) => {
          if (kind === EV.a11yAction && mods === A11Y_ACT.focus) {
            demo.fake.headerState.focus = (BigInt(b >>> 0) << 32n) | BigInt(a >>> 0)
          } else if (kind === EV.key && a === 13 && demo.fake.headerState.focus !== 0n) {
            activated.push(demo.fake.headerState.focus)
          }
          const rc = origStep(handle, nowNs, kind, mods, a, b, headerPtr)
          if (kind === EV.blur && demo.dropBOnBlur) demo.controlCount = 1
          const dv = new DataView(demo.fake.memory.buffer, headerPtr, 128)
          dv.setUint32(HEADER.controls, demo.controlCount, true)
          dv.setUint32(HEADER.nameBytes, names.length, true)
          return rc
        }
        demo.controlCount = 2
        demo.dropBOnBlur = false
        demo.activated = activated
        return demo
      }

      const env = setupEnv({ wasmFactory: () => makeTwoButtonWasm() })
      const outside = env.makeEl('button')
      env.body.appendChild(outside)
      const root = env.makeRoot(200, 100)
      const h = await mount(root, { wasm: mod, backend: 'canvas2d' })
      const demo = env.demos[0]
      const access = root.children.find(n => n.classList.contains('blood-ui-access'))
      const [btnA, btnB] = access.children
      assert.equal(access.children.length, 2)

      // Focus A, pause, move focus to B, resume (no resize/blur), press Enter -> activates B.
      btnA.focus()
      assert.equal(demo.fake.headerState.focus, ID_A)
      h.pause()
      const atPause = demo.fake.calls.steps.length
      btnB.focus()
      assert.equal(demo.fake.calls.steps.length, atPause)
      assert.equal(demo.fake.headerState.focus, ID_A)
      h.resume()
      assert.equal(demo.fake.headerState.focus, ID_B)
      let prevented = false
      access.onkeydown({ key: 'Enter', target: btnB, defaultPrevented: false, preventDefault() { prevented = true } })
      assert.equal(prevented, true)
      assert.deepEqual(demo.activated, [ID_B])

      // Idle pause/resume with unchanged focus emits no extra Wasm step.
      h.pause()
      const atIdle = demo.fake.calls.steps.length
      h.resume()
      assert.equal(demo.fake.calls.steps.length, atIdle)

      // Focus leaving the mirror while paused clears Wasm focus on resume; re-entering restores it.
      h.pause()
      outside.focus()
      assert.equal(demo.fake.headerState.focus, ID_B)
      h.resume()
      assert.equal(demo.fake.headerState.focus, 0n)
      h.pause()
      btnA.focus()
      assert.equal(demo.fake.headerState.focus, 0n)
      h.resume()
      assert.equal(demo.fake.headerState.focus, ID_A)

      // Window blur while paused (activeElement stays btnA, hasFocus() === false) clears focus on resume.
      env.doc.hasFocus = () => false
      h.pause()
      emitEvent(access, 'focusout', { target: btnA, relatedTarget: null })
      emitEvent(env.win, 'blur', {})
      const beforeBlurResume = demo.fake.calls.steps.length
      h.resume()
      assert.equal(demo.fake.calls.steps[beforeBlurResume].kind, EV.blur)
      assert.equal(demo.fake.headerState.focus, 0n)
      h.destroy()

      // Unowned programmatic Wasm focus (activeElement stays body) is not cleared by idle pause/resume.
      const envUnowned = setupEnv({ wasmFactory: () => makeTwoButtonWasm(ID_A) })
      const uOutside = envUnowned.makeEl('button')
      envUnowned.body.appendChild(uOutside)
      const uRoot = envUnowned.makeRoot(200, 100)
      const hUnowned = await mount(uRoot, { wasm: mod, backend: 'canvas2d' })
      const uDemo = envUnowned.demos[0]
      const uAccess = uRoot.children.find(n => n.classList.contains('blood-ui-access'))
      const [uBtnA, uBtnB] = uAccess.children
      assert.equal(envUnowned.doc.activeElement, envUnowned.body)
      hUnowned.pause()
      const uSteps = uDemo.fake.calls.steps.length
      hUnowned.resume()
      assert.equal(uDemo.fake.calls.steps.length, uSteps)
      assert.equal(uDemo.fake.headerState.focus, ID_A)

      // Unowned A + pause + window blur/refocus + focus B + resume keeps B across deferred EV.blur.
      hUnowned.pause()
      envUnowned.doc.hasFocus = () => false
      emitEvent(envUnowned.win, 'blur', {})
      envUnowned.doc.hasFocus = () => true
      uBtnB.focus()
      hUnowned.resume()
      assert.equal(uBtnA.focusCalls, 0)
      assert.equal(envUnowned.doc.activeElement, uBtnB)
      assert.equal(uDemo.fake.headerState.focus, ID_B)
      uAccess.onkeydown({ key: 'Enter', target: uBtnB, defaultPrevented: false, preventDefault() {} })
      assert.deepEqual(uDemo.activated, [ID_B])

      // Earlier external blur does not make an idle pause/resume clear later programmatic Wasm focus.
      uOutside.focus()
      assert.equal(uDemo.fake.headerState.focus, 0n)
      uDemo.fake.headerState.focus = ID_A
      uRoot.clientWidth = 220
      emitEvent(envUnowned.win, 'resize', {})
      assert.equal(envUnowned.doc.activeElement, uOutside)
      hUnowned.pause()
      const uProgSteps = uDemo.fake.calls.steps.length
      hUnowned.resume()
      assert.equal(uDemo.fake.calls.steps.length, uProgSteps)
      assert.equal(uDemo.fake.headerState.focus, ID_A)

      // If deferred EV.blur removes the newly focused B, resume does not focus the removed control.
      uDemo.dropBOnBlur = true
      hUnowned.pause()
      emitEvent(envUnowned.win, 'blur', {})
      uBtnB.focus()
      const uDropSteps = uDemo.fake.calls.steps.length
      hUnowned.resume()
      const focusedB = uDemo.fake.calls.steps.slice(uDropSteps).some(
        s => s.kind === EV.a11yAction && s.mods === A11Y_ACT.focus && s.a === Number(ID_B),
      )
      assert.equal(focusedB, false)
      assert.equal(uAccess.children.length, 1)
      // Tab from outside leaves pointer-focus intact until focus lands on a mounted control.
      emitEvent(uRoot, 'pointerdown', { pointerId: 9, button: 0, isPrimary: true, clientX: 5, clientY: 5, target: uRoot, preventDefault() {} })
      emitEvent(uRoot, 'pointerup', { pointerId: 9, clientX: 5, clientY: 5, target: uRoot })
      const uExt = envUnowned.makeEl('button'); envUnowned.body.appendChild(uExt); uExt.focus()
      const uTab0 = uDemo.fake.calls.steps.length
      emitEvent(envUnowned.win, 'keydown', { key: 'Tab', target: uExt, defaultPrevented: false, metaKey: false, ctrlKey: false, altKey: false, isComposing: false })
      assert.equal(uDemo.fake.calls.steps.length, uTab0)
      assert.equal(uAccess.classList.contains('pointer-focus'), true)
      uAccess.children[0].focus()
      assert.equal(uAccess.classList.contains('pointer-focus'), false)
      assert.deepEqual(uDemo.fake.calls.steps.slice(uTab0).map(s => [s.kind, s.mods]), [[EV.key, 0], [EV.a11yAction, A11Y_ACT.focus]])
      hUnowned.destroy()
    }

    // 5i. Single-owner input routing, duplicate/nested root rejection, and paused editor restore.
    {
      const env = setupEnv()
      const rA = env.makeRoot(200, 120), rB = env.makeRoot(200, 120)
      const hA = await mount(rA, { wasm: mod, captureScroll: true, backend: 'canvas2d' })
      const hB = await mount(rB, { wasm: mod, captureScroll: true, backend: 'canvas2d' })
      const accA = rA.children.find(n => n.classList.contains('blood-ui-access'))
      const accB = rB.children.find(n => n.classList.contains('blood-ui-access'))
      const sA = env.demos[0].fake.calls.steps, sB = env.demos[1].fake.calls.steps
      const click = (r, id) => {
        emitEvent(r, 'pointerdown', { pointerId: id, button: 0, isPrimary: true, clientX: 5, clientY: 5, target: r, preventDefault() {} })
        emitEvent(r, 'pointerup', { pointerId: id, clientX: 5, clientY: 5, target: r })
      }
      const mkKey = (key, target) => ({
        key, target, defaultPrevented: false, prevented: false,
        metaKey: false, ctrlKey: false, altKey: false, shiftKey: false, isComposing: false, repeat: false,
        preventDefault() { this.prevented = true; this.defaultPrevented = true },
      })
      click(rA, 1); click(rB, 2)
      assert.equal(accA.classList.contains('pointer-focus'), true)
      assert.equal(accB.classList.contains('pointer-focus'), true)
      env.doc.activeElement = env.body
      const nA = sA.length, nB = sB.length
      for (const k of ['Escape', 'PageDown', 'PageUp', 'a', 'ArrowDown', 'Tab']) {
        const e = mkKey(k, env.body)
        emitEvent(env.win, 'keydown', e)
        assert.equal(e.prevented, false, `body ${k} must not be claimed by mount()`)
      }
      assert.equal(sA.length, nA); assert.equal(sB.length, nB)
      assert.equal(accA.classList.contains('pointer-focus'), true)
      assert.equal(accB.classList.contains('pointer-focus'), true)

      // Focused embed receives Escape and drops pointer-focus without affecting its sibling.
      env.doc.activeElement = rA
      const escA = mkKey('Escape', rA)
      emitEvent(env.win, 'keydown', escA)
      assert.equal(escA.prevented, true)
      assert.deepEqual(sA.slice(nA).map(s => [s.kind, s.a]), [[EV.key, 27]])
      assert.equal(accA.classList.contains('pointer-focus'), false)
      assert.equal(sB.length, nB)
      assert.equal(accB.classList.contains('pointer-focus'), true)

      // Duplicate, descendant, and ancestor roots reject before DOM mutation or fetch.
      const child = env.makeEl('div')
      rA.appendChild(child)
      const f0 = env.fetches.length, c0 = rA.children.length
      await assert.rejects(() => mount(rA, { wasm: '/dup.wasm' }), /already has an active host/)
      await assert.rejects(() => mount(child, { wasm: '/in.wasm' }), /nested/)
      await assert.rejects(() => mount(env.body, { wasm: '/up.wasm' }), /nested/)
      assert.equal(env.fetches.length, f0); assert.equal(rA.children.length, c0)
      assert.equal(child.children.length, 0)
      assert.equal(child.classList.contains('blood-ui-surface'), false)
      assert.equal(env.body.classList.contains('blood-ui-surface'), false)

      // Post-mount reparenting still routes bubbled pointerdown only to the nearest active root.
      rA.appendChild(rB)
      const capA = [], capB = []
      rA.setPointerCapture = id => capA.push(id)
      rB.setPointerCapture = id => capB.push(id)
      const pA = sA.length, pB = sB.length
      const pd = { pointerId: 3, button: 0, isPrimary: true, clientX: 5, clientY: 5, target: rB, preventDefault() {} }
      emitEvent(rB, 'pointerdown', pd); emitEvent(rA, 'pointerdown', pd)
      assert.deepEqual(capB, [3]); assert.deepEqual(capA, [])
      assert.equal(sA.length, pA)
      assert.equal(sB.slice(pB).some(s => s.kind === EV.down), true)
      emitEvent(rB, 'pointerup', { pointerId: 3, clientX: 5, clientY: 5, target: rB })
      // Descendant of reparented rB resolves to rB (not outer rA) for keydown.
      const innerB = env.makeEl('div')
      rB.appendChild(innerB)
      const dA = sA.length, dB = sB.length
      env.doc.activeElement = innerB
      const escB = mkKey('Escape', innerB)
      emitEvent(env.win, 'keydown', escB)
      assert.equal(escB.prevented, true)
      assert.equal(sA.length, dA)
      assert.deepEqual(sB.slice(dB).map(s => [s.kind, s.a]), [[EV.key, 27]])
      hA.destroy(); hB.destroy()
      const hChild = await mount(child, { wasm: mod, backend: 'canvas2d' })
      hChild.destroy()
    }
    // 5h-bis. Sibling keydown/pointer routing walks parentNode instead of scanning all N roots.
    {
      const env = setupEnv()
      const N = 12, roots = [], handles = []
      let containsCalls = 0
      for (let i = 0; i < N; i++) {
        const r = env.makeRoot(100, 60)
        const origContains = r.contains.bind(r)
        r.contains = target => { containsCalls++; return origContains(target) }
        roots.push(r)
        handles.push(await mount(r, { wasm: mod, captureScroll: true, backend: 'canvas2d' }))
      }
      const outside = env.makeEl('input')
      const outside2 = env.makeEl('button')
      env.body.appendChild(outside); env.body.appendChild(outside2)
      const mkKey = (key, target) => ({
        key, target, defaultPrevented: false, prevented: false,
        metaKey: false, ctrlKey: false, altKey: false, shiftKey: false, isComposing: false, repeat: false,
        preventDefault() { this.prevented = true; this.defaultPrevented = true },
      })
      // Unrelated focused input: at most 1 root.contains per mount (linear, not 2*N^2).
      env.doc.activeElement = outside
      containsCalls = 0
      const k1 = mkKey('a', outside)
      emitEvent(env.win, 'keydown', k1)
      assert.equal(k1.prevented, false)
      assert.equal(containsCalls <= N, true, `expected <= ${N} contains calls, got ${containsCalls}`)
      // Distinct unrelated target and activeElement: at most 2 root.contains per mount.
      env.doc.activeElement = outside2
      containsCalls = 0
      const k2 = mkKey('Escape', outside)
      emitEvent(env.win, 'keydown', k2)
      assert.equal(k2.prevented, false)
      assert.equal(containsCalls <= 2 * N, true, `expected <= ${2 * N} contains calls, got ${containsCalls}`)
      // Descendant of roots[0]: nearestSurface hits roots[0] via parentNode with 0 root.contains calls.
      const leaf0 = env.makeEl('div')
      roots[0].appendChild(leaf0)
      env.doc.activeElement = leaf0
      containsCalls = 0
      const k3 = mkKey('Escape', leaf0)
      emitEvent(env.win, 'keydown', k3)
      assert.equal(k3.prevented, true)
      assert.equal(containsCalls, 0)
      containsCalls = 0
      emitEvent(roots[0], 'pointerdown', { pointerId: 9, button: 0, isPrimary: true, clientX: 4, clientY: 4, target: leaf0, preventDefault() {} })
      emitEvent(roots[0], 'pointerup', { pointerId: 9, clientX: 4, clientY: 4, target: leaf0 })
      assert.equal(containsCalls, 0)
      // Non-Node objects are ignored, and <form> controls shadowing parentNode/contains/nodeType/
      // ownerDocument cannot cycle or bypass Node.prototype accessors when global Node is defined.
      // Use a shared WeakMap to model WebIDL's cross-realm [[Node]] internal-slot brand check.
      const prevNode = Object.getOwnPropertyDescriptor(globalThis, 'Node')
      try {
        const nodeSlots = new WeakMap()
        const brand = (node, parent = null, nodeType = 1, ownerDocument = env.doc) => {
          nodeSlots.set(node, { parent, nodeType, ownerDocument })
          return node
        }
        const slotOf = node => {
          if (!node || typeof node !== 'object' || !nodeSlots.has(node)) {
            throw new TypeError('Illegal invocation')
          }
          return nodeSlots.get(node)
        }
        function FakeNode(parent = null, nodeType = 1, ownerDocument = env.doc) {
          brand(this, parent, nodeType, ownerDocument)
        }
        // Distinct constructor/prototype representing a same-origin iframe realm's Node.
        function IframeNode(parent = null, nodeType = 1, ownerDocument = env.doc) {
          brand(this, parent, nodeType, ownerDocument)
        }
        const defineNodeProto = proto => {
          Object.defineProperty(proto, 'parentNode', { get() { return slotOf(this).parent } })
          Object.defineProperty(proto, 'nodeType', { get() { return slotOf(this).nodeType } })
          Object.defineProperty(proto, 'ownerDocument', { get() { return slotOf(this).ownerDocument } })
          proto.contains = function contains(other) {
            slotOf(this)
            if (other === null || other === undefined) return false
            slotOf(other)
            for (let c = other; c; c = nodeSlots.get(c)?.parent ?? null) {
              if (c === this) return true
            }
            return false
          }
        }
        defineNodeProto(FakeNode.prototype)
        defineNodeProto(IframeNode.prototype)
        brand(env.body, null, 1, env.doc)
        for (const r of roots) brand(r, env.body, 1, env.doc)

        // A throwing descriptor lookup on Node.prototype must not poison the cached constructor.
        let throwProto = true
        function FlakyNode() {}
        Object.defineProperty(FlakyNode.prototype, 'contains', {
          configurable: true,
          get() { if (throwProto) throw new Error('boom'); return FakeNode.prototype.contains },
        })
        Object.defineProperty(FlakyNode.prototype, 'parentNode', Object.getOwnPropertyDescriptor(FakeNode.prototype, 'parentNode'))
        Object.defineProperty(FlakyNode.prototype, 'nodeType', Object.getOwnPropertyDescriptor(FakeNode.prototype, 'nodeType'))
        Object.defineProperty(FlakyNode.prototype, 'ownerDocument', Object.getOwnPropertyDescriptor(FakeNode.prototype, 'ownerDocument'))
        Object.defineProperty(globalThis, 'Node', { value: FlakyNode, configurable: true, writable: true })
        await assert.rejects(() => mount(roots[0], { wasm: '/flaky.wasm' }), /boom/)
        throwProto = false
        await assert.rejects(() => mount(roots[0], { wasm: '/flaky.wasm' }), /already has an active host/)

        Object.defineProperty(globalThis, 'Node', { value: FakeNode, configurable: true, writable: true })
        let readParent = false
        const spoof = { nodeType: 1, get parentNode() { readParent = true; return roots[0] } }
        env.doc.activeElement = null
        const k4 = mkKey('Escape', spoof)
        emitEvent(env.win, 'keydown', k4)
        assert.equal(k4.prevented, false)
        assert.equal(readParent, false)
        await assert.rejects(
          () => mount(spoof, { wasm: '/spoof.wasm' }),
          { name: 'TypeError', message: /mount root must be an Element/ },
        )

        // Unrelated <form> shadowing parentNode, contains, nodeType, and ownerDocument.
        let shadowReads = 0
        const form = new FakeNode(env.body)
        const formInput = new FakeNode(form)
        formInput.tagName = 'INPUT'
        Object.defineProperty(form, 'parentNode', { get() { if (++shadowReads > 3) throw new Error('shadow parentNode loop'); return formInput } })
        Object.defineProperty(form, 'contains', { get() { shadowReads++; return formInput } })
        Object.defineProperty(form, 'nodeType', { get() { shadowReads++; return formInput } })
        Object.defineProperty(form, 'ownerDocument', { get() { shadowReads++; return formInput } })
        env.doc.activeElement = formInput
        const k5 = mkKey('a', formInput)
        emitEvent(env.win, 'keydown', k5)
        assert.equal(k5.prevented, false)
        assert.equal(shadowReads, 0)

        // Same shadowed form nested inside roots[0] still resolves to roots[0] without looping.
        // Give roots[0]'s mock access divs FakeNode.prototype.contains (matching a real browser's
        // native div.contains, which ignores form-control shadowing during post-key sync()).
        const accessDivs = roots[0].children.filter(
          n => n.classList.contains('blood-ui-access') || n.classList.contains('blood-ui-access-overlay'),
        )
        const savedAccessContains = accessDivs.map(n => n.contains)
        for (const n of accessDivs) { brand(n, roots[0]); n.contains = FakeNode.prototype.contains }
        try {
          nodeSlots.get(form).parent = roots[0]
          formInput.tagName = 'DIV'
          const k6 = mkKey('Escape', formInput)
          emitEvent(env.win, 'keydown', k6)
          assert.equal(k6.prevented, true)
          assert.equal(shadowReads, 0)
        } finally {
          accessDivs.forEach((n, i) => { n.contains = savedAccessContains[i] })
        }

        // Mounting a <form> whose own contains/parentNode/nodeType/ownerDocument are shadowed
        // still checks nesting via Node.prototype getters without touching shadowed properties.
        env.doc.activeElement = null
        await assert.rejects(() => mount(form, { wasm: '/nested-form.wasm' }), /nested/)
        const childRoot = env.makeRoot(60, 40)
        Object.setPrototypeOf(childRoot, FakeNode.prototype)
        brand(childRoot, form, 1, env.doc)
        nodeSlots.get(form).parent = env.body
        const hFake = await mount(childRoot, { wasm: mod, backend: 'canvas2d' })
        await assert.rejects(() => mount(form, { wasm: '/ancestor-form.wasm' }), /nested/)
        hFake.destroy()
        assert.equal(shadowReads, 0)

        // Adopted same-origin iframe subtree (outer > mid, retaining IframeNode.prototype)
        // wrapping a main-document inner element rejects nesting in both directions and routes
        // keydown through the intervening foreign node.
        const outer = env.makeRoot(80, 60)
        Object.setPrototypeOf(outer, IframeNode.prototype)
        brand(outer, env.body, 1, env.doc)
        const mid = new IframeNode(outer, 1, env.doc)
        const inner = env.makeRoot(40, 30)
        Object.setPrototypeOf(inner, FakeNode.prototype)
        brand(inner, mid, 1, env.doc)
        assert.equal(outer instanceof FakeNode, false)
        assert.equal(mid instanceof FakeNode, false)
        const hInner = await mount(inner, { wasm: mod, backend: 'canvas2d' })
        await assert.rejects(() => mount(outer, { wasm: '/adopted-outer.wasm' }), /nested/)
        await assert.rejects(() => mount(mid, { wasm: '/adopted-mid.wasm' }), /nested/)
        hInner.destroy()
        const hOuter = await mount(outer, { wasm: mod, backend: 'canvas2d' })
        await assert.rejects(() => mount(inner, { wasm: '/adopted-inner.wasm' }), /nested/)
        await assert.rejects(() => mount(mid, { wasm: '/adopted-mid2.wasm' }), /nested/)
        // Reparent outer under roots[0] (whose listener runs first) so nearestSurface must
        // cross mid and accept mid itself rather than falling back to roots[0]'s inSurface().
        const root0Steps = env.demos[0].fake.calls.steps
        const outerSteps = env.demos.at(-1).fake.calls.steps
        const root0Before = root0Steps.length
        const outerBefore = outerSteps.length
        nodeSlots.get(outer).parent = roots[0]
        try {
          for (const target of [inner, mid]) {
            env.doc.activeElement = target
            const kAdopted = mkKey('Escape', target)
            emitEvent(env.win, 'keydown', kAdopted)
            assert.equal(kAdopted.prevented, true)
          }
        } finally {
          nodeSlots.get(outer).parent = env.body
          env.doc.activeElement = null
        }
        assert.equal(root0Steps.length, root0Before)
        assert.deepEqual(
          outerSteps.slice(outerBefore).filter(s => s.kind === EV.key).map(s => s.a),
          [27, 27],
        )
        hOuter.destroy()
      } finally {
        if (prevNode) Object.defineProperty(globalThis, 'Node', prevNode)
        else delete globalThis.Node
      }
      // Removing globalThis.Node clears cached accessors so plain mock DOM traversal resumes.
      const postChild = env.makeEl('div')
      roots[0].appendChild(postChild)
      env.doc.activeElement = postChild
      const kPost = mkKey('Escape', postChild)
      emitEvent(env.win, 'keydown', kPost)
      assert.equal(kPost.prevented, true)
      for (const h of handles) h.destroy()
    }
    {
      const ID_F = 0x303n, enc = new TextEncoder()
      const env = setupEnv({
        wasmFactory: () => {
          let demo
          demo = makeDemoWasm({
            read_surface_controls(_h, ptr) {
              const b = enc.encode(demo.text)
              new Uint8Array(demo.fake.memory.buffer, ptr, STRIDE.control).fill(0)
              const dv = new DataView(demo.fake.memory.buffer, ptr, STRIDE.control)
              dv.setBigUint64(A11Y.id, ID_F, true)
              dv.setFloat32(A11Y.w, 80, true); dv.setFloat32(A11Y.h, 24, true)
              dv.setUint32(A11Y.valueAt, 0, true); dv.setUint32(A11Y.valueLen, b.length, true)
              dv.setUint8(A11Y.role, ROLE.textField)
              return 1
            },
            read_surface_names(_h, ptr, cap) {
              const b = enc.encode(demo.text), n = Math.min(b.length, cap)
              new Uint8Array(demo.fake.memory.buffer, ptr, n).set(b.subarray(0, n))
              return n
            },
          })
          demo.text = 'abc'; demo.sel = [1, 3]; demo.rev = 2n
          demo.fake.headerState.focus = ID_F
          const origStep = demo.fake.exports.step_surface
          demo.fake.exports.step_surface = (handle, nowNs, kind, mods, a, b, hp) => {
            demo.fake.headerState.focusRev = demo.rev
            const rc = origStep(handle, nowNs, kind, mods, a, b, hp)
            const dv = new DataView(demo.fake.memory.buffer, hp, 128)
            dv.setUint32(HEADER.controls, 1, true)
            dv.setUint32(HEADER.nameBytes, enc.encode(demo.text).length, true)
            dv.setUint32(HEADER.selectionAnchor, demo.sel[0], true)
            dv.setUint32(HEADER.selectionCaret, demo.sel[1], true)
            return rc
          }
          return demo
        },
      })
      const root = env.makeRoot(200, 100)
      const h = await mount(root, { wasm: mod, backend: 'canvas2d' })
      const demo = env.demos[0]
      const inp = root.children.find(n => n.classList.contains('blood-ui-access')).children[0]
      inp.focus()
      assert.equal(inp.value, 'abc')
      const edits0 = demo.fake.calls.edits.length
      h.pause()
      const steps0 = demo.fake.calls.steps.length
      inp.oncompositionstart(); inp.value = 'abX'; inp.selectionStart = 3; inp.selectionEnd = 3
      inp.oncompositionend()
      assert.deepEqual([inp.value, inp.selectionStart, inp.selectionEnd], ['abc', 1, 3])
      inp.value = 'abcd'; inp.selectionStart = 4; inp.selectionEnd = 4
      inp.oninput({ isComposing: false, inputType: 'insertReplacementText' })
      assert.deepEqual([inp.value, inp.selectionStart, inp.selectionEnd], ['abc', 1, 3])
      assert.equal(demo.fake.calls.edits.length, edits0)
      h.resume()
      assert.equal(demo.fake.calls.steps.length, steps0)
      assert.deepEqual([inp.value, inp.selectionStart, inp.selectionEnd], ['abc', 1, 3])

      // Deferred sync queued during composition before pause() is restored on rejected commit.
      inp.oncompositionstart()
      demo.text = 'xyz'; demo.sel = [0, 2]; demo.rev = 5n
      root.clientWidth = 220; env.observers[0].cb()
      h.pause()
      inp.value = 'abZ'; inp.oncompositionend()
      assert.deepEqual([inp.value, inp.selectionStart, inp.selectionEnd], ['xyz', 0, 2])
      assert.equal(demo.fake.calls.edits.length, edits0)
      h.resume()
      inp.value = 'xyz!'; inp.oninput({ isComposing: false })
      assert.equal(demo.fake.calls.edits.length, edits0 + 1)
      assert.equal(demo.fake.calls.edits.at(-1).basis, 5n)
      h.destroy()
    }

    // 5j. start() attaches all 7 classes, removes only added classes on teardown, and keeps announce.
    {
      setG('navigator', {})
      const env = installHostEnv(setG)
      env.surface.classList.add('blood-ui-surface')
      const stop = await start({ wasm: mod })
      assert.equal(typeof stop, 'function')
      assert.equal(typeof stop.announce, 'function')
      assert.equal(env.surface.classList.contains('blood-ui-surface'), true)
      for (const [id, cls] of [
        ['back', 'blood-ui-back'], ['labels', 'blood-ui-labels'], ['access', 'blood-ui-access'],
        ['overlay', 'blood-ui-overlay'], ['overlay-labels', 'blood-ui-overlay-labels'],
        ['access-overlay', 'blood-ui-access-overlay'],
      ]) {
        assert.equal(env.doc.getElementById(id).classList.contains(cls), true, `#${id} missing .${cls}`)
      }
      stop()
      assert.equal(env.surface.classList.contains('blood-ui-surface'), true)
      assert.equal(env.doc.getElementById('back').classList.contains('blood-ui-back'), false)
      assert.equal(env.doc.getElementById('labels').classList.contains('blood-ui-labels'), false)
      assert.equal(env.doc.getElementById('access').classList.contains('blood-ui-access'), false)
      assert.equal(env.doc.getElementById('overlay'), null)
    }
  } finally {
    console.error = origError
    WebAssembly.instantiate = origInst
    for (const k of keys) {
      if (saved[k]) Object.defineProperty(globalThis, k, saved[k])
      else delete globalThis[k]
    }
  }
}

console.log('embed_test: ok (5 groups)')
