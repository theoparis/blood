# Tools

Repository verification scripts, conformance harnesses, fuzzers, release helpers, and ratchet baselines. Many legacy POSIX `sh` checks are progressively moving into [`apps/bdev/`](../apps/bdev/).

## Standalone harnesses & utilities

| Directory | Purpose |
| --- | --- |
| [`bb/`](bb/) | Opt-in standalone companion backend CLI (`bb.main`) |
| [`bbtool/`](bbtool/) | Standalone backend testing, fuzzing, and benchmarking CLI (`bbtool.main`) |
| [`bconform/`](bconform/) | Conformance harness (`bconform.main`) for checking built CLI binaries |
| [`binsec/`](binsec/) | BINSEC/Rel binary-level constant-time verification (`-sse -checkct`) |
| [`bld/`](bld/) | Opt-in standalone companion linker CLI (`bld.main`) |
| [`blood-swift/`](blood-swift/) | Generates Swift 6 SwiftPM packages from a Blood package's C ABI |
| [`bsqlite-trust/`](bsqlite-trust/) | Coverage-guided libFuzzer + ASan harnesses for `pkg/bsqlite` |
| [`ctgrind/`](ctgrind/) | Dynamic constant-time verification (Valgrind Memcheck) driver |
| [`diff-fuzz/`](diff-fuzz/) | Deterministic cross-backend and incremental-vs-fresh differential fuzzer |
| [`install/`](install/) | POSIX and Windows installer, uninstaller, and Windows packaging scripts |
| [`ldoracle/`](ldoracle/) | Opt-in differential linker oracle test suite (staged workspace; see [`ldoracle/README.md`](ldoracle/README.md)) |
| [`mcp-conformance/`](mcp-conformance/) | MCP server and client harness for `@modelcontextprotocol/conformance` |
| [`mutants/`](mutants/) | Standalone curated semantic mutation-testing catalog and runner (`mutants.main`) |
| [`own-shadow/`](own-shadow/) | Standalone differential checker for `blood --json check` verdicts and answers (`own_shadow.main`) |
| [`prof/`](prof/) | Lightweight Linux `LD_PRELOAD` profiling helpers |
| [`tls-bogo/`](tls-bogo/) | BoringSSL BoGo TLS 1.3 protocol conformance shim for `pkg/tls` |
| [`tls-limbo/`](tls-limbo/) | Pure-Blood verifier for pinned C2SP `x509-limbo` vectors |
| [`ui-preview/`](ui-preview/) | Stages a single-file `ui.App` preview in the browser |
| [`verify/windows-abi/`](verify/windows-abi/) | Native Windows x64 zero-shim EXE and CDylib ABI verification harness |
| [`verify/windows-cred/`](verify/windows-cred/) | Standalone live Windows Credential Manager round-trip verifier for `pkg/ui/desktop` |
| [`wycheproof/`](wycheproof/) | Pure-Blood verifier for pinned C2SP `wycheproof` vectors |

## CI, hygiene & ratchet baselines

- Repo hygiene, folder-shape, silent-clone, symbol, and zero-compatibility gates live in [`apps/bdev/`](../apps/bdev/) (`blood-dev kaizen`).
- `ci-host-test-inputs.tsv` - host-level and mandatory deep/cross-platform test roots read by `blood-dev ci select-tests` and CI `scope`
- `dual-accept-ratchet.tsv`, `folder-shape-ratchet.tsv`, `std-silent-clone-ratchet.tsv`, `symbol-ratchet.tsv` — pinned monotonic baseline tables
- `bootstrap-members.txt` — expected compiler bootstrap package closure

## Bootstrap, release & verification scripts

- `k2-stage2.sh`, `stage-bootstrap-ws.sh` — stage-2 self-hosting verification and bootstrap staging
- `build-linux-compiler-release.sh`, `build-linux-tarballs.sh`, `build-macos-tarball.sh`, `prepare-almalinux8-sysroot.sh`, `linux-glibc228-compat.c` — compiler and tool release builds
- `release-tarball-lib.sh`, `release-readme.sh` - tarball packaging and generated READMEs (tests live in `apps/bdev/release_readme_tests.blood`; archive verification lives in `blood-dev release-check`)
- `win-release-readme.md`, `win-release-smoke.sh`, `win-release-targets.tsv` — Windows release packaging and smoke tests
- `stage-compiler-share-test.sh` — offline checks for release metadata parity, `build-linux-compiler-release.sh` PGO controls, and workflow snippets (`share/` staging lives in `blood-dev stage-compiler-share`)
- `check-packaged-std.sh`, `smoke-linux-compiler-release.sh` - release smoke checks (the real-package gate lives in `blood-dev ci smoke-real-pkg`)
- `dev-x64-oracle.sh` - development backend oracle (the arm64 query gate lives in `blood-dev ci query-arm64-test`)
