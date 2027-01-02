// Shared Wasm and DOM test fixtures for `pkg/ui/web/js/*_test.js` (not copied by `build.sh`).
import assert from 'node:assert/strict'
import { ABI_VERSION, HEADER, STRIDE } from './abi.js'

export function makeFakeWasm(overrides = {}) {
  const memory = new WebAssembly.Memory({ initial: 4 })
  let bump = 256
  const calls = { ctors: 0, allocs: [], frees: [], steps: [], edits: [] }
  let failNextAlloc = false
  const headerState = {
    abi: ABI_VERSION,
    flags: 0,
    quads: 0,
    textBytes: 0,
    surfaces: 0,
    deadlineNs: 0n,
    focus: 0n,
    focusRev: 0n,
    focusValueAt: 0,
    focusValueLen: 0,
  }
  const exports = {
    memory,
    __wasm_call_ctors() { calls.ctors++ },
    open_surface() { return 1n },
    close_surface() { return 1 },
    blood_alloc(len) {
      calls.allocs.push(len)
      if (failNextAlloc) { failNextAlloc = false; return 0 }
      const ptr = (bump + 15) & ~15
      if (ptr + len > memory.buffer.byteLength) return 0
      bump = ptr + len
      return ptr
    },
    blood_free(ptr, len) { calls.frees.push([ptr, len]) },
    step_surface(handle, nowNs, kind, mods, a, b, headerPtr) {
      calls.steps.push({ handle, nowNs, kind, mods, a, b })
      const dv = new DataView(memory.buffer, headerPtr, 128)
      new Uint8Array(memory.buffer, headerPtr, 128).fill(0)
      dv.setUint32(HEADER.abi, headerState.abi, true)
      dv.setUint32(HEADER.flags, headerState.flags, true)
      dv.setUint32(HEADER.quads, headerState.quads, true)
      dv.setUint32(HEADER.textBytes, headerState.textBytes, true)
      dv.setUint32(HEADER.surfaces, headerState.surfaces, true)
      dv.setBigUint64(HEADER.deadlineNs, headerState.deadlineNs, true)
      dv.setBigUint64(HEADER.focus, headerState.focus, true)
      dv.setBigUint64(HEADER.focusRev, headerState.focusRev, true)
      dv.setUint32(HEADER.focusValueAt, headerState.focusValueAt, true)
      dv.setUint32(HEADER.focusValueLen, headerState.focusValueLen, true)
      return 1
    },
    edit_surface(handle, id, nowNs, basis, cmd, anchor, caret, ptr, len) {
      const text = new TextDecoder().decode(new Uint8Array(memory.buffer, ptr, len))
      calls.edits.push({ handle, id, nowNs, basis, cmd, anchor, caret, text })
      return 1
    },
    read_surface_quads(_h, ptr, cap) {
      new Uint8Array(memory.buffer, ptr, headerState.quads * STRIDE.quad).fill(0x5a)
      return Math.min(headerState.quads, cap)
    },
    read_surface_tris: () => 0,
    read_surface_icons: () => 0,
    read_surface_runs: () => 0,
    read_surface_glyphs: () => 0,
    read_surface_strokes: () => 0,
    read_surface_images: () => 0,
    read_surface_clips: () => 0,
    read_surface_text: () => 0,
    read_surface_controls: () => 0,
    read_surface_names: () => 0,
    read_surface_surfaces: () => 0,
    ...overrides,
  }
  return {
    memory,
    exports,
    calls,
    headerState,
    setFailNextAlloc() { failNextAlloc = true },
  }
}

