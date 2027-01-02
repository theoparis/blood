# Blood on Windows

Windows x86-64 (`x86_64-pc-windows-msvc`) is experimental in `0.x`. Blood runs there as a native
program: no MinGW, no POSIX layer, no C shims.

| Part | State |
|---|---|
| Compiler, `std` and command line | On 22 December 2026, CI built the compiler on Windows until two stages matched byte for byte, installed the packaged archive, and built, tested and ran a new program. |
| Desktop apps with `pkg/ui`, the full test suites, the C ABI proofs | Passed on an earlier compiler. Not run again since its store was rewritten. |
| Windows on ARM64 | Cross-compiles. On one laptop, 0.0.22 [passed the ABI checks and built Blood](https://github.com/anomalyco/blood/issues/3610). Not run in CI. |

If the [latest release](https://github.com/anomalyco/blood/releases/latest) has
`blood-<version>-windows-x86_64.zip`, [install it](#install-it); otherwise build from source.

## What you need

- **64-bit Windows 10/11** on x86-64 (`BLOOD_CPU=x86-64` without AVX2).
- **LLVM:** Clang 16+ and `lld-link.exe` (`winget install LLVM.LLVM` or `scoop install llvm`), on
  `PATH` or in the usual Scoop, LLVM or Visual Studio directory. Set `$env:CC` (`bootstrap.ps1`)
  and `$env:BLOOD_CC` (`blood`) for another `clang.exe`; Windows uses `clang.exe`, not in-process
  `LLVM-C.dll`. Linking `--target wasm32-wasip1` (or `wasm32-unknown-unknown`; not `--emit ir`)
  also needs `wasm32` Clang and `wasm-ld.exe`: `blood` checks `$env:BLOOD_WASM_LD`, a `BLOOD_CC`
  sibling, `wasm-ld-23` then `wasm-ld` on `PATH`, then those directories.
- **Visual Studio Build Tools** (C++ desktop workload, Windows 10/11 SDK; add
  `Microsoft.VisualStudio.Component.VC.Tools.ARM64` for ARM64).
- **PowerShell 7** (`pwsh`) for packaging, install and ABI commands (both install scripts also run
  in Windows PowerShell 5.1).
- **A checkout with LF line endings and no symlinks:**

  ```powershell
  git clone -c core.autocrlf=false -c core.eol=lf -c core.symlinks=false https://github.com/anomalyco/blood.git
  ```

## Build it from source

The first compiler comes from a machine that already runs Blood.

1. On macOS, Linux or WSL2, write the compiler's LLVM IR from a checkout. No Clang is needed there;
   `bootstrap.ps1` runs it on Windows:

   ```sh
   blood load --stage-only .
   blood build blood.drive.main --emit-ir --target x86_64-pc-windows-msvc -o ir-win
   ```

2. Copy `ir-win` to Windows. Open Visual Studio's x64 Native Tools prompt (its plain developer prompts
   target 32-bit x86), start `powershell`, and build the first compiler:

   ```powershell
   powershell -File ir-win\bootstrap.ps1
   $seed = (Resolve-Path .\ir-win\blood0.exe).Path
   ```

3. In a Windows checkout, build the real compiler, `bdev`, and its standard library:

   ```powershell
   & $seed load --stage-only .
   & $seed build blood.drive.main -o .\blood.exe
   .\blood.exe build --std-store .\std-store
   $env:BLOOD_STD_STORE = (Resolve-Path .\std-store).Path
   .\blood.exe build bdev.main -o .\bdev.exe
   $env:PATH = (Get-Location).Path + ';' + $env:PATH
   ```

`blood` now works in this window from any directory.

To verify reproducibility, run three more stages (the last two must match):

```powershell
.\bdev.exe bootstrap --seed .\blood.exe --out-dir .\target\bootstrap
```

## Install it

For a release, download, inspect and run
`https://raw.githubusercontent.com/anomalyco/blood/HEAD/tools/install/install.ps1`
(`pwsh -File install.ps1 -Version latest`, or `-Version X.Y.Z`).

From a local build, package and install:

```powershell
$version = ((& .\blood.exe --version) -split '\s+')[1]
pwsh -File tools/install/package-windows.ps1 -Version $version -BloodExe .\blood.exe `
    -BdevExe .\bdev.exe -StdStoreDir .\std-store -OutDir .\dist
pwsh -File tools/install/install.ps1 -ArchivePath "dist\blood-$version-windows-x86_64.zip" `
    -ChecksumsPath dist\SHA256SUMS.txt
```

The installer verifies SHA-256, needs no admin rights, installs to
`%LOCALAPPDATA%\Programs\Blood`, and adds `bin` to user `PATH` (open a new window). Pass
`-InstallRoot <dir>` or `-NoPathUpdate` to override. Unset `BLOOD_STD_STORE` if set above so
`blood` uses the installed library.

## Write a program

```powershell
blood new hello
cd hello
blood test
blood build hello.main -o hello.exe
.\hello.exe
```

`blood build` links with `lld-link.exe` against UCRT and embeds a manifest for UTF-8, long paths
and per-monitor scaling (desktop apps). For a C-callable DLL:

```powershell
blood build my_lib --emit cdylib --emit-header my_lib.h -o my_lib.dll
```

## Check a change

- **ABI:** `std/os/sys_abi_tests.blood` compares the struct layouts and constants in `std` with the
  Windows 11 SDK headers, for x86-64 and ARM64.
- **Runtime and C calls:** `tools/verify/windows-abi/` builds a program and a DLL, then exercises output,
  clocks, threads, allocation, traps and C calls.

  ```powershell
  pwsh -File tools/verify/windows-abi/run_proof_windows.ps1 -BloodExe C:\path\to\blood.exe
  ```

- **Full bootstrap:** run `.github/workflows/windows.yml` with `cold_bootstrap=true` for the
  [release](releasing.md#windows) archive.

## Where the code is

| Area | Where |
|---|---|
| Memory, threads and traps | `std/rt/win32.blood` |
| Files, processes, network and console | `std/sys/pal/win/`, `std/sys/win_process/` |
| Finding Clang, linking, the embedded manifest | `compiler/drive_core/toolchain/` |
| Desktop UI: Direct3D 12, DirectWrite, accessibility | `pkg/ui/win/` |
| Installer and packaging | `tools/install/` |
