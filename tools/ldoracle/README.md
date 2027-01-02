# ldoracle

`ldoracle` is the differential linker oracle test suite for a built `bld` binary. It has no runtime
`deps` and zero dependencies on `linker/*`, and uses `pkg/binfmt` as a test-only dependency for
Mach-O load-command traversal.

This directory is an **opt-in workspace**, not a root-workspace member (matching
`tools/blood-swift`, `tools/bconform`, and `tools/bld`). Run it from a disposable checkout layout
containing `std`, `pkg/binfmt`, and `tools/ldoracle`:

```sh
ROOT=/path/to/blood-checkout
WORK=$(mktemp -d)
mkdir -p "$WORK/pkg" "$WORK/tools"
cp -R "$ROOT/std" "$WORK/std"
cp -R "$ROOT/pkg/binfmt" "$WORK/pkg/binfmt"
cp -R "$ROOT/tools/ldoracle" "$WORK/tools/ldoracle"
printf 'Workspace { members: ["std", "pkg/binfmt", "tools/ldoracle"] }\n' > "$WORK/workspace.blood"

BLOOD=/path/to/blood
(
  cd "$WORK"
  "$BLOOD" check --all-errors tools/ldoracle/
  BLD_BIN=/path/to/bld "$BLOOD" test tools/ldoracle/
)
```

Set `BLD_STRICT=1` to fail instead of skipping when optional oracle tools are missing. In the
Wasm32 suite (`m6b_wasm_tests.blood`), once `BLD_BIN` is set, explicit tool overrides (`BLD_BIN`,
`BLD_CC`, `BLD_CXX`, `BLD_WASM_LD`, `BLD_WASM_AR`, `BLD_WASM_JS`, `BLD_WASM_READOBJ`, and
`BLD_BLOOD_BIN`) accept either an existing path containing `/` or a bare executable name in an
absolute `PATH` entry (via `std.sys.which`), and fail when unresolved even when `BLD_STRICT` is
unset. When both `BLD_BIN` and `BLD_STRICT` are unset, the Wasm32 suite skips before resolving the
other overrides; the ELF and Mach-O loaders keep their own tool-resolution rules. Leave
`BLOOD_STD_STORE` unset (or pointing at a sealed std store) when running `m6b_wasm_tests.blood`
with `BLD_BLOOD_BIN`, so the nested `blood build` in its temporary directory can resolve `std`.
