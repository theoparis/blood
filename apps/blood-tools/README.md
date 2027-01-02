# blood-tools

Adoption switcher for the Blood CLI suite (14 commands across 12 pure-Blood binaries). Installs
native pure-Blood `PATH` shims or interactive shell aliases so everyday Unix commands route to their
Blood replacements with automatic fallback (`0` `unsafe`).

## Why `PATH` shims work for coding agents

Shell aliases only expand inside interactive human shells. Coding agents, editor integrations, CI
jobs, and scripts spawn non-interactive subprocesses (`sh -c`, `execve`) that resolve commands
through `PATH`.

`blood-tools shim` installs native pure-Blood multicall shims into `~/.blood/shims` (no `/bin/sh`
wrapper scripts, no `mktemp`/`dd`/`cat` helpers). When invoked under a standard tool name via
`argv[0]`, `blood-tools` dispatches directly into its native shim runtime. Once `~/.blood/shims`
sits first on `PATH`, every agent tool call (the 6 `ready` tools by default, and optionally the 8
`preview` tools) uses
the Blood drop-in automatically with zero system-prompt instructions.

## Quick start

Install `blood-tools` with Homebrew (`brew install anomalyco/tap/blood-tools`, whose formula
declares dependencies on all 12 shimmed Blood binaries; if any Blood binary is absent on `PATH`,
its shim falls back with `reason=missing` and exits `127` if upstream is also absent), the AUR (`yay -S blood-tools-bin` plus the tools' `-bin`
packages), or an archive from
[Anomaly Releases](https://anoma.ly/release/blood-tools/cli/stable.json), then install the default
drop-in shims (`rg`, `fd`, `jq`, `sort`, `wc`, `bat`) and configure your shell startup
files in one step:

```sh
blood-tools setup
blood-tools status
```

To install shims without touching shell startup files:

```sh
blood-tools shim
export PATH="$HOME/.blood/shims:$PATH"
```

To include preview tools (`hyperfine`, `du`, `dust`, `dua`, `awk`, `diff`, `sed`, and `sd`) as well:

```sh
blood-tools setup --all
```

## Tool registry

| Standard | Blood drop-in | Tier | Default in `setup` / `shim` / `init` |
|---|---|---|---|
| `rg` | `bgrep` | `ready` | yes |
| `fd` | `bfd` | `ready` | yes |
| `jq` | `bjq` | `ready` | yes |
| `sort` | `bsort` | `ready` | yes |
| `wc` | `bwc` | `ready` | yes |
| `bat` | `bbat` | `ready` | yes |
| `hyperfine` | `bbench` | `preview` | `--all` or explicit name |
| `du` | `bdu` | `preview` | `--all` or explicit name |
| `dust` | `bdu` | `preview` | `--all` or explicit name |
| `dua` | `bdu` | `preview` | `--all` or explicit name |
| `awk` | `bawk` | `preview` | `--all` or explicit name |
| `diff` | `bdiff` | `preview` | `--all` or explicit name |
| `sed` | `bsed` | `preview` | `--all` or explicit name |
| `sd` | `blood-sd` | `preview` | `--all` or explicit name |

**`sort` collation note:** `bsort` orders lines in the C locale (byte order) and does not implement
locale-specific collation such as `en_US.UTF-8`; under a non-C locale it still exits
`0`, so no fallback fires.

**Preview tools:** `hyperfine`, `du`, `dust`, `dua`, `awk` (POSIX-only), `diff`, `sed`, and `sd` are
`preview` and stay opt-in (`--all` or explicit command name). In particular, `bbench` automatically
enables output-parity verification when given two or more commands (performing extra runs and
exiting `1` if their outputs differ, unlike `hyperfine`), `bdu` output formatting and flags are not
yet a strict drop-in for every script expecting POSIX or GNU `du`, and `bdu` accepts
`[OPTIONS] [PATH...]` rather than `dua` subcommands such as `i` or `aggregate`. If you previously
shimmed `du` and want to revert it to the system `du` when upgrading, run:

```sh
blood-tools unshim du
```

**Ambiguous `bdu` name:** Because `bdu` backs three commands (`du`, `dust`, and `dua`), passing
`bdu` to `shim`, `setup`, `unshim`, or `init --only` is refused as ambiguous with exit `2`. Name
`du`, `dust`, or `dua` explicitly (for example, `blood-tools shim du dust`).

## Commands

### `blood-tools setup [tool...] [--all] [--no-fallback] [--dir DIR] [--shell <zsh|bash|fish|all>] [--no-modify-path] [--remove] [--dry-run]`

Installs `PATH` shims into `DIR` (default: `$BLOOD_SHIM_DIR`, else `$HOME/.blood/shims`) and adds an
idempotent managed `# >>> blood-tools >>>` ... `# <<< blood-tools <<<` block to your shell startup
files so both interactive terminals and non-interactive subprocesses pick up `DIR` first on `PATH`.

- **Acts by default:** pass `--dry-run` to preview every planned shim and startup-file change
  without touching disk.
- **Startup files (POSIX):**
  - **zsh:** `${ZDOTDIR:-$HOME}/.zshenv` (read by non-interactive and interactive zsh shells), plus
    `${ZDOTDIR:-$HOME}/.zprofile` on macOS (where `/etc/zprofile` runs `path_helper` and can
    reorder `PATH`) or whenever `.zprofile` already exists.
  - **bash / POSIX:** `$HOME/.profile`, plus `$HOME/.bash_profile` and `$HOME/.bash_login` if they
    exist, plus `$HOME/.bashrc` when it exists, when `$SHELL` is `bash`, or when `--shell bash` /
    `--shell all` is passed.
  - **fish:** `${XDG_CONFIG_HOME:-$HOME/.config}/fish/conf.d/blood-tools.fish`.
  - When `--shell` is omitted, `setup` targets `$HOME/.profile` (and matching bash files) plus zsh
    and fish when detected via `$SHELL` or existing config files. Pass `--shell zsh|bash|fish|all`
    to choose explicitly, or `--no-modify-path` to install shims only.
- **Symlinked dotfiles & permissions:** if a startup file is a symlink, `setup` resolves it,
  verifies the target is an existing regular file, writes atomically via `Fs.write` beside the
  resolved target, and leaves the symlink itself intact (printing `path -> resolved`). Existing
  regular files keep their `0777` mode bits; newly created startup files use mode `0600` masked by
  `umask`. Dangling symlinks and non-regular targets are refused with exit `1`. If shim installation
  fails, `setup` returns exit `1` without editing any shell startup files.
- **Safe block edits:** re-running `setup` is a no-op when the block is already identical and
  replaces it in place if `DIR` changed. Files with unclosed, unmatched, or duplicate markers are
  refused with exit `1` without modification.
- **Undo (`--remove`):** strips the managed block from target startup files (deleting
  `conf.d/blood-tools.fish` when removing the block leaves it empty or whitespace-only) and removes
  all registered `blood-tools` shims in `DIR`, leaving foreign files and unregistered symlinks
  (such as `blood-tools` itself) untouched. A missing `DIR` is not an
  error. `--remove` conflicts with `--all`, `--no-fallback`, `--no-modify-path`, and positional
  tool names.
- **Windows:** installs (or removes) `.exe` shims and prints a `PATH` hint without editing POSIX
  dotfiles.

### `blood-tools shim [tool...] [--all] [--no-fallback] [--dir DIR]`

Installs native pure-Blood multicall shims into `DIR` (default: `$BLOOD_SHIM_DIR`, else
`$HOME/.blood/shims`).

- With no tool arguments and no `--all`, installs the 6-tool `ready` set (`rg`, `fd`, `jq`, `sort`,
  `wc`, `bat`).
- Pass tool names (either standard names like `rg jq` or unique Blood names like `bgrep bjq`) to
  install a specific subset, or `--all` for all 14 tools. Passing `bdu` is refused as ambiguous;
  name `du`, `dust`, or `dua` explicitly.
- **POSIX:** each shim is a symlink `DIR/<tool>` pointing to `blood-tools`. When invoked through a
  symlinked installation (such as `/opt/homebrew/bin/blood-tools`) whose resolved `FileId` matches
  the running binary, `blood-tools` records that non-dereferenced path so shims survive upgrades.
  Installing symlink shims requires the binary to be invoked or installed with basename
  `blood-tools` (otherwise `shim` and `setup` refuse with exit `1` before creating any link).
  New shims are created atomically with `symlink` (failing if a concurrent entry appears); existing
  shims are swapped via a unique sibling temporary symlink and `rename`, followed by a parent
  directory sync.
- **Windows (experimental):** each shim is `DIR/<tool>.exe`, staged via a hard link to
  `blood-tools` (falling back to a streaming copy across volumes) and published via hard link (new)
  or `rename` (existing shim). Installed shims are recorded in `DIR/.blood-tools-shims` as sorted
  `<tool>.exe=<dev>:<low>:<high>` lines; shim recognition on Windows is fail-closed and requires a
  regular file matching both the manifest entry and its `FileId` (never the filename alone). The
  manifest is deleted when empty on `unshim`.
- **Foreign-entry refusal:** refuses to overwrite any existing file or symlink that is not a
  `blood-tools` shim (including foreign symlinks such as `rg -> /other/rg` or a symlink pointing at
  a legacy `0.2.1` shell shim).
- **Legacy `0.2.1` shell-shim upgrade:** on POSIX, regular files up to 16 KiB carrying
  `# blood-tools-shim` on line 2 are still recognized (via a single non-blocking, no-follow
  descriptor with a 1-byte growth probe) so upgrading with `shim`/`setup`, removing with `unshim`,
  and loop-proof `PATH` scanning handle shipped `0.2.1` shell shims cleanly.
- **`--no-fallback`:** disables automatic fallback for the installed tools by recording their
  sorted standard names (one per line) in `DIR/.blood-tools-no-fallback`. The file is created only
  when at least one tool has `--no-fallback`, and deleted automatically when empty (either when
  re-shimming with fallback enabled or on `unshim`). The default runtime path is a single `ENOENT`
  probe; if the file exists but cannot be read or contains invalid UTF-8, the shim reports the
  error to stderr and fails closed with fallback disabled.

### `blood-tools unshim [tool...] [--all] [--dir DIR]`

Removes shims installed by `blood-tools` from `DIR` (including legacy `0.2.1` shell shims on
POSIX), updates `.blood-tools-no-fallback` (and `.blood-tools-shims` on Windows), and leaves any
non-shim files and unregistered filenames (such as `blood-tools` or custom launcher symlinks)
untouched. With no tool names (or `--all`), removes every registered `blood-tools` shim in `DIR`.

### `blood-tools status [--json] [--dir DIR] [--log FILE]`

Reports which Blood binaries are installed on `PATH`, which shims are active in `DIR`, and how many
times each shim has fallen back according to `FILE`. Pass `--json` for machine-readable RFC 8259
JSON output.

### `blood-tools init <zsh|bash|fish> [--only rg,fd] [--all]`

Prints an interactive-only shell snippet that emits raw shell aliases for installed Blood tools
without modifying disk:

```sh
eval "$(blood-tools init zsh)"
```

`init` emits raw interactive aliases with **no automatic fallback** and no fallback logging. Use
`init` when you only want direct aliases in interactive terminal sessions; use `setup` or `shim`
when you want automatic fallback and coverage for coding agents and subprocesses.

## Fallback & bypass guarantees

- **Missing-binary and pre-I/O fallback:** When a shim runs with fallback enabled (the default), if
  the Blood binary is not on `PATH` it records `reason=missing` to the fallback log and runs the
  next real upstream binary on `PATH` with the original arguments. If the Blood binary runs and
  exits `2` (for example on an unsupported CLI flag), the shim falls back only when stdout is still
  empty, stderr has not exceeded the 256 KiB park buffer, no stdout write error occurred, and stdin
  is known untouched (`/dev/null`, an empty regular file rechecked before fallback, or on POSIX a
  regular file whose `lseek(0, SEEK_CUR)` offset did not advance). Mid-run exit `2` errors after
  stdout output or stdin consumption keep the Blood tool's output, stderr, and exit code without
  replaying. (A process wrapper cannot observe arbitrary filesystem side effects such as `awk`
  output redirections.)
- **Pre-exec flag fallback (`reason=flag`):** Before checking TTY or stdin replayability (so TTY
  output and piped stdin are preserved), shims with fallback enabled inspect UTF-8 arguments up to
  `--` and exec the upstream binary directly, logging `reason=flag`, for:
  - `diff`: `-x`/`--exclude`, `-X`/`--exclude-from`, `-I`/`--ignore-matching-lines`,
    `-S`/`--starting-file`, and `-p`/`--show-c-function` (including bundled short flags, while
    skipping values of `-U`, `-C`, `-W`/`--width`, `-L`/`--label`, and `-o`/`--output`; bare
    `--unified`, `--context`, and `--color` accept only attached `=VALUE` and never consume the next
    word).
  - `sed` on macOS: bare `-i` without an attached suffix (such as `sed -i ''`, `sed -i .bak`,
    `-Ei`, `-ni`, or `-l -i ''`), because BSD `sed` takes a separate suffix argument and treats `-l`
    as a no-argument flag while `bsed` uses attached `-i[SUFFIX]`. Attached suffixes such as
    `-i.bak` and values after `-e`/`--expression`, `-f`/`--file`, and `--line-length` stay on
    `bsed`.
- **No post-exec replay for mutating or command-running tools:** `sed`, `sd`, and `hyperfine` skip
  guarded post-exec exit-2 replay and `exec` the Blood binary directly once found (so a partial
  multi-file in-place edit or a benchmark run followed by an artifact write error returning exit `2`
  is never replayed upstream). Missing-binary fallback and pre-exec `reason=flag` routing still
  apply.
- **TTY direct-exec:** When `is_tty(0)` or `is_tty(1)` is true, the shim skips exit-2/3 guarded
  fallback and `exec`s the Blood binary directly to preserve `isatty(1)` (color, paging,
  interactive prompts) and never replay interactive input. Missing-binary fallback and pre-exec
  flag fallback still run before the direct `exec`. Non-seekable stdin (pipes, FIFOs, sockets),
  `--no-fallback`, and non-UTF-8 arguments also take the direct path (non-UTF-8 arguments are
  passed verbatim as raw bytes).
- **`jq` also falls back on pre-I/O exit 3:** `bjq` answers a missing builtin or a filter it cannot
  compile with `3`, so the `jq` shim applies the same pre-I/O fallback gate to `3` and logs
  `reason=exit3`. Every other shim keeps `3` as the Blood tool's own answer.
- **Live stdout streaming & bounded stderr parking:** On the guarded path, stdout streams live in
  process (even a single NUL byte marks stdout as non-empty and blocks replay). The shim's parked
  stderr buffer is capped at 256 KiB (while `IoChild` drains ready sibling stderr internally during
  each 50 ms stdout poll slice): a run the real tool ends up answering drops Blood's parked
  diagnostics, while any run that does not fall back writes stderr verbatim. Once stdout produces a
  byte or parked stderr exceeds 256 KiB, parked stderr flushes immediately and streams through,
  blocking fallback. On the first stdout write error, the shim flushes any parked stderr, aborts
  the child immediately without draining to EOF, and never falls back (exiting `0` quietly on
  `BrokenPipe`, or `1` on other errors such as `ENOSPC` on `/dev/full`). `SIGPIPE` is suppressed per
  write rather than ignored process-wide, so children never inherit `SIG_IGN`.
- **No-match exit 1 is preserved:** Normal non-zero outcomes such as `rg` no-match (`1`), `fd -q`
  no-match (`1`), `jq -e` false (`1`), or `awk` `exit 1` (`1`) are returned as-is and never retried.
- **Instant bypass (`BLOOD_SHIM_OFF=1`):** Setting `BLOOD_SHIM_OFF=1` in the environment skips every
  Blood tool and runs the upstream command directly.
- **Loop-proof `PATH` search:** `PATH` is split without glob expansion. Every upstream lookup skips
  its own shim directory, any candidate resolving to the running `blood-tools` `FileId`, and any
  other `blood-tools` shim (native symlink, Windows manifest entry, or legacy `0.2.1` shell shim),
  so duplicate shim directories on `PATH` can never infinite-loop.

## Environment variables

| Variable | Meaning |
|---|---|
| `BLOOD_SHIM_OFF=1` | Bypass shims and run the upstream tool on `PATH` directly |
| `BLOOD_SHIM_DIR` | Default shim directory when `--dir` is not passed (`~/.blood/shims`) |
| `BLOOD_SHIM_LOG` | Fallback log file (`~/.local/state/blood/shim-fallback.log`) |
