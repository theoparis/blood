# Build targets

Pass a short name or an LLVM triple to `--target` on `blood build`, `blood run` or `blood profile`.
Targets come from `TARGET_PROFILES` in
[`compiler/codegen/target_profile.blood`](../compiler/codegen/target_profile.blood).

## Supported targets

| Short name | Canonical LLVM triple | Outputs (`--emit`) | Status |
|---|---|---|---|
| `macos-arm64` | `aarch64-apple-darwin` | `exe`, `cdylib`, `staticlib`, `dylib`, `ir` | Tested in CI (macOS 15.0 floor); release binary |
| `macos-x64` | `x86_64-apple-darwin` | `exe`, `cdylib`, `dylib`, `ir` | Cross-compile (15.0 floor; no `staticlib`/CI) |
| `freebsd-x64` | `x86_64-unknown-freebsd14.5` | `exe`, `ir` | Experimental |
| `freebsd-arm64` | `aarch64-unknown-freebsd14.5` | `exe`, `ir` | Experimental cross |
| `linux-x64` | `x86_64-unknown-linux-gnu` | `exe`, `cdylib`, `staticlib`, `dylib`, `ir` | Tested in CI (Ubuntu 24.04); release binary |
| `linux-arm64` | `aarch64-unknown-linux-gnu` | `exe`, `cdylib`, `staticlib`, `dylib`, `ir` | Release CI (cross-built, QEMU-smoked) |
| *(triple only)* | `x86_64-unknown-linux-musl` | `exe`, `staticlib`, `ir` | Cross-compile |
| *(triple only)* | `aarch64-unknown-linux-musl` | `exe`, `staticlib`, `ir` | Cross-compile |
| `windows-x64` | `x86_64-pc-windows-msvc` | `exe`, `cdylib`, `dylib`, `ir` | Experimental; tested in CI (`windows.yml`) |
| `windows-arm64` | `aarch64-pc-windows-msvc` | `exe`, `cdylib`, `dylib`, `ir` | Experimental cross (ABI checks) |
| `wasm32-unknown` | `wasm32-unknown-unknown` | `exe`, `cdylib`, `ir` | CI (`ui-preview`); needs `wasm-ld` |
| `wasm32-wasi` | `wasm32-wasip1` | `exe`, `cdylib`, `ir` | Cross-compile (no syscalls linked); needs `wasm-ld` |
| `ios-arm64` | `arm64-apple-ios17.4` | `staticlib`, `ir` | Cross-compile on macOS (Xcode SDK) |
| `ios-sim-arm64` | `arm64-apple-ios17.4-simulator` | `staticlib`, `ir` | Cross-compile on macOS (Xcode SDK) |
| `maccatalyst-arm64` | `arm64-apple-ios17.4-macabi` | `staticlib`, `ir` | Cross-compile on macOS (Xcode SDK) |
| `tvos-arm64` | `arm64-apple-tvos17.4` | `staticlib`, `ir` | Cross-compile on macOS (Xcode SDK) |
| `tvos-sim-arm64` | `arm64-apple-tvos17.4-simulator` | `staticlib`, `ir` | Cross-compile on macOS (Xcode SDK) |
| `visionos-arm64` | `arm64-apple-xros1.1` | `staticlib`, `ir` | Cross-compile on macOS (Xcode SDK) |
| `visionos-sim-arm64` | `arm64-apple-xros1.1-simulator` | `staticlib`, `ir` | Cross-compile on macOS (Xcode SDK) |
| `watchos-arm64` | `arm64-apple-watchos26.0` | `staticlib`, `ir` | macOS cross (Xcode SDK; 26.0+) |
| `watchos-sim-arm64` | `arm64-apple-watchos10.4-simulator` | `staticlib`, `ir` | Cross-compile on macOS (Xcode SDK) |
| `android-arm64` | `aarch64-unknown-linux-android28` | `exe`, `cdylib`, `staticlib`, `dylib`, `ir` | Cross-compile (NDK API 28+) |
| `none-x64` | `x86_64-unknown-none` | `staticlib`, `ir` | Bare ELF (not freestanding yet; needs host C/TLS) |
| `none-arm64` | `aarch64-unknown-none` | `staticlib`, `ir` | Bare ELF (not freestanding yet; needs host C/TLS) |

