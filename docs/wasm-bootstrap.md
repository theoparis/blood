# WebAssembly Bootstrap (`stage0.wasm`)

Blood bootstraps from a single target-independent WebAssembly module,
`stage0.wasm`, committed at `tools/stage0-wasm/stage0.wasm`. It runs under any
WASI Preview 1 runtime (for example `wasmtime`), emits LLVM IR for any target,
and the host's own `clang` turns that IR into a native stage1 compiler. No
per-OS/per-arch prebuilt compiler archive is needed.

## What `stage0.wasm` is

`stage0.wasm` is the full Blood compiler frontend and IR emitter, built for
`wasm32-wasip1` from the minimal entry point `blood.stage0.main`
(`compiler/drive/stage0_main.blood` + `compiler/drive/stage0.blood`). It only
supports emitting LLVM IR (no native codegen, no linking, no libLLVM):

```
stage0 <root> <entry> <target> <out-dir> [--db <dir>]
```

It runs the normal query pipeline (`qv2_run` with `Command.Build { emit_ir:
true }`), writes the `.ll` shards, `MANIFEST.txt`, and `bootstrap.sh` (with the
target's `clang` flags) into `<out-dir>`. Host-only libLLVM loading and `clang`
probe signing are skipped on `.Wasm`, so `cc:` in `MANIFEST.txt` is the
portable target-only digest (it differs from a native compiler's probed `cc:`
digest, while every `.ll` shard and cflag is identical) and `cc-path:` is the
default `/usr/bin/clang` since no host `PATH` exists inside the sandbox.
`bootstrap.sh` falls back to `clang` when `cc-path` is not found.

## Bootstrap flow

```mermaid
flowchart LR
  W["tools/stage0-wasm/stage0.wasm<br/>(committed, wasm32-wasip1)"] -->|"wasmtime run --dir=/ ..."| IR["host .ll shards<br/>+ MANIFEST.txt + bootstrap.sh"]
  IR -->|"host clang (bootstrap.sh)"| S1["native stage1 compiler"]
  S1 -->|"blood build"| S2["native stage2 compiler"]
  S2 -->|"blood build"| S3["native stage3 compiler"]
```

Because `stage0.wasm` is target-independent, cross compilation to targets
that are not the build host (for example `x86_64-apple-macosx15.0` or
`x86_64-unknown-freebsd14.5`) works the same as host compilation: pass the
target triple to `stage0`, then compile the emitted `.ll` on any host with a
matching `clang`.

### Running it

```sh
# 1. Emit host LLVM IR for the full compiler (blood.drive.main) with stage0.wasm
mkdir -p /tmp/stage0-db
wasmtime run --dir=/ \
  tools/stage0-wasm/stage0.wasm \
  /path/to/blood-repo \
  blood.drive.main \
  aarch64-unknown-linux-gnu \
  /tmp/stage0-ir \
  --db /tmp/stage0-db

# 2. Compile and link the emitted shards with the host clang.
#    bootstrap.sh always writes `blood0` into its own directory and ignores flags.
sh /tmp/stage0-ir/bootstrap.sh

# 3. Self-host from blood0 (full CLI because we emitted blood.drive.main)
/tmp/stage0-ir/blood0 build blood.drive.main -o /tmp/blood-stage2
```

`<entry>` is a Blood entry symbol (such as `blood.drive.main` or
`blood.stage0.main`), not a file path. `bootstrap.sh` contains the exact
`clang` invocation and flags for the requested target (extracted from the
emitted manifest) and always links `blood0` into `/tmp/stage0-ir/blood0`.

If you instead emit `blood.stage0.main`, then `/tmp/stage0-ir/blood0` is a
native `stage0` binary that only accepts `<root> <entry> <target> <out-dir>
[--db <dir>]` — it does not support `build` or other `blood` subcommands.

## Building `stage0.wasm` from source

`stage0.wasm` needs a Blood compiler that can build for `wasm32-wasi`, plus
`wasi-libc` and `libclang_rt.builtins.a` for `wasm32-wasip1`, and `wasm-ld`.
The committed build script is `tools/stage0-wasm/build.sh`:

```sh
sh tools/stage0-wasm/build.sh
```

It runs `blood build blood.stage0.main --opt z --target wasm32-wasi`, then
strips the module with `wasm-strip`. Blood's WASI executable link path discovers
and appends `wasi-libc`'s `libc.a` and Clang's `libclang_rt.builtins.a`
automatically (see `compiler/drive_core/toolchain/wasi_sysroot.blood`), so no
linker wrapper is required: `BLOOD_WASI_LIBC`, `BLOOD_WASI_BUILTINS`, and
`BLOOD_WASI_SYSROOT` override the default locations
(`/usr/share/wasi-sysroot/lib/wasm32-wasip1/libc.a` and Clang's resource dir).
The result is reproducible: repeated builds from the same tree produce
byte-identical modules.

### Size and build options

Measured with `blood build --target wasm32-wasi blood.stage0.main`:

| Build | `.wasm` | `.wasm` stripped | `zstd -19` |
|---|---:|---:|---:|
| `--dev` | 79.0 MB | 73.0 MB | 19.2 MB |
| release (default `-O3`) | 37.4 MB | 38.2 MB | 9.7 MB |
| `--opt s` | 30.0 MB | 30.0 MB | 7.8 MB |
| **`--opt z` (committed)** | **23.4 MB** | **23.4 MB** | **6.8 MB** |
| `--opt z` + `wasm-opt -Oz` | 21.6 MB | 21.6 MB | 6.6 MB |

`--opt z` is what is committed. `wasm-opt` shaves only ~8% more and takes ~35 s
at 100% CPU, so it is not used.

### Updating the committed module

Commit a new `stage0.wasm` in the same change as any compiler change that
changes what `stage0.wasm` accepts or emits (for example new target syntax,
new package syntax, or new stdlib surface). The file is small enough for git
(`.gitattributes` already marks `*.wasm` as binary). Verify after updating:

```sh
# Wasmtime run on a sample app
wasmtime run --dir=/ tools/stage0-wasm/stage0.wasm \
  /path/to/app app.main aarch64-unknown-linux-gnu /tmp/out --db /tmp/db
```

## Measurement notes

On a 10-core host, the committed `--opt z` module (23.4 MB, ~30k functions):

- `wasmtime` on a small app: ~2.5–4 s to emit 19 IR shards.
- `wasm2c --num-outputs=32`: ~5 s, 644 MB C; `clang -O0 -c -P 4` on all 32
  shards: ~65 s; linked with a POSIX host shim the resulting native binary
  emitted byte-identical `.ll` shards and `MANIFEST.txt` to `wasmtime`.
- The default stack size is 8 MiB (`WASM_DEFAULT_STACK_SIZE`); 1 MiB traps
  inside the query resolver.
