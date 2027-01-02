#!/bin/sh
# Build tools/stage0-wasm/stage0.wasm from the current Blood source tree.
#
# Requires:
#   - a Blood compiler able to build for wasm32-wasi (blood on PATH, or BLOOD_BIN)
#   - wasm-ld with wasi-libc for wasm32-wasip1 and libclang_rt.builtins.a
#   - wasm-strip (wabt), optional (skipped if absent)
#
# Override paths with:
#   BLOOD_BIN=/path/to/blood
#   WASM_LD=/path/to/wasm-ld
#   WASI_LIBC=/path/to/libc.a
#   WASI_BUILTINS=/path/to/libclang_rt.builtins.a
#   OUT=/path/to/stage0.wasm
#
# The resulting module is reproducible: repeated builds from the same source
# tree produce byte-identical output.
set -eu

ROOT=$(cd "$(dirname "$0")/../.." && pwd)
cd "$ROOT"

BLOOD_BIN=${BLOOD_BIN:-blood}
WASM_LD=${WASM_LD:-wasm-ld}
WASI_LIBC=${WASI_LIBC:-/usr/share/wasi-sysroot/lib/wasm32-wasip1/libc.a}
WASI_BUILTINS=${WASI_BUILTINS:-/usr/lib/clang/23/lib/wasm32-unknown-wasip1/libclang_rt.builtins.a}
OUT=${OUT:-tools/stage0-wasm/stage0.wasm}
TMP=$(mktemp -d)
trap 'rm -rf "$TMP"' EXIT

if [ ! -f "$WASI_LIBC" ]; then
    echo "wasi libc not found: $WASI_LIBC (set WASI_LIBC)" >&2
    exit 1
fi
if [ ! -f "$WASI_BUILTINS" ]; then
    echo "wasm32 compiler-rt builtins not found: $WASI_BUILTINS (set WASI_BUILTINS)" >&2
    exit 1
fi

cat > "$TMP/wasm-ld" <<EOF
#!/bin/sh
exec "$WASM_LD" "\$@" "$WASI_LIBC" "$WASI_BUILTINS"
EOF
chmod +x "$TMP/wasm-ld"

BLOOD_WASM_LD="$TMP/wasm-ld" \
    "$BLOOD_BIN" build blood.stage0.main --opt z --target wasm32-wasi -o "$TMP/stage0.wasm"

if command -v wasm-strip >/dev/null 2>&1; then
    wasm-strip "$TMP/stage0.wasm" -o "$OUT"
else
    cp "$TMP/stage0.wasm" "$OUT"
fi

echo "built $OUT ($(wc -c < "$OUT") bytes)"
