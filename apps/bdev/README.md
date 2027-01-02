# bdev

Pure-Blood developer utility replacing ad-hoc shell and PowerShell scripts for building, verifying, benchmarking, and releasing this repository on Linux, macOS, and Windows.

## Build and run

```sh
blood build bdev.main -o target/bdev
./target/bdev --help
```

## Subcommands

| Command | Purpose |
| --- | --- |
| `bootstrap` | 3-stage self-hosting fixed-point verification (`B0 -> B1 -> B2 -> B3`) with streaming BLAKE3 and PE32+/ELF64/Mach-O section-level diffing |
| `verify` | Tiered `check`/`lint`/`test` verification (normal or `--scrub` / nocache) across one or more directories |
| `kaizen` | Repository hygiene, folder-shape, silent-clone, symbol, and zero-compatibility gates |
| `ci` | Run CI suite helpers (`pkg-tests`, `clean-room`, `api-diff`, `ratchet-diff`, `refusals`, `select-tests`, `smoke-real-pkg`, `query-arm64-test`; see `bdev ci --help`) |
| `release-check` | Hermetic ELF64, Mach-O 64, and PE32+ release asset inspection via `pkg/binfmt`, the compiler's `std-store/` modes, and a qemu boot of `-baseline`/`arm64` Linux binaries |
| `release-diff` | Diff `gen-std-sig` outputs (`--old` / `--new` / `--out`), draft a release bundle (`api-diff.txt`, `commits.txt`, `breaking.txt`) against a prior `v*` tag (`--draft` / `--from` / `--root` / `--out`), or validate an `UPGRADE.md` or release-notes draft for UTF-8, NUL bytes, non-emptiness, size, private references, and unreleased tooling (`--check` / `--max-bytes`) |
| `release-fold-migrations` | Fold `releases/migrations/to-X.Y.Z.d/*.blood` fragments (and any existing `to-X.Y.Z.blood`) via `blood rewrite --fold-migration` with `BLOOD_TOOLCHAIN=local` (`--version`, `--root`, `--blood`, `--apply` (Linux/macOS) / `--out`, `--json`) |
| `release-readme` | Print the `README.md` carried by a Linux or macOS release tarball (`--root`, `--channel` `dev` or `stable`; `tools/release-readme.sh` remains until the release-workflow caller swap) |
| `release-smoke` | Smoke-test a Linux compiler release `.tar.gz` archive (optional `--compile-run`) or verify a packaged `std-store` proof (`--check-std`); `tools/smoke-linux-compiler-release.sh` and `tools/check-packaged-std.sh` remain until the release-workflow caller swap |
| `stage-compiler-share` | Stamp compiler release `README.md` and `SKILL.md` documents (`--stamp-doc`), fetch prior-release signatures or sources (`--fetch-prev`), and stage release share artifacts (`--stage`; see `blood-dev stage-compiler-share --help`) |
| `pkg-snapshot` | Opt-in deterministic first-party package snapshot builder, verifier, and `nightly`/`stable` channel promoter (`build`, `verify`, `promote`) |
| `receipt` | Capture and inspect build/test receipts |
| `bench-validate`, `bench-run`, `bench-cli-suite`, `bench-rebuild` | Benchmark manifest validation, execution, and standalone `--dev` rebuild timing |
| `bench-blood-test` | `blood test` latency, RSS, phase-breakdown, `self-edit-build`, and optional 51-test `rivals` runner (all 21 cases) |
| `bench-bsqlite`, `bench-bsqlite-native`, `bench-io-uring`, `bench-scheduler-eval`, `bench-tui-stack` | Dedicated benchmark suite runners for `bsqlite` (vs SQLite and native), `io-uring`, `scheduler-eval`, and `tui-stack` |
| `ab` | Run isolated, interleaved AB/BA benchmarks for two `blood` binaries |
| `strobe` | Interleaved ABBA statistical regression benchmarking over `std.perf.stats` |
| `gen-std-sig`, `gen-errors`, `gen-guide`, `gen-packages`, `check-examples` | Generate stdlib signature, error, and package-catalog tables, stage/check guide cards, and run `skills/blood/examples/` |
| `build-example`, `build-prof` | Build standalone `examples/` packages and Linux `LD_PRELOAD` profiling helpers in `tools/prof` |
| `tls-audit-dump`, `tls-bogo` | Dump reproducible LLVM IR and disassembly for `std.crypto`/`pkg/tls`, and run BoringSSL's BoGo suite against the Blood TLS 1.3 shim |
| `tls-limbo` | Fetch or reuse pinned C2SP/x509-limbo, verify SHA-256, stage/build `tools/tls-limbo`, and run it (`tools/tls-limbo/run.sh` remains until the workflow caller swap) |
| `ui` | Run `pkg/ui` shader parity, Metal library, and Wasm preview helpers (`tools/ui-preview/build.sh` remains until the workflow caller swap) |

## Tests

```sh
blood check apps/bdev/
blood test apps/bdev/
```