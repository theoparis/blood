# Blood style and naming

Status: normative

Owner of Blood style, layout, naming. See [`language.md`](../skills/blood/references/language.md) (syntax, ownership, layers), [`traps.md`](../skills/blood/references/traps.md) (refusals), [`invariants.md`](invariants.md) (architecture, owners, PR checklist), [`blood-defaults.md`](blood-defaults.md) (defaults, trust), [`guide/ui.md`](guide/ui.md) (UI/TUI).

> (target) marks a locked direction not yet shipped everywhere; call live APIs until migrated (`blood map`).

## 1. Core principles and surface

Domain vocabulary is open (`Handshake`, `Glyph`, `Invoice`); operation vocabulary is closed.

1. **The path is the first word.** `csv.parse_row`, `sql.Error`, `tls.io.Handshake.client`; never repeat the namespace.
2. **The verb predicts ownership.** Dot calls hide receiver `mut`/`move`; the verb signals borrow, copy, mutate, or consume ([exceptions](#lifecycle-and-resources)).
3. **The signature declares failure and effects.** `fails`/`needs` carry them; never `_exn`, `_async`, `io_`, or generic `try_`.
4. **Name only the difference.** Shortest name is default (`Vec.remove` keeps order, `swap_remove` O(1); `Map`/`Set.remove` swaps in O(1), `shift_remove` keeps order). See [Modifier word order](#modifier-word-order).
5. **Full words by default.** Spell out `width`, `height`, `foreground`, `background`, `padding`, `Context`, `Options`, `Config`, `capacity()` (target), `Error`. Keep only ubiquitous short forms (`id`, `len`, `fd`, `url`, `gpu`, `svg`, `--json`). Never `Opts`, `Cfg`, `Ctx`, `*Ctrl`, `*Err`, or public `_fast`.

### Surface and design rules

- **Canonical spellings:** no trailing `;`, `s.len()`, `.Some(x)`, `key: value` attrs; omit empty `from {}` when default (keep when stricter, e.g. callbacks barring returned captures); non-empty `from { a, b }` is optional when inferable, required when ambiguous/non-default. Legacy `namespace foo;`, `.len`, `Option.Some { value: x }`, `@target(os = "...")` still parse; `@budget(max_steps = ...)` is rejected (`old_syntax`).
- **Patterns and `catch`:** leading-dot variants in `match`, `is`, `let ... else` when typed; match closed enums exhaustively (no `_ =>`). Omit `{ .. }` when binding zero fields (`.Check | .Load`, `.Query { cmd: .Defs }`); keep `..` on partial matches (`.Note { score, .. }`); consuming matches refuse dropping `linear` payloads. Single fallible call: `f() catch { ... }` (`try { ... } catch` for blocks, `try f()` for 1-error `Result`, `f() ?? v` for defaults); best-effort unit discard: `f() ?? ()`, not `let _ = try f()`. `catch` arms name the error type (`e: E`, `_: E`, `E.NotFound`, `E { .. }`), never bare enum/leading-dot. `is` binds tighter than `??`: `(a ?? .None) is .Some`.
- **Callables:** `A -> B` for borrowed, non-escaping callbacks (never store capturing closures); `fn(A) -> B` for capture-free code pointers; brace closures (`{ x => ... }`, `retry() { ... }`, `{ => ... }`).
- **Derive and table-drive:** prefer `@derive(Eq, Hash, Ord, Show, bind.Pack)` (sole binary codec) and `@deriver(f)` + `quote { .. }`. Put data in `const` `[T]`/`[T; N]`, not `Vec<T>`/`buf<T>` (target: retire once static `const` origins land; `str` literals stay). Byte codecs live in `compiler/codec/`.
- **Illegal states unrepresentable:** `@derive(Copy)` enums over `bool` mode params (not `-> bool`); `Copy` `<= 64` B on structs/enums. Flat-arena graphs (one `Vec`/node kind, no `Vec<Self>`, one `Ordinal` ID wrapping `priv raw: u32`, e.g. `TyId`, `LocalId`); back sentinel-free IDs with `std.NonZeroU64`/`std.NonMaxU32` to keep `Option<Id>` size. Use `blood.Hash` (not `[u8; 32]`/hex), opaque proofs (`Planned.of`), `priv` fields + validating constructors (`Timebase.new`), and refined types (`std.text.Ascii`). Today refined `T(x)` traps on invalid input, derived `T.check(x)` -> `Option<T>` (except refined `str`); (target) `T(lit)` is compile-time-proved only (no trap) and `T.new(x) -> Option<T>` replaces `T.check(x)` (`std.NonZeroU64.new`).
- **Data shape and bulk work:** `Option<T>` over sentinels (`MAX`, `0`, `""`), rows over parallel `Vec`s, enum-indexed rows, defaulted `pub`-field records. Read-only sequence params take `[T]`, `[u8]`, or `str` (not `Vec<T>`/`Bytes`, unless needing `Vec`-only ops or a default). Own bytes as `Vec<u8>`; (target) fold `std.bytes.Bytes` into `Vec<u8>`. Pass context down, facts up (no mutable restore stacks). Prefer bulk/borrowing ops (`push_bytes`, `append_move`, `std.hash.blake3_derive_key`, `blood_core.digest` for compiler caches, `@derive(Ord)` + `sort_by`, `match move x`, `m.get_view_str`). Split big fns by arm family, not line caps.
- **Effects at the edges:** pure transforms; I/O behind services wired via `provide` at entry/test. All 16 `std.sys` host services declare explicit `default` layers, no implicit machine fallback ([`entry_needs.blood`](../compiler/query/stage/entry_needs.blood)). Closed failure sets; fail closed naming `Feature` (never `Feature.Other`) via `blood.check.gap(at, feature)`. Tests infer failure rows; `main` uses `?` unless a CLI needs custom diagnostics.
- **Thread-pinning:** `@interior_mut` is `std`/compiler-only (apps: `std.sync`). Thread-pinned types (neither `Portable` nor `Shareable`) embed `priv _pin: std.Pinned` today; (target) `@thread_pinned` on `struct`/`enum` (retires `std.Pinned`; `@repr(transparent)` stays 1-field; `@crossing(...)` stays `std`/compiler-only, plus `opaque_shared` for FFI plain-scalar fields).
- **Inlining and budgets:** see [`guide/perf.md`](guide/perf.md) (`@inline(never)` keeps `align 64` without `cold`; `@intrinsic` allows `@inline`, refuses `@cold`/`@inline(never)`/`@target_feature`). Put runtime `@budget(max_heap_allocs: 0)`/`max_buffer_copies: 0` on a `priv` test helper so prod leaves stay inlinable.
- **Docs and tests:** `///` only for contracts omitted by the signature (invariant, unit, range, ownership, ordering); keep `//` inside items across write-back. Sentence test titles (`test "a body edit keeps the sig hash"`), one `assert`/fact, real data, defaults before test literals.

### Tuned kernels

When a hand-tuned technique obscures an op (not SIMD/`@overflow(wrap)` alone), put 3 `//` lines above `namespace` (after any license):

```text
// Kernel: unescape_into uses SIMD to copy runs of non-quote bytes at once.
// Reference: pkg/csv/csv_tests.blood#ref_unescape
// Test: pkg/csv/csv_tests.blood#SIMD unescape_into matches scalar reference across short fields, lone quotes, and high bytes
```

`Reference` is `path#symbol` (test file OK); `Test` is the exact title comparing both on identical inputs. Verify it survives store projection (can drop comments above `namespace`).

## 2. Packages, folders, and visibility

| Item | Rule | Example |
|---|---|---|
| Library / child package | `snake_case`, flat root (no `src/`); child has own `package.blood` | `noise/`, `tls/io/` -> `tls.io` |
| Plain subfolder | No `package.blood`; parent `namespace` today (target: folder = namespace) | `tls/x509/` (`tls`; (target) `tls.x509`) |
| Source / test file | `snake_case`, no required entry file (name by contents; `lib.blood` only with no main type; `foo.blood` facade beside `foo/` today, (target) `foo/lib.blood` for 1-file sub-ns); sibling plural `*_tests.blood`, no inline `test` in multi-file pkgs (single-file scripts OK; (target) enforced) | `basis.blood`, `basis_tests.blood` |
| Apps and tools | `kebab-case` dir and pkg name | `apps/blood-loc` (`blood_loc.main`) |
| Types, variants / fns, fields / consts | `UpperCamel` / `snake_case` / `SCREAMING_SNAKE_CASE` | `Handshake`, `read_exact`, `MAX_DEPTH` |

- **Package nesting:** dot-chain when clearer (`family.member`, `media.codec.*`); no hard dot cap; without imports, 2 segments usually fit best. Put a leaf `package.blood` at capability, FFI, optional-dep, architecture-wall, or format/codec/driver boundaries (`ui.desktop`, `sql.pg`, `tls.io`, `http.tls`, `audio.sfx`) to isolate rebuilds/privacy. No grab-bags (`util.*`, `misc.*`, `common.*`). Only app-facing libs live in `pkg/`; compiler-only (`blood_core`, planned move from `pkg/core`) belong in `compiler/`.
- **Package-name caveats:** local segments start with ASCII letter/`_`, never bare `_` or a Windows device name ([`pkg_name_fault`](../compiler/drive_core/workspace/pkg_name.blood)). Fetched ([`locked_cache.blood`](../compiler/drive_core/workspace/locked_cache.blood)): `pkg_external_name_refusal` requires `[a-z][a-z0-9_]*` and head outside `PKG_BUILTIN_HEADS`; `pkg_locked_names_ok` allows `foo.bar` under `foo` only with one shared non-empty repo URL. [`bind.blood`](../compiler/ingest/bind.blood): `local_taken_ns_match` rejects fetched/local overlap both ways (`foo` vs `foo.bar`; rootless siblings `video.av1`/`video.h264` OK); `external_head_clash_match` rejects a non-fn item in another pkg matching a fetched pkg's head.
- **Internal splits:** fold 3+ `x_*` files into plain `x/`; no `util/`, `misc/`, `helpers/`, `common/`, or `foo/foo.blood`. No max files/folder; split for mixed concepts or merge hotspots, not counts.
- **Folder = namespace (target):** `<pkg_root>/a/b/*.blood` -> `<pkg_ns>.a.b` (never file = namespace; no `pub use` yet; 1-file sub-ns in `foo/lib.blood`, no loose `foo.blood`). Keep `pub` types/thin facades in the folder callers type (`std.Vec` in `std/`, `tls.Cert` in `pkg/tls/`), real sub-APIs in subfolders (`std.json`, `tls.io`), helpers in subfolders or `internal/` as bare package-private code (one canonical name/folder per def). No new mixed-ns folders/multi-ns files; `blood rewrite` migrates unambiguous moves and fails loudly on ambiguous ones.
- **`internal/` packages vs `<pkg>.internal`:** distinct. Today `Dep` edges into `internal/` or `<dir>/internal/*` are refused outside the owning repo/`<dir>` subtree ([`pkg_internal_refusal`](../compiler/drive_core/workspace/discover.blood)). In one pkg, `pub` helpers shared across child namespaces or tooling (codegen, external fuzz) live in plain `internal/` as `namespace <pkg>.internal` (`cli.internal`, `http.internal`; no `std.internal` grab-bag), no stability promise (target: enforced by pkg/manifest identity, no new keyword, blocking outside pkgs).

### Visibility

- **Live today:** bare items still parse as public. Mark exports and exported `pub struct` fields `pub`, hidden ones `priv`; check callers before dropping `priv` (affects lookup). `priv fn Type.method` is file-local today; share cross-file helpers in one `namespace` as free `priv fn`s (or `pub fn Type.method` on a `priv` type).
- **Planned (target):** only `pub` (drop `priv`, no `private[pkg]`), plus `@sealed` for traits/services and structs (blocks child-folder access); mark `pub` exports first, refuse bare for 1 release, then flip bare to private. Bare top-level items (incl. `fn Type.method`) become package-private (same `package.blood`, not file-local). Bare struct fields seal to `(package, namespace)` for construction, writes, destructuring, `mut`, with child-to-parent home access (`p.worker`/`p.cache` access `p`'s, not each other's; `p` has none to a child's; outside pkgs have none). Plain reads stay package-wide; `pub` fields on bare structs stay package-accessible. `pub` in `<pkg>.internal` covers only the owning pkg subtree; `std.rt` stays sealed by realm and exact [`privacy_at_home`](../compiler/resolve/privacy.blood).
- **Lookup and sealing** ([`language.md`](../skills/blood/references/language.md#visibility)): one owner per qualified name/pkg; `pub` names are globally unique. Siblings in `namespace p` call `priv fn helper` as `helper()`; `p.helper()` prefers a cross-pkg `pub` export (else declaring-file only). `priv fn Box.secret` is file-local. `priv` field build/write/destructure/`mut` stay in `(pkg, p)` (incl. companions; not child `p.sub`); plain reads stay in-pkg (vouched `std` and compiler share reads; built-in collections, structured concurrency, linear sync cleanup require vouched `std`). `arena[id]` follows `id.raw` (use `Arena.at_view`/`set_at` for opaque `Ordinal` IDs). Dotted test titles keep the file's ns and home ([`declared_binding`](../compiler/syntax/surface.blood)). A non-generated trait's own primary `@deriver` (every hop non-generated, exact `(pkg, ns, realm)` home, cone only in `pkg` or vouched `std`) may emit its `priv fn` ops for outside types (companion, sibling-trait, third-party derivers may not); those ops stay uncallable outside the trait's home.

### No file-scope prefixes

No 2-4 letter file-scope prefixes (`osw_`, `osh_`, `ohx_`). Put ops on their type (`EventHub.publish(hub, ev)`); keep free fns short (`core.version()`). Today `app.worker` cannot call `app`'s free `priv fn` or get home access to `app`'s `priv` fields (plain reads work); keep internal splits in the parent `namespace` with clear free `priv fn`s (no dummy owners).

## 3. Types, errors, companions, and derives

Drop redundant prefixes, not exact nouns: `noise.Basis`, `tls.Error`, `csv.parse_row`, `tls.io.Handshake.client` (not `hs_client`), `image.Image` (not `image.Value`), `html.Html` + `raw_trusted` (not `SafeHtml`).

- **Errors:** `Error` (pkg contract, `sql.Error`), `Owner.Error` (one type), `FooError` (ownerless secondary op, `toml.EditError`); never `*Err` (`.Err` is `Result`-only). Variants name the condition (`.Closed`, `.Timeout`, `.InvalidHeader`, not `.ClosedError`). Flat `enum Error` without shared metadata; else `struct Error` with `kind: Error.Kind` then applicable `at`, `line`, `column`, `message`, unifying `ErrorKind`/codec `Fault` (target). Error prose fields are `message: str` (target for existing; not `msg`/`detail`/`why`/`what`/`text`; `reason` only for typed enums/wire fields). Render via `impl Show` (`"$e"`; `.message()` may delegate; no new `.describe()` or free `*_error_text`). Raise `fails { Error }`; no `Result<T, str>` on `pub fn` (target for existing); `Result<T, E>` only for stored outcomes or unconsumed `move item: T` (`try_send`). List pass-through `std.sys.IoError` in `fails` (rows `<= 3`); wrap as `Error.Io` only at a single-error boundary.

### Companion names

Name a one-type-owned decl `Owner.Companion` (one dot), never concatenated (`OwnerError`, `ParticleSoAView`). Case distinguishes `http.Client.Request` (under `Client`) from `http.client.Request` (child ns/pkg).

- Applies to `struct`, `enum`, `layer`, companion `service` (`std.sys.Signals.TestControl`), and `trait` owners (live: `fn Trait.helper<I: Trait>`; (target) `{Trait}.Attrs`). E.g. `Tree.Iter<T>`, `Error.Kind`, `Query.Builder`.
- Refinements may carry constructor/helper fns (`std.NonMaxU32.new`), test/capture layers helper fns (`std.sys.Signals.Test.inject`); neither refinements nor layers own companion types; fns own no companions. No dummy owners to group unrelated names.
- Package contracts (`sql.Error`, `csv.Options`, `http.Config`) and typed IDs (`TyId`, `ArgId`, `DefId`, `NodeId`) stay bare. Never reuse an owner's variant name (`Owner.Variant`; shadows qualified lookup).
- **Generated companions:** `@deriver` outputs of kind `fn`, `struct`, `enum`, `layer`, and `impl` may use `{T}.Companion` (`const` stays single-segment; `service` is a valid target with `{op}`, not an output kind). Live: `sql.Table` -> `User.Cols`, `sql.Params` -> `PairParams.Slots`, `http.Api` -> `ApiTodos.Http.{Routes,Route,Url,Loopback}` (derive target stays owner), `std.SoA` -> `Particle.SoA` (plus `.View`, `.Ref`, `.Iter`).

### Service and layer names

One-service pkgs keep the exact noun (`tls.Tls`, `gpu.Gpu`, `blas.Blas`, `sql.sqlite.Sqlite`, `sql.pg.Pg`); never `*.Provider`, `*.Backend`, or `*Service` (`service Fs`, not `FsService`). Use a role noun only when sharper (`http.Client`, `sql.Db`, `lua.Host`). Layers are `Service.Impl` (`UpperCamel`; wrappers `S.Wrap`): `std.sys.Clock.Fixed`, `std.sys.Stdio.Null`, `std.sys.Dns.Memory`, `http.Client.Stub`. Single-primary-service pkgs prefer flat `Impl` (`tls.Unaudited`, not `tls.Tls.Unaudited`; `blas.Ref`); dedicated backend pkgs (own `package.blood`, FFI/optional-dep) use flat `Impl` (`blas.cblas.Live`, not `blas.Cblas`; `http.tls.Live`; `sql.sqlite.Memory`); keep `Service.Impl` if clearer (`lua.Host.Null`). Suffixes: `.Live` (real), `.Memory`, `.None` (no-op default), `.Denied` (refuses, `std.sys.Caps.Denied`), `.TestControl` (test hook), `.Fixed`, `.Test`, `.Sim`, `.Null`, `.Empty`, `.Stub`, `.Retry`. Composite `layer Name = { ... }` (`std.sys.Host`) groups layers; provide a single-service layer bare.

### Derive and attribute naming

`@derive` is the sole AST extension point (no inline macros; (target, gated on spike) lazy args use a `fn`-only, at-most-once `@lazy` param attr, not `*_with` twins). (target) for `@derive`/`service` DSLs (migrate without shims):

- **Tag casing:** `UpperCamel` for the derived trait (`@std.Json`, `@sql.Table`, `@cli.Command`, `@http.Api`, `@mcp.Api`) and format-only derives with no separate part (`@std.Name`, `@http.Query`). Lowercase `snake_case` for verb, member, and param tags (`@http.get`, `@http.header`, `@mcp.tool`, `@sql.column`, `@cli.arg`, `@config.key`).
- **Shared keys:** `name:` (first positional when unambiguous: `@sql.Table("users")`), `case:`/`field_case:` (`.CamelCase`, replacing `rename_all*`), `description:` (defaults to `///`, replacing `help`/`about`/`summary`), `alias:`, `skip`, bare bools, bare `@std.Default` on enum variants; keep `short:`/`long:` and `env:`.
- **Schemas and stacking:** schema structs are `{Trait}.Attrs` (replacing `<Trait>Attrs`/`std.json.Attrs`). Nest protocol derives under `{T}.{Protocol}.*` with emitted `struct {T}.{Protocol} {}` preserving `priv` (`Todos.Http.{Client,Routes,Route,Url,handle,contract}`, `Todos.Mcp.*`).

## 4. Operation vocabulary

### Ownership and conversion

| Form | Promise | Example |
|---|---|---|
| `as_*` / `as_*_mut` | Borrow -> view (O(1), no alloc, infallible) / `mut` view | `body.as_bytes()`, `buf.as_slice_mut()` (target) |
| `to_*` | Borrow -> owned value; may copy/allocate | `buf.to_str()?` |
| `into_*` | Move -> owned value; reuses storage | `buf.into_str()?` |
| `from_*` | Construct from typed inputs; may validate (`from_raw` pairs with `.raw()`, or `into_raw` by `move`; never `to_raw`) | `Packet.from_parts(h, body)` |
| `of_*` | Forbidden (target); use `from_*` | `Color.from_rgb(r, g, b)` |
| `parse` / `format` | Text grammar <-> value | `csv.parse_row`, `date.format` |
| `decode` / `encode` | Encoded bytes <-> value (`pack`/`unpack` reserved for `bind.Pack`) | `image.decode`, `image.png.encode` |
| `clone` / `cloned` / `to_owned` | Exact-type copy / own inner view of `Option<view T>` or iter (target) / own a view | `xs.clone()`, `m.get(k).cloned()`, `part.to_owned()` |

Expose `as_*` alone when borrowing is free (chain `.to_owned()`); `to_*` only to copy/validate/unescape (`Bytes`/`Vec<u8>.into_str()?` drops reserved storage on `""`). `to_*`/`into_*`/`from_*` may declare `fails` (no `try_from_*`); return `Result` to keep input on failed consuming conversion. No `_view`/`_cloned`/`_owned` (target); today `*_view` borrows a view/`[T]`, checked via `@budget(max_heap_allocs: 0)` in a test helper.

### Mutation, transformation, and removal

Imperatives mutate in place; participles return transformed values; `with_*` returns a configured `Self`. Never silently clone (today `let r = xs.clone()`, then `r.sort()`; (target) `xs.clone().sorted()`).

| In place (`mut self`) | Returns a value |
|---|---|
| `sort()`, `reverse()` | `sorted()` (target), `reversed()` (target) |
| `trim()` (target), `dedup()` | `trimmed()` (target), `deduped()` (target) |
| `push(x)` / `append_move(move xs)` | `with_item(x)` on builder (target) / `concat(a, b)` |
| `set_timeout(t)` | `with_timeout(t)` |

- **Fluent `with_*` and getters:** `with_*` borrows on `Copy`, takes `move` on owners (`std.perf.BenchSample.with_hw(move s, hw)`). Prefer `..base` for 1-field edits, plain records when simpler, `mut` in loops (not `x = x.with_*`). Scoped calls (`kv.KvDb.with_tx`) and constructors (`Vec.with_capacity`) are not config steps. Getters are bare nouns (`timeout()`, not `get_timeout()`).
- **Removal and reset:** `take` (empties slot), `pop` (end element), `remove(k)` (keyed/indexed), `drain` (yields, keeps capacity), `clear` (drops contents, keeps capacity/config), `reset` (initial operational state), `wipe` (zeroes and consumes secret). `insert` for keyed/positional insertion; reserve `add` for arithmetic. Never silently discard linear elements.

### Lifecycle and resources

Every linear handle has a named acquire and a consuming terminal op discharging ownership even on failure (or returning the live handle).

| Kind | Acquire | Use / advance | Complete / release |
|---|---|---|---|
| Pure value | `T {}`, `T.ZERO`, `new`, `empty`, `from_*` | methods | drop after last use |
| Builder / hasher / codec | `builder`, `new` | `set_*`, `with_*` / `feed`, `step` (`std.crypto`: `update`) | `finish` (`cbor.Encoder.finish`) |
| File, store / client conn | `open` / `connect` | `read`, `write`, `flush` / `send`, `recv` | `close`, `abort` / `close` |
| Server / component | `bind`, `listen` / `start` | `accept` / ops | `shutdown` / `stop`, `shutdown` |
| Lease, lock / secret | `acquire` / `generate`, `from_*` | borrowed / restricted | `release` / `wipe` |
| Transaction / cache | `begin` / `new` | `query`, `exec` / `get`, `insert`, `evict` | `commit`, `rollback` / `clear` |
| Iterator / cursor | `iter`, `iter_mut`, `into_iter` | `next(mut self) -> Option<T>` | drop after last use |
| `std.sync.Channel` | `new`, `unbounded` | `send`, `recv`, `try_send`, `try_recv`, `close` (borrow) | `release`, `close_drain`, `into_vec` (`move`) |
| `std.tasks.CancelSource` | `new`, `share` | `cancel` (idempotent borrow), `token` | `close(move s)` (no cancel) |
| `std.tasks.Task` | `fork { .. }` | `id`, `is_finished` | `join`, `join_ok`, `cancel` (`move`) |
| `std.sys.IoChild` | `std.sys.spawn_io` | `read_*`, `write_*`, `try_wait`, `wait_within` | `wait`, `close`, `close_exit`, `abort`, `detach` (`move`) |

- **Promises and live exceptions:** defaulted `pub`-field structs use `T {}` (no trivial `T.default()`/`T.defaults()`/`default_*()` (target); `@derive(Default)` only for generic `T: Default`). `pub const T.ZERO` for `const`-constructible `Copy` zeros (`T.zero()` only when `const` cannot build it). `new` does no hidden I/O (`priv` fields/invariants; no new runtime-trapping `pub` constructors: `fails` or `Option`); `empty` when distinct; bare `of` builds singleton set/flags (`std.Flags8.of`, `std.sys.Interest.of`, `std.sys.ReadySet.of`; `from_bits`, not `from_bits_checked`). `flush` stays usable; `finish(move self) -> Out` consumes; `close` ends I/O gracefully (may fail, usually consumes); `shutdown` stops intake, drains, closes; `abort` abandons now; `cancel` requests interruption without waiting (`Task.cancel` needs discardable result; scope exit waits); `release` tears down on last handle (`Channel`: `close_drain`/`into_vec` for linear payloads). Non-consuming live exceptions: `csv.StreamReader.finish(mut r)` (EOF), `std.sync.Channel.close(ch)` (drainable), `pool.Pool.close(mut p)` (returns idle/retired while leases finish). Readers end with `expect_end(r)`; AEAD: `seal`/`open`.

### Lookup, absence, and predicates

Routine absence is data; a broken requirement is failure; a broken invariant is a bug.

| Form | Result | Contract |
|---|---|---|
| `xs[i]` / `xs.at(i)` | View / `fails { OutOfBounds }` (target) | Unchecked (traps) / checked index |
| `m.get(k)` / `m.get_mut(k)` | `Option<view V>` (target) / optional `mut` view (target) | Key or ID lookup |
| `xs.find(p)` / `data.find_byte(b)` | `Option` (target for `find_byte`) | Search by predicate / byte |
| `slot.take()` / `m.remove(k)` | `Option<T>` / `Option<V>` | Extract owned value |
| `m.require(k)` / `opt.expect(msg)` | View `fails { NotFound }` (target) / value or trap (target) | Required lookup / invariant |
| `dns.lookup(name)` | Optional, may fail (target) | External resolution |

- **Live vs. (target):** today `v[i]`/`a.at(id)` traps `bounds_check`, `m.get`/`v.get` fail `NotFound` and clone on hit, `get_view` -> `Option<view T>`, `get_cloned`/`Map.lookup` clone, `Arena.get` -> `Option<T>`. (target) Drop `Map.lookup`; `get` (`Option<view T>` + `Option.cloned()`), `find`, `pop` (`Option<T>`; today `Vec.pop` fails `NotFound`) -> `Option`; add `require`; drop `_view`/`_cloned`/`_opt`. Search today: `Vec.find` -> `.None`, `std.text.find`/`Map.find` fail `NotFound`, `std.bytes.find`/`find_byte(from, to, x)` -> end offset, `find_byte_opt(x)` -> `Option<u64>`, `mask64` ([`std/bytes/ops.blood`](../std/bytes/ops.blood)) -> bit mask (0 on miss).
- **Absence, `try_*`, `_strict`:** no `_opt` (target); setters skipping `.None` use `*_if_some`. No op-specific `_or`/`_or_else` (use `Option.unwrap_or`/`unwrap_or_else`, or `??`). Reserve new `try_*` for immediate ops (never block/wait/grow/allocate) (`Mutex.try_with`, `Vec.try_push`; today unbounded `Channel.try_send`/`try_recv` may grow, `Vec.try_pop` returns `Option`); failed `try_send` keeps its payload; never `try_parse`. `_strict` = fallible twin of a fail-closed default (not `try_*`/`_checked`; omit if solo).
- **No new `.None` enum variants:** skip on new `pub`/`priv` enums (collides with leading-dot `Option.None`); use `Option<T>` or a domain name (`Absent`, `Clamp`, `Hidden`). Service-layer `.None` is separate.
- **Predicates and sizes:** `contains(x)`, `has_*()`, `is_*()`, `is_empty()`, `len()` (O(1) elements), `count()` (computed/filtered), `size()` (bytes), `capacity()` (reserved slots; (target), renames `cap()`).

### Modifier word order

`[try_] verb [_selector] [_object] [_representation] [_encoding] [_position] [_strategy] [_safety] [_mode]`

Omit unused slots (`into_` consumes receiver; `_into` writes caller sink). Slots: `try_` | `read`/`find`/`get`/`as`/`sort` | `first`/`last`/`next`/`all` | `header`/`byte`/`line` | `u32`/`str`/`bytes` | `le`/`be`/`utf8`/`hex` | `at`/`from`/`until`/`in` | `by`/`by_key`/`with` | `unchecked`/`raw` | `mut`/`into`. E.g. `try_read_u32_be_into`, `as_bytes_mut`, `get_header_unchecked_mut`.

## 5. Nouns and suffixes

Choose by responsibility; prefix `Owner.` for one-type owners. Ambient capabilities go in `needs`, not `Context`.

| Noun | Meaning | Noun | Meaning |
|---|---|---|---|
| `Error` / `Fault` | Recoverable failure / broken invariant | `Reader` / `Writer` | Sequential input / output |
| `Issue` / `Warning` | Collected finding / nonfatal (`.Warning`) | `Decoder` / `Encoder` | Stateful bytes <-> values |
| `Options` | Per-call defaulted choices; prefer `@derive(Copy)` (all-`Copy`, `<= 64` B); non-`Copy` OK (e.g. `str`/`Vec`/`std.path.OsPath`) | `Parser` / `Builder` | Stateful text / staged -> `finish()` |
| `Config` | Long-lived/stateful setup (`http.Config`) | `Cursor` / `Iter` / `Stream` | Position / local pull / effectful |
| `Spec` / `Params` | What to create / required input group | `Span` / `Range` / `Slice` | Coords / `lo..hi` / borrowed elems |
| `Context` / `State` | Request-scoped data / evolving data | `Id` / `Key` | Opaque (no math) / lookup token |
| `Handle` | Opaque resource token, usually linear | `Index` / `Offset` | 0-based elem / byte displacement |
| `Service` / `Layer` | Contract (`Clock`) / wiring (`Clock.Fixed`) | `Count` / `Kind` | Quantity / payload-free tag |

Default `Options`/`Config` fields (no `pub const DEFAULT_*`); `pub const MAX_*` only for caller-visible hard ceilings. **One fn per distinct contract** (return/ownership shape, `mut` sink, `needs`/`fails`, or skipped validation like `toml` `str` vs `[u8]`): fold data knobs, modes, and optional keys into one trailing `options: Options = Options {}`; no free-vs-`Type.` or `*_with` data-knob twins (target for existing). Reserve `*_with` for callbacks, combinators, or non-defaultable params.

## 6. API, DSL, and CLI conventions

- **Parameter order and sinks:** `(receiver, required inputs, mut out, options = Options {}, trailing closure)` (target for existing; on `fn`, only a final closure and/or `@caller` may follow defaults; `trait`/`service` ops allow neither). Reused-type sinks (`std.json`/`cbor` `Doc.parse_into`) put `mut doc` first (receiver); in-place mutators (`push_*`, `write_*`, `put_*`, `pad_*`, `*_in_place`) put `mut out` first. Otherwise `*_into`, `pack`, `drain` put `mut out` last among required args, before defaulted `options` (keeps trailing defaults/labeled-tail calls valid, no side-effect reordering). Fixed-slice writers advance `mut at: u64` in place.
- **Ranges and capacities:** half-open `(from, to)` (`std.Range { cur, end }`), `std.bytes.Span { off, len }` or `(at, len)`, inclusive `(lo, hi)`, `with_capacity`/`reserve`/`capacity()` (target). Use ordinary `Vec` methods for linear values (six `Vec.*_linear` wrappers retiring).
- **`Duration` and units:** `std.time.Duration` is a full-range 8 B signed-ns `Copy` struct (16 B `Option<Duration>`, no `i64.MIN` sentinel). Use `Option<std.time.Duration>`, never `0` for disabled/infinite (`.Some(0)` count caps OK). Plain `micros`..`hours` remain undecided. (target) `@prelude` (`priv ns: i64`, no `std.Default`), total `nanos(i64)` (non-trapping), `checked_*`/`from_nanos_u64`/`from_seconds_f64` failing `std.Overflow`, `to_*` getters (`to_nanos`, `to_millis_ceil`, `to_seconds_f64`, `subsec_nanos`), affine `Instant`, `std.ByteSize`, 12 homogeneous `Self` traits in `std.ops`.
- **Safety, C pointers, runtime checks:** no `Safe*` prefixes; `raw_trusted` is the escape hatch. `BLOOD_RT_{SCRUB,NOCACHE,GUARD,LOCKDEP}` stay env-selectable in `--release`. (target) Non-null `std.ffi.{Ptr,MutPtr,CFn}` (drop `.null()`/`.is_null()`; null-niched `Option<...>`, incl. `@repr(C)`).

### Build DSLs from ordinary functions

Same parameter order: builder first, data/options, callback last. Only primitives and public `@inline` `body` forwarders keep manual `open_*`/`begin_*`/`end(move g)`; pair `open_*` with `defer v.end(move g)` (or `end_rich`/`end_memo`), call `body(mut v)` directly, never in a nested closure (avoids `LoopMoveCapture`/`BlockExpand`). Live `pkg/ui`/`pkg/tui`: [`guide/ui.md`](guide/ui.md).

**Planned UI/TUI and native-core (target):** share vocabulary, not engines: unkeyed `row`/`col`/`stack`/`grid` with flattened defaulted `Box` args (`width: .Hug, height: .Hug, align: .Stretch`), required `key` on `scroll`/`list`, `*_keyed` + `v.keyed`/`v.indexed` (no `Box.key`), `v.memo`, full field names (`width`, `height`, `padding`, `background`, `border`, `clip`, `Option<f32>` `max_width`/`max_height`, no `Style.with_*`/`Box.with_*`), split `Style`/`Text`/`Motion`/`Overlay`, headless `Appearance { Dark, Light }`, unified `draw(s, mut v)`/`on(mut s, move msg, mut cmds)`, container modifiers targeting enclosing open container. Native UI core, mobile, `pkg/objc`: symmetric platform surfaces, `std.Flags*` over raw bitmasks, owner methods, no `Objc*` stutter, no trailing mode `bool`s.

### CLI apps and paths

Under `apps/*`, match folder/pkg/binary names (`main` in `main.blood`); derive `cli.Command`, call `cli.report(move u)` for `cli.Usage`, keep `--json` as sole `--format=json` alias. On `blood` verbs (not `apps/*` like `blood-sd`/`bsed`/`btoml`): source-editing verbs preview by default and take `--apply` (plus `--allow-dirty`, `--json`; `blood rewrite`; exception: `blood lint --fix` edits without `--dry-run`); manifest/lock/cache verbs act by default, with `--dry-run` where supported (`pkg add`/`remove`/`update`/`fetch`, `cache prune`; not `pkg lock`). Never both on one verb. `EPIPE`: `std.sys.Process.ignore_sigpipe()` + `std.sys.Stdio.write_out_or_broken_pipe`; SIGPIPE exit: `std.sys.ignore_sigpipe_scoped()` + `guard.reraise()` (broken pipe) or `guard.restore()`. Closed pipes are normal; report other I/O errors.

Keep raw arg bytes for path commands ([`apps/btoml/main.blood`](../apps/btoml/main.blood), [`apps/bdu/main.blood`](../apps/bdu/main.blood)):

1. Read `std.os.args_bytes()` in `main`; pass a slice to `exec_raw(raw: [std.bytes.Bytes])` for tests.
2. Parse `@derive(cli.Command)` via `cli.parse_bytes<T>(std.os.args_bytes())` or `cli.parse_versioned_bytes` (`std.path.OsPath` options, `cli.RawOperand` positionals); manual `cli.Spec`: `cli.matches_bytes` with `cli.ArgOptions { raw_bytes: true }` or `{ raw_pair_value: true }`. Keep `std.path.OsPath` through `std.sys.Fs` `_os` ops (text conversion can merge distinct names).
3. Test a non-UTF-8 name beside one containing U+FFFD.

## 7. Linting and enforcement

`RULE_META` ([`compiler/lint/types.blood`](../compiler/lint/types.blood)) owns codes, tiers, and severities (never copy tables in Markdown); [`ask.blood`](../compiler/lint/ask.blood) caches per-def checks. Warnings gate; advice guides review. No formatting/size lints except `too_many_params` (`compiler/print/` owns formatting).

- **Config:** manifest-root `blood-lint.json` takes `{"lexicon": true}` (naming rules in [`std_naming.blood`](../compiler/lint/std_naming.blood), non-test paths outside `blood`/`blood.*`), `{"blood_repo": true}` (Blood-repo path rules, `multi_letter_generic` on `std/`, and `unwired_export` folder skips), `{"cache_keys": true}` (compiler cache keys), `{"affine": ["<decl>"]}` (skip `unmarked_copy`), and `{"allow": ["<rule>"]}`.
- **Autofix:** `blood lint --fix` edits only named targets (`FILE|DIR|PKG`; whole tree if bare), validated in memory, leaving unrelated dirty files alone. Rewrites stay explicit (`blood lint --fix`; `blood rewrite (--to VERSION | --pass NAME | RULES.blood)`, Linux/macOS), never silent.
- **Governance (target):** defaults cover real bugs/obvious waste only; `lexicon` stays a 1-line opt-in (on here and companion repos); shareable declarative rule packs come from pinned `package.blood` pkgs (no raw URLs/procedural plugins). The four shrinking `.tsv` ratchets (`dual-accept`, `folder-shape`, `std-silent-clone`, `symbol`) retire after shadow-testing merge-tip diffs on `(rule, def, occurrence)` (`tools/docs-budget.tsv` stays), then hardcoded path gates and `Advice`.
