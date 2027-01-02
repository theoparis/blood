# Runtime and standard library defaults

> [!WARNING]
> **Blood's cryptography (`std.crypto` and BLAKE3 in `std.hash`) and TLS are early pre-alpha and unaudited. Do not use them in production.** Their APIs will change.

What Blood picks, its cost, and how to change it.

| Area | Default | What it costs | Change it |
|---|---|---|---|
| [Maps](#maps) | Fast hash, no random seed | Chosen keys can make lookups slow | `std.SecureMap` |
| [Memory](#memory) | Per-thread freed-memory cache | Process stays bigger after a burst | `BLOOD_RT_NOCACHE=1` (debug) |
| [CPU](#cpu) | AVX2 (x86-64), M1 (Mac) | Won't start on older CPUs | `BLOOD_CPU=generic` |
| [macOS version](#macos-version) | 15.0 or newer | Won't start on older systems | `MACOSX_DEPLOYMENT_TARGET=14.4` |
| [Budgets](#budgets) | Compile-time: 50M steps, 1M allocs, 64 MiB, 4,096 nested calls | Over-limit run refused | `@budget` (steps/allocs) |
| [What a package may do](#what-a-package-may-do) | Fetched packages get no access or C calls | Grant access by hand | `Dep { caps, allow_ffi }`, `Grant` |
| [TLS](#tls) | TLS 1.3, `Strict` | No revocation checks | Not for production |
| [Standard library](#the-prebuilt-standard-library) | Prebuilt copy in `blood` | None (skips `std` rebuild) | `BLOOD_STD_STORE` |

## Maps

`std.Map`, `std.Set` and `std.OrderedMap` hash with no random seed. That makes them fast, gives the same
order on every run, and lets them work at compile time. Someone choosing colliding keys can make
every lookup scan the map.

**Don't put untrusted keys in them.** Use `std.SecureMap<K, V>` (or `<T, ()>` for a set), which
uses SipHash-1-3 with a random key (`needs { std.sys.Random }`). In `caps: []` code, prefer
`std.BTreeMap`/`std.BTreeSet` over a fixed-key `with_key(key)` (tests and compile-time code only).

`pkg/http` never maps request headers. It scans them and limits the count: 32
for HTTP/1.1, unless you raise `Config.max_headers`.

## Memory

Blood has no garbage collector and no hidden reference counts. Only types made for sharing, such as
`Shared`, `Channel` and `Sink`, count references. A `str` of up to 23 bytes needs no allocation.

Each thread reuses small freed blocks:

- **Blocks up to 4 KiB** go on free lists that hold at most about 202 KiB per thread.
- **32- and 64-byte blocks** come from 16 KiB slabs. After a burst, an ordinary thread keeps up to a
  quarter of its peak, within 4 to 64 MiB. A pool worker keeps 512 KiB between batches and 128 KiB when
  idle.
- **Larger blocks** go to the system allocator; a thread returns all when it exits.

Three switches find memory bugs (`BLOOD_RT_` prefix):

| Set | Effect |
|---|---|
| `BLOOD_RT_SCRUB=1` | Fills freed memory with `0xDD` and checks it before reuse |
| `BLOOD_RT_NOCACHE=1` | System allocator (`leaks`/Instruments; `--asan` implies it on Linux/macOS); 64-bit Linux KDF scratch >=128 KiB may still use `mmap` |
| `BLOOD_RT_GUARD=1` | Puts allocations next to guard pages |

Apple apps (incl. simulators, Mac Catalyst) skip these switches; ASan detection stays on,
and `BLOOD_THREADS` is read only on single-threaded startup.

## CPU

| Target | Builds for |
|---|---|
| x86-64 | `x86-64-v3`: AVX2, so Intel Haswell, AMD Zen or newer |
| Linux arm64 | `armv8.2-a` with dot product and LSE atomics |
| Windows arm64 | `armv8-a` with LSE atomics and crypto |
| Macs with Apple silicon and simulators | `apple-m1` |
| iPhone and other Apple devices | `apple-a7` IR/LTO floor; no `-mcpu` |
| WebAssembly | 128-bit SIMD, bulk memory, mutable globals, sign extension and saturating conversions |

Override with `BLOOD_CPU`:

- `BLOOD_CPU=generic` omits the optional CPU flag on every target, including `-msimd128` on WebAssembly
  (keeping the other four features above; SIMD lowers without `simd128`). `BLOOD_CPU=no-simd128` also
  passes `-mno-simd128` to LLVM.
- `BLOOD_CPU=x86-64-v4` names another CPU (enables AVX-512).
- Values starting with `-` (such as `-march=armv8-a+crypto`) pass straight to Clang.

Cross-architecture builds ignore `BLOOD_CPU`, except `generic` and WebAssembly features like `no-simd128`.

Some hashing and encryption code (such as SHA-256, AES-GCM and CRC-32) checks for CPU instructions at run
time and uses them if present. On x86-64, `BLOOD_CPU=-mno-sha`, `-mno-aes` or `-mno-pclmul` (and
`BLOOD_CPU=native` without SHA) drop the matching helpers and checks; because `-mno-*` replaces
`-march=x86-64-v3`, `-mno-sha` picks scalar SHA-256, while `native` on an AVX2 CPU without SHA uses direct
AVX2.

`blood test` runs unoptimized and `blood test --release` optimized; both share the CPU target without
reusing each other's results.

## macOS version

Programs built for macOS need 15.0 or newer. `MACOSX_DEPLOYMENT_TARGET` accepts `14.4`, `14.5.1` or `16`;
values below 14.4 or unreadable ones keep the default. Builds for iOS and other Apple systems ignore it.

## Budgets

`@budget(max_steps: .., max_heap_allocs: .., max_buffer_copies: ..)` limits a `fn` or `const` (not
`test`).

- **Compile time:** defaults above; caps are 500M steps and 10M allocs. The 64 MiB cumulative VM
  byte cap and 4,096 nested calls (`host_depth_limit`) are fixed (`@budget` cannot raise them).
- **Run time:** going over traps with `step_budget_exceeded`, `heap_budget_exceeded` or
  `buffer_copy_budget_exceeded` on executed paths. `provide { std.mem.Arena }` memory is uncounted.
  Native `max_steps` skips `std` runtime, sync and task internals (not callbacks); the VM counts
  them.

Budgets can block inlining; use a small private `fn`.

## What a package may do

To limit what a workspace package can `provide` or grant and its `main` can need, set `caps` in its
`package.blood`. Without it there's no limit. Callers can pass more: `needs { std.sys.Env }` works
with `caps: []`. Tests also get `test_caps`.

A package you fetch gets nothing until you grant it:

- **Direct dependency:** `Dep { caps: [...] }` is all it gets. Its own manifest can only ask for less.
- **Transitive dependency:** the root manifest needs a `Grant` naming the chain and source, e.g.
  `Grant { via: ["http", "tls"], source: .Blood, caps: [.Fs] }`. Only root grants count. A new chain, source, or
  wider request needs a new grant.
- **C code:** `allow_ffi: true` on the `Dep` or `Grant`. This runs **trusted native code** with all of
  your program's rights. It isn't a sandbox. `ffi.symbols` lists what the package links, so read it first.
- **C callbacks:** a fetched package may define `@export` or `@c_fn` functions only if you list each
  exact name in `allow_callbacks`.

`package.lock` pins every fetched package's contents. Blood verifies and reads them directly from
the read-only per-user package cache (`~/.cache/blood/v1/pkgs`,
`%LOCALAPPDATA%\blood\cache\v1\pkgs` on Windows) without copying into the checkout, and
refuses any entry not matching the lock.

### Using a dependency's C service

The root package can `provide` a direct dependency's C service without an `ffi` block if granted `allow_ffi: true` (e.g. `provide { ui.WindowHost }`).

Write it directly in the root `main` or a test body (not a helper, closure, or forked task). It excludes:

- `std.os.Libc`, `std.Unsafe` or C functions the root declares itself
- a service marked `@indirect`
- `test_deps`, transitive dependencies (even with a `Grant`), or non-root packages

Those need an `ffi` block. In a local package with an `ffi` block, direct `std.ffi.CFn` calls
require `std.Unsafe` and do not need `"@indirect"` in `ffi.symbols` (fetched packages cannot hold
`std.Unsafe`). `@indirect` `extern service` declarations still require exact `"@indirect"` in
`ffi.symbols` (not matched by `*`).

## TLS

`pkg/tls` and `pkg/tls/io` are unaudited pure-Blood TLS 1.3 and X.509 (no TLS 1.2, no revocation checks); see [`pkg/tls/README.md`](../pkg/tls/README.md) and [security policy](../.github/SECURITY.md).
Clients default to `tls.VerifyPolicy.Strict` (no env var). Opt-in `DangerAcceptInvalidCerts` bypasses only anchor, name, and validity faults (in `PeerInfo.unverified_fault`), keeping denials, parsing, and handshake checks.

## The prebuilt standard library

`blood` ships a prebuilt `std-store`. With local `std/package.blood`, commands stage `std/`, except
POSIX writable-store non-`std` `build`/`run` on a cold or backed private cursor matching `std/`.
`BLOOD_STD_STORE=DIR` picks another copy; `0` stays local here and loads no `std` elsewhere (where
unreadable `DIR` fails). Unset to restore.