export function makeMockDom({ moveBefore = false, getContext = null } = {}) {
  const byId = new Map()
  const doc = {
    activeElement: null,
    getElementById(id) { return byId.get(id) ?? null },
    createElement(tag) { return makeEl(tag, '') },
  }
  function unregister(node) {
    if (node.id && byId.get(node.id) === node) byId.delete(node.id)
    for (const c of node.children) unregister(c)
  }
  function register(node) {
    if (node.id) byId.set(node.id, node)
    for (const c of node.children) register(c)
  }
  function bubble(start, type, event) {
    for (let cur = start; cur; cur = cur.parentNode) {
      const fns = cur.listeners.get(type)
      if (fns) for (const fn of [...fns]) fn(event)
    }
  }
  function makeEl(tag, id = '') {
    let _id = id
    const children = []
    const classes = new Set()
    const listeners = new Map()
    const node = {
      nodeType: 1,
      tagName: tag.toUpperCase(),
      get id() { return _id },
      set id(v) {
        if (_id && byId.get(_id) === node) byId.delete(_id)
        _id = v
        if (_id && node._inDoc) byId.set(_id, node)
      },
      _inDoc: false,
      get isConnected() { return node._inDoc },
      getRootNode() { let cur = node; while (cur.parentNode) cur = cur.parentNode; return cur },
      ownerDocument: doc,
      parentNode: null,
      children,
      dataset: {},
      attrs: {},
      style: {},
      value: '',
      hidden: false,
      textContent: '',
      disabled: false,
      readOnly: false,
      selectionStart: 0,
      selectionEnd: 0,
      selectionDirection: 'forward',
      scrollLeft: 0,
      focusCalls: 0,
      blurCalls: 0,
      moveBeforeCalls: 0,
      clientWidth: 200,
      clientHeight: 120,
      width: 0,
      height: 0,
      listeners,
      classList: {
        add(c) { classes.add(c) },
        remove(c) { classes.delete(c) },
        contains(c) { return classes.has(c) },
        toggle(c, on) { if (on === undefined) { if (classes.has(c)) classes.delete(c); else classes.add(c) } else if (on) classes.add(c); else classes.delete(c) },
      },
      get firstChild() { return children[0] ?? null },
      get nextSibling() {
        if (!node.parentNode) return null
        const i = node.parentNode.children.indexOf(node)
        return i >= 0 && i + 1 < node.parentNode.children.length ? node.parentNode.children[i + 1] : null
      },
      getAttribute(k) { return Object.prototype.hasOwnProperty.call(node.attrs, k) ? node.attrs[k] : null },
      setAttribute(k, v) { node.attrs[k] = v },
      removeAttribute(k) { delete node.attrs[k] },
      listenerOpts: new Map(),
      addEventListener(type, fn, opts) {
        if (!listeners.has(type)) listeners.set(type, new Set())
        listeners.get(type).add(fn)
        node.listenerOpts.set(fn, opts)
      },
      removeEventListener(type, fn) { listeners.get(type)?.delete(fn) },
      contains(target) {
        let cur = target
        while (cur) {
          if (cur === node) return true
          cur = cur.parentNode
        }
        return false
      },
      insertBefore(child, ref) {
        if (ref !== null && ref.parentNode !== node) throw new Error('NotFoundError: ref is not a child')
        if (ref === child) return child
        const prevParent = child.parentNode
        const wasActive = !!prevParent && doc.activeElement === child
        if (prevParent) {
          const old = prevParent.children.indexOf(child)
          if (old >= 0) prevParent.children.splice(old, 1)
          child.parentNode = null
        }
        if (wasActive) {
          doc.activeElement = null
          child.selectionStart = 0
          child.selectionEnd = 0
          child.scrollLeft = 0
          child.blurCalls++
          child.onblur?.({ target: child })
          bubble(prevParent, 'focusout', { target: child, relatedTarget: null })
        }
        child.parentNode = node
        const i = ref ? children.indexOf(ref) : children.length
        children.splice(i, 0, child)
        if (node._inDoc) {
          const mark = n => { n._inDoc = true; for (const c of n.children) mark(c) }
          mark(child)
          register(child)
        }
        return child
      },
      appendChild(child) { return node.insertBefore(child, null) },
      remove() {
        if (node.parentNode) {
          const i = node.parentNode.children.indexOf(node)
          if (i >= 0) node.parentNode.children.splice(i, 1)
          node.parentNode = null
        }
        if (node._inDoc) {
          unregister(node)
          const unmark = n => { n._inDoc = false; for (const c of n.children) unmark(c) }
          unmark(node)
        }
      },
      cloneNode() {
        const copy = makeEl(tag, _id)
        copy.attrs = { ...node.attrs }
        copy.style = { ...node.style }
        for (const c of classes) copy.classList.add(c)
        return copy
      },
      replaceWith(other) {
        const p = node.parentNode
        if (!p) return
        const i = p.children.indexOf(node)
        if (i < 0) return
        node.remove()
        p.insertBefore(other, p.children[i] ?? null)
      },
      querySelectorAll(sel) {
        const want = sel.toUpperCase()
        const out = []
        const walk = n => { for (const c of n.children) { if (c.tagName === want) out.push(c); walk(c) } }
        walk(node)
        return out
      },
      focus() {
        node.focusCalls++
        const prev = doc.activeElement
        doc.activeElement = node
        if (prev && prev !== node) {
          prev.blurCalls++
          prev.onblur?.({ target: prev })
          bubble(prev.parentNode, 'focusout', { target: prev, relatedTarget: node })
        }
        node.onfocus?.({ target: node })
        node.onselectionchange?.({ target: node })
      },
      setSelectionRange(a, z, d) { node.selectionStart = a; node.selectionEnd = z; node.selectionDirection = d },
      getContext(kind) {
        if (getContext) return getContext(node, kind)
        assert.equal(kind, '2d')
        return {
          setTransform() {}, clearRect() {}, save() {}, restore() {},
          beginPath() {}, rect() {}, roundRect() {}, clip() {}, fill() {}, stroke() {}, fillText() {},
        }
      },
    }
    if (moveBefore) {
      node.moveBefore = (child, ref) => {
        if (!child.parentNode) throw new Error('NotFoundError: child has no parent')
        if (ref !== null && ref.parentNode !== node) throw new Error('NotFoundError: ref is not a child')
        if (ref === child) return child
        node.moveBeforeCalls++
        const old = child.parentNode.children.indexOf(child)
        if (old >= 0) child.parentNode.children.splice(old, 1)
        child.parentNode = node
        const i = ref ? children.indexOf(ref) : children.length
        children.splice(i, 0, child)
        return child
      }
    }
    return node
  }
  const root = makeEl('div', 'root')
  root._inDoc = true
  register(root)
  return { doc, root, makeEl }
}

export function emitEvent(target, type, event) {
  const fns = target.listeners.get(type)
  if (fns) for (const fn of [...fns]) fn(event)
}
