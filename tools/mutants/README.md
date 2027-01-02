# `tools/mutants`

Standalone, pure-Blood curated semantic mutation-testing runner, intended for scheduled nightly or
manual runs (not wired into PR CI). It has its own `workspace.blood` outside the root workspace so
PR builds and loads pay zero cost.

## Catalog format

`catalog.tsv` holds five tab-separated columns (blank lines and `#` comment lines are skipped):

```text
id	file	old	new	test
```

- `id`: unique lowercase identifier matching `[a-z0-9][a-z0-9_-]*`.
- `file`: normalized repo-relative `.blood` source file (no `..`, no symlinks; must differ from
  `test`). The standalone runner does not mirror the driver's test/manifest path classifier, so
  keeping entries on production modules relies on catalog review.
- `old`: single-line snippet that must occur **exactly once** in `file` (overlapping matches count).
- `new`: non-empty, single-line, compile-valid replacement differing from `old`.
- `test`: repo-relative `.blood` test file or directory (trailing `/`) passed to `blood test`.

## Usage

Build and run the runner's own unit tests (with a compiler that has a `std-store`):

```sh
(cd tools/mutants && blood test && blood build mutants.main -o /tmp/blood-mutants)
```

Validate the catalog without executing tests, or run it against an **exclusive, disposable**
checkout:

```sh
/tmp/blood-mutants --root . check
BLOOD_STD_STORE=0 /tmp/blood-mutants --root . run --blood ./blood --test-timeout 120 --cmd-timeout 600
BLOOD_STD_STORE=0 /tmp/blood-mutants --root . run --blood ./blood crypto_ct_eq_len_xor
```

`run` requires `BLOOD_STD_STORE=0` in the caller's environment and leaves child `cmd.env` inherited
so `std.sys.Process` preserves raw OS environment bytes and applies its own profiling-variable
filter. Other ambient variables (such as `BLOOD_DB`, `BLOOD_BRANCH`, `BLOOD_TEST_VM`,
`BLOOD_DEV_*`, and verdict-cache settings) are also inherited, so invoke `run` from a clean
environment (set `BLOOD_NO_VERDICT_CACHE=1` to bypass cached verdicts).

`run` checks all selected entries first, runs the unmutated baseline across their unique `test`
targets, and then for each matched entry atomically writes the mutation, runs `blood check <file>`
followed by `blood --json test --fail-fast --timeout <SEC> <test>`, and atomically restores and
verifies the original bytes.

- **Interruptions:** The runner installs no `SIGINT`/`SIGTERM` handler, and timed child commands run
  in their own process group, so any interruption (`Ctrl-C`, `SIGTERM`, `SIGKILL`, or crash) skips
  the restore step and may leave the active child running. Always use a disposable checkout or
  worktree.
- **Filesystem assumptions:** Path-component symlink checks run by name before reopening and assume
  exclusive access to `--root`. On non-Windows targets, `write_atomic_os` preserves an existing
  regular file's `0777` permission bits (and uses `0644` masked by `umask` for new files), so
  `07000` special bits and hard links are not preserved.
- **Non-UTF-8 paths:** `list`, `check`, and `--catalog` preserve raw OS path bytes on POSIX. `run`
  rejects non-UTF-8 `--root`, `--blood`, and `--db` with exit code `2` before spawning or writing
  because `std.sys.Command` takes UTF-8 strings.

## Outcomes and exit codes

- `KILLED`: `blood check` passed and `blood test` exited 1 with `refused == 0` and at least one
  `Failed` or `Crash` observation (single run; no automatic flake-confirmation rerun).
- `SURVIVED`, `STALE` (missing path, symlink, 0 matches, or 2+ matches), `UNCOMPILABLE` (check
  failure or `refused > 0`), `TIMEOUT`, `NO_TESTS`, `ERROR`: all fail the run with exit code `1`.
- Exit code `0`: every selected mutant was `KILLED` (or matched uniquely for `check`).
- Exit code `2`: CLI usage error, malformed catalog, missing `BLOOD_STD_STORE=0`, non-UTF-8 `run`
  path, red baseline, or file-restore failure.