## Other accepted spellings

- **WebAssembly aliases:** `wasm32` maps to `wasm32-unknown-unknown`; `wasi` and `wasip1` map to `wasm32-wasip1`.
- **Linux triples:** Vendor tokens from `clang -dumpmachine`, `amd64`, and `arm64` are accepted.
- **Apple triples:** Omitted or newer versions normalize to the floor (macOS 15.0 / `darwin24`); lower `macos`/`macosx`, `darwin<N>` and Apple app versions are refused. Override macOS with `MACOSX_DEPLOYMENT_TARGET` ([defaults](blood-defaults.md#macos-version)). `arm64_32`, `arm64e` and 32-bit Apple targets are unsupported.
- **Android triples:** `android` defaults to API 28; `android<N>` is accepted for `N >= 28`. Set `ANDROID_NDK_HOME`, `ANDROID_HOME` or `BLOOD_CC` to build.
- **FreeBSD triples:** [>=14.5 or unversioned](freebsd-bootstrap.md) normalize to 14.5; `freebsd-x64` and `freebsd-arm64` select the CPU.
- **Bare ELF triples:** `-elf` is an accepted environment alias (e.g. `x86_64-unknown-none-elf`, `aarch64-unknown-none-elf`).

## Notes

- `staticlib` works for arm64 Apple and Linux/Android/bare ELF targets (glibc, musl, Bionic; bare `none-x64`/`none-arm64`, not freestanding yet).
- `none-x64` is not freestanding yet: it strips eager hosted `std.rt.*` roots and omits POSIX signal, `mmap`, `environ` and `errno` declarations plus `@llvm.global_ctors`, while still linking the shared per-unit runtime (interim `write` stderr sink, `_setjmp` trap firewall and 17 unresolved C/TLS/pthread references). Without `std.rt.str_{clone,free}_val`, static and inline SSO strings stay on the fast path; retaining a borrowed `str` or dropping a heap `str` routes through `@__blood_rt_trap` (caught by the active `_setjmp` trap firewall in `staticlib`).
- Deferred `none-x64` ABI and C-build assumptions: `--target=x86_64-unknown-none -march=x86-64` keeps the 128-byte SysV red zone enabled (no `noredzone` / `-mno-red-zone`), keeps SSE/SSE2 enabled (while hardware crypto dispatch stays scalar/software with no `cpuid` probes), emits inline 4 KiB stack probes (`"probe-stack"="inline-asm"`, `"stack-probe-size"="4096"`), and builds PIC (`-fPIC`, and `-mllvm -relocation-model=pic` on LTO `ld.lld -r` prelinks). `Ffi.none` `c_sources` currently compile with `__STDC_HOSTED__` = 1 (no automatic `-ffreestanding` or `-nostdlibinc`), and `c_flag_allowed` does not yet admit `-ffreestanding`, `-nostdlibinc`, `-fno-builtin`, `-mno-red-zone`, `-mgeneral-regs-only`, `-msoft-float`, or `-mcmodel=kernel`.
- Linux glibc cross-builds: if Clang lacks a sysroot, set `BLOOD_CC` to a wrapper named `clang` or `<triple>-clang` (no `.sh` suffix) passing `--target=<triple> --sysroot=<dir>` (optional `-B<gcc-dir>`).
- Linux musl isolates `c_sources` via `-nostdlibinc -isystem` (`musl-dev`, native musl, or `BLOOD_MUSL_SYSROOT`); `--emit ir` is host-free.
- Apple app targets (iOS, Mac Catalyst, tvOS, visionOS, watchOS) emit only `staticlib` and `ir`.
- `dylib` (`--emit dylib`) is a hot-reload image paired with a native `--export-rt` host built by the same Blood version.
- WebAssembly links (`exe`, `cdylib`; not `ir`) need `wasm32` Clang and `wasm-ld` (macOS: `brew install llvm lld`; Windows: `winget install LLVM.LLVM` or `scoop install llvm`), or set `BLOOD_CC`/`BLOOD_WASM_LD`.
- See [`guide/ffi.md`](guide/ffi.md) (C, Apple SDK, WebAssembly) and [`windows-bootstrap.md`](windows-bootstrap.md) (Windows).
