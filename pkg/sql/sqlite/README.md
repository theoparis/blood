# sql.sqlite

SQLite adapter implementing `sql.Db` over `pkg/bsqlite` (`namespace sql.sqlite`). The package holds no FFI bindings of its own and keeps `pkg/sql` free of storage dependencies.

## Layers

- `Open(path: str, options: OpenOptions)` - file-backed database with `PRAGMA journal_mode = WAL`, `PRAGMA synchronous = NORMAL`, and `PRAGMA foreign_keys = ON`. Pass trailing labeled arguments (`readers: 4`, `busy_ms: 2_000`, `stmt_cache: .Off`, `trusted: false`, `scratch: .Some(dir)`) or `.{}` for defaults (`readers = 0`, `busy_ms = 5000`, `stmt_cache = .Lru { cap: 64 }`, `trusted = true`, `scratch = .None`). `trusted: true` (the default) is intended for caller-vouched local databases: it skips the full-DB B-tree/freelist admission walk, enables trusted-gated secondary-index fast paths, and skips re-checksumming the prior WAL prefix on same-generation incremental WAL refreshes; pass `trusted: false` for untrusted files. `scratch: .Some(dir)` passes a temporary spill directory directly to `bsqlite.Database.open` with `create_parents: false` (`""` maps to `scratch: .None` to select the DB parent; embedded NUL fails `sql.Error.Usage`). When `readers > 0`, opens read-only WAL reader connections, falling back to the writer outside Linux/macOS, when WAL mode is unavailable, or when the file cannot yet be opened as a reader.
- `Memory` — fresh isolated in-memory writer with `PRAGMA foreign_keys = ON`, `busy_ms = 5000`, and default statement caching (requires `std.sys.Clock` and `std.sys.Random`; no `std.sys.Fs` required).
- `MemoryWith(options: MemoryOptions)` — like `Memory` with optional `busy_ms`, `stmt_cache`, and initial `migrations` applied via `sql.migrate` before entering the scope (requires `std.sys.Clock` and `std.sys.Random`; no `std.sys.Fs` required).
- `OpenBytes(move image: Vec<u8>, options: MemoryOptions)` - isolated writable in-memory database loaded from a serialized SQLite image (`[]` opens a fresh empty database) with `PRAGMA foreign_keys = ON`, consuming `image` on open before running optional `options.migrations` via `sql.migrate` (pass `.{}` for defaults; requires `std.sys.Clock` and `std.sys.Random`, no `std.sys.Fs` required). Malformed, truncated, or length-mismatched images (and those past `bsqlite`'s page limit) fail with `sql.Error.Internal`; unsupported formats (such as `auto_vacuum`) fail with `sql.Error.Usage`. The 128 MiB cap applies only to `Sqlite.export_bytes`, so a valid larger image can open and later fail to export. Uses the default all-zero hash key like `Memory` (for untrusted images, prefer `bsqlite.Database.open_memory(image: ..., hash_key: .Some(key))`).

Every layer provides both `sql.Db` and the SQLite-specific peer service `Sqlite` (`pragma_i64`, `pragma_str`, `pragma_exec`, `last_insert_rowid`, `changes`, `wal_checkpoint`, `wal_checkpoint_mode`, `export_bytes`), maintains a bounded per-connection LRU prepared-statement cache (configurable via `sql.StmtCache`, default `DEFAULT_STMT_CACHE_CAP = 64`, keyed by `(stmt_id, sql)`, bypassed on `stmt_id == 0` or `StmtCache.Off`; `Lru { cap: 0 }` fails with `sql.Error.Usage`), and drains/closes all cached statements and open connections on `provide` exit (rolling back any uncommitted active transaction best-effort).

## Usage

```blood
@derive(sql.Row)
pub struct Item {
    pub id: i64,
    pub name: str,
}

provide { std.sys.Clock.Live, std.sys.Random.Live, sql.sqlite.Memory } {
    sql.exec_script("CREATE TABLE items(id INTEGER PRIMARY KEY, name TEXT NOT NULL)")?
    let created = sql.returning_one<Item>(
        "INSERT INTO items(name) VALUES(?) RETURNING id, name",
        [sql.text("alpha")],
    )?
    let found = sql.query_one<Item>(
        "SELECT id, name FROM items WHERE id = ?",
        [sql.int(created.id)],
    )?
    assert found.name == "alpha"
}
```

## Transactions and Pooling

- One `Open`, `OpenBytes`, `Memory`, or `MemoryWith` layer can be shared across scoped `fork` tasks and `shareable service` layers (such as `http.WorkerHandler`) within its `provide` scope (when its backing `std.sys.Clock` and `std.sys.Random` layers, plus `std.sys.Fs` for `Open`, carry only `Shareable + Portable` state and reach no unshared externs). Both `sql.Db` and `Sqlite` are `pub shareable service`, and the internal pool stores its shared mutable state in `std.sync.Mutex`, `std.sync.Channel`, and `std.sync.Atomic`. Prefer sharing one `Open` over opening one per task. Operations that acquire the sole writer (`Db.begin`, auto-commit `Exec`/`Returning` and write batches, `exec_script`, `pragma_*`, `wal_checkpoint*`, `export_bytes`, `last_insert_rowid`/`changes` outside the active transaction's job, and auto-commit reads when no WAL reader is live) serialize on it and wait up to `busy_ms` before failing with `sql.Error.Busy`. When WAL readers are open, `TxScope.Auto` `BatchKind.Query` calls and read-only batches share the reader channel with the same `busy_ms` wait, failing with `sql.Error.Busy` on timeout rather than falling back to the writer (fallback happens only when no reader is open or the reader channel is closed).
- `Db.begin` checks out the sole writer from a mutex-guarded FIFO writer slot with direct reservation handoff (pairing a `bsqlite.Database` with its `StmtCache`) with a bounded wait (`busy_ms`), preventing barging starvation and failing with `sql.Error.Busy` instead of deadlocking when the writer is held. Cancelling a waiting task's scope ends the parked checkout with `sql.Error.Connection` (or `sql.Error.Transaction` if poisoned) rather than waiting `busy_ms`.
- Transaction IDs are monotonic and non-zero (`1..=u64.MAX`) and never reused; once exhausted, `Db.begin` fails with `sql.Error.Transaction`.
- Nested transactions inside an active `sql.tx` or `sql.tx_write` **must** use `provide { sql.InTx(tx.id()) }` (savepoints), not a second `Db.begin` or top-level `sql.exec`.
- `Sqlite.last_insert_rowid()` and `Sqlite.changes()` read from the active transaction's writer connection when called from the job that opened it, and acquire the writer connection otherwise (respecting `busy_ms`). On legacy 256-byte TLS hosts where `std.tasks.job_id()` returns `0`, in-transaction calls fall back to writer checkout and fail with `sql.Error.Busy`.
- `Sqlite.export_bytes()` exports the committed database in a single pass as a standalone SQLite image (`[]` when empty; WAL header bytes `18..19` normalized to `1, 1`). It fails `sql.Error.Transaction` immediately when the pool is poisoned or the calling job owns the active transaction (and if the checked-out writer holds a raw `BEGIN`), waits up to `busy_ms` and fails `sql.Error.Busy` when another task holds the writer, and fails `sql.Error.Internal` without poisoning the pool when the image exceeds 128 MiB (`134_217_728` bytes).
- `TxMode.Deferred` and `TxMode.ReadOnly` run `BEGIN DEFERRED`; `TxMode.Immediate` runs `BEGIN IMMEDIATE`; `TxMode.Exclusive` runs `BEGIN EXCLUSIVE`.
- `Db.begin_with_foreign_keys` probes `PRAGMA foreign_keys`, toggles it when it differs, and runs `BEGIN IMMEDIATE` under one writer lease, restoring the prior mode before releasing the writer on every exit path (replacing a file-backed writer configured to the prior mode, deferring the reopen with the prior mode recorded if replacement fails, or poisoning an in-memory pool, on poison or restore failure; see `sql.Db.begin_with_foreign_keys`).
- On `Open` with `readers > 0`, `TxScope.Auto` `BatchKind.Query` calls (and read-only batches) read from the reader pool when available; use `Exec`, `Returning`, or `sql.tx` (`TxScope.In`) for writes and read-your-writes inside a transaction.
- If `Db.commit` fails while the SQLite transaction remains open, the transaction stays registered so the caller's `Db.rollback` can clean it up. If a `TxScope.In` call ends the SQLite transaction (e.g. `INSERT OR ROLLBACK` or explicit `COMMIT`/`ROLLBACK`), the `tx_id` is retired immediately and the writer is returned so later calls fail with `sql.Error.Transaction` instead of autocommitting. When that happens mid-batch inside a single `run_batch`, trailing operations are skipped and the whole call fails with `sql.Error.Transaction` (discarding per-op outputs) even when earlier operations already committed.
- Poisoning is detected directly from `bsqlite.Database.is_poisoned()` (so non-poisoning faults such as `ResourceLimit` keep the connection and in-memory data intact). A poisoned file-backed connection (writer or reader) is closed and replaced with a fresh handle, retrying transient `Busy` up to a fresh `busy_ms` budget (`0` and Wasm make a single attempt without timed retries); if a file-backed writer replacement fails (for example while the disk is momentarily full), the writer slot stays marked for reopen (preserving the target `foreign_keys` mode and keeping live WAL readers open) so each later writer checkout retries outside the writer mutex within its remaining `busy_ms` budget and returns the reopen error until opening succeeds. A failed reader replacement drops the reader slot, and a poisoned in-memory pool fails closed permanently with `sql.Error.Transaction`.
- Only writers configure `journal_mode`, `synchronous`, and `foreign_keys`; read-only WAL readers only apply `busy_ms` (clamped to `0..2^31-1` ms for SQLite, saturated in nanoseconds for pool checkout). `Open` shares one `busy_ms` wait budget across opening and configuring the writer and any initial WAL readers when contending with `Busy` (`0` and Wasm make a single attempt without timed retries), and leaves `busy_ms` applied on the returned connections. Cancellation is cooperative via `busy_ms` rather than preempting an in-flight statement.
- Non-transaction `run` (`TxScope.Auto`), `run_batch`, and `exec_script` calls that leave an uncommitted transaction open are rolled back before returning the connection and fail with `sql.Error.Transaction`.

## Conversions and Errors

- `BatchKind.Query` and `BatchKind.Returning` (both `Auto` and `In`) step `bsqlite.Statement` directly into `sql.Rows` without an intermediate `bsqlite.RowSet`, cancelling any pending draining `RETURNING` write boundary via `Statement.cancel` on failure (such as a mid-drain UTF-8 `Decode` error).
- `sql.Val.Bool` binds as `1` / `0` (`INTEGER`); SQLite `TEXT` is validated as UTF-8 on read (failing `sql.Error.Decode` on invalid UTF-8).
- Passing more than `32_766` bound parameters (matching `sql.Dialect.Sqlite.caps().max_bind_params`) fails with `sql.Error.Usage` in both uncached and cached statement execution.
- `bsqlite.Error.NotFound` (missing tables, columns, and other schema objects) maps to `sql.Error.Usage`, matching `sql.pg`; `sql.Error.NotFound` is reserved for zero-row results.
- `Db.dialect()` returns `sql.Dialect.Sqlite`.
- **Clock:** `Open`, `OpenBytes`, `Memory`, and `MemoryWith` require `std.sys.Clock` (auto-wired to `std.sys.Clock.Live` in eligible `main` entry points; provide `std.sys.Clock` explicitly in `test` blocks and non-`main` code, or declare `needs { std.sys.Clock }`) and stamp each connection's UTC wall clock from `std.sys.Clock.wall()` before each `run` statement, each operation in `run_batch`, `exec_script` (once on entry), `commit`, and writer pragma query. Provide `std.sys.Clock.Fixed` or `std.sys.Clock.Test` in tests for deterministic timestamps. `'localtime'` and `'utc'` modifiers remain at UTC offset 0 (matching `bsqlite`'s real-clock mode).
- **Random:** `Open`, `OpenBytes`, `Memory`, and `MemoryWith` also require `std.sys.Random` and draw a fresh 32-byte seed for each opened or reopened connection (writer, WAL readers, and in-memory connections) to back SQL `random()` and `randomblob()`. Provide `std.sys.Random.Fixed` (or a custom `std.sys.Random` layer, including on freestanding `wasm32-unknown-unknown` to stay import-free) in tests and non-OS hosts; a failing or wrong-length `bytes(32)` call makes opening fail with `sql.Error.Connection` for the writer or an in-memory connection; if seeding an initial WAL reader fails during `Open`, any already-opened readers are closed and the pool falls back to the seeded writer, and if seeding a reopened WAL reader fails, that reader slot is dropped.
