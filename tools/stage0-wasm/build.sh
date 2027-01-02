#!/bin/sh
# Build tools/stage0-wasm/stage0.wasm from the current Blood source tree.
#
# Requires:
#   - a Blood compiler able to build for wasm32-wasi (blood on PATH, or BLOOD_BIN)
#   - wasm-ld with wasi-libc for wasm32-wasip1 and libclang_rt.builtins.a
#   - wasm-strip (wabt), optional (skipped if absent)
#
# Blood discovers wasi-libc and libclang_rt.builtins.a automatically; override with:
#   BLOOD_WASI_LIBC=/path/to/libc.a
#   BLOOD_WASI_BUILTINS=/path/to/libclang_rt.builtins.a
#   BLOOD_WASI_SYSROOT=/path/to/wasi-sysroot
#   BLOOD_WASM_LD=/path/to/wasm-ld
#   BLOOD_BIN=/path/to/blood
#   OUT=/path/to/stage0.wasm
#
# The resulting module is reproducible: repeated builds from the same source
# tree produce byte-identical output.
set -eu

ROOT=$(cd "$(dirname "$0")/../.." && pwd)
cd "$ROOT"

BLOOD_BIN=${BLOOD_BIN:-blood}
OUT=${OUT:-tools/stage0-wasm/stage0.wasm}
TMP=$(mktemp -d)
trap 'rm -rf "$TMP"' EXIT

"$BLOOD_BIN" build blood.stage0.main --opt z --target wasm32-wasi -o "$TMP/stage0.wasm"

if command -v wasm-strip >/dev/null 2>&1; then
    wasm-strip "$TMP/stage0.wasm" -o "$OUT"
else
    cp "$TMP/stage0.wasm" "$OUT"
fi

echo "built $OUT ($(wc -c < "$OUT") bytes)"
