# ui.desktop

Optional desktop integration sibling package (`namespace ui.desktop`; `caps: []`) providing native file dialogs, dock badge updates, scheme-validated external URL opening, file-manager reveal, bundle-guarded user notifications (with dismissal), clipboard file-URL/PNG access, and the pure-Blood `CredentialHost` credential-storage service. Kept separate from `pkg/ui` so web, mobile, headless, and overlay callers do not pull in desktop frameworks.

## Key files

- `package.blood` — package manifest and per-OS FFI link rules
- `desktop.blood` — public desktop integration API
- `system.blood` — native `Host.Live` layer over `desktop_abi.h` (short-circuits to `Unsupported` on WebAssembly)
- `memory.blood` — deterministic in-memory `Host.Memory` test double and `MemoryDesktopCtrl`
- `cred.blood` — pure-Blood `CredentialHost` service and deterministic in-memory `CredentialHost.Memory` / `MemoryCredentialCtrl` test double
- `cred_abi.h`, `cred_live.blood` — shared native credential C ABI and `CredentialHost.Live` layer over `CredentialSys` (linked backends on macOS via Keychain and Windows via Credential Manager; other Darwin targets such as iOS, simulators, and Catalyst match `@target(os: "macos")` but `package.blood` omits `keychain_darwin.m` outside `macos: Link`; non-Darwin, non-Windows targets fail `CredentialError.Unsupported`)
- `darwin/` — Darwin Keychain shim (`keychain_darwin.m`; linked on macOS with `Foundation` and `Security`)
- `desktop_abi.h`, `desktop_url.h`, `desktop_stub.c` — C ABI header, shared internal URL syntax validator, and `Unsupported` stub linked on Linux
- `mac/` — macOS implementation (`desktop_mac.m`) and native test files (`desktop_mac_test_hooks.h`, `desktop_mac_tests.m`)
- `win/` — Windows C23 Win32/COM implementation (`desktop_win.c`, where dock badges and notifications return `Unsupported`, and `cred_win.c` for Credential Manager via `advapi32`, 2,560-byte secret cap; `CRED_PERSIST_LOCAL_MACHINE` stores entries per current Windows user on the local machine, not roamed and readable by any process of that user, so pick an application-specific `service_name`)
- `desktop_tests.blood`, `cred_tests.blood`, `cred_live_tests.blood` — unit tests

## Check & test

```sh
blood check pkg/ui/desktop/
blood test pkg/ui/desktop/
```

The default suite does not touch a live credential vault (so it also passes in Windows logon sessions without a credential store). The live Windows Credential Manager round-trip is a separate standalone source in [`tools/verify/windows-cred/main.blood`](../../../tools/verify/windows-cred/main.blood) (outside `workspace.blood`); stage it into a disposable copy of `pkg/ui/desktop` and run it under an isolated account with a credential store:

```powershell
$ws = Join-Path $env:TEMP "windows-cred-ws-$PID"
New-Item -ItemType Directory -Force -Path "$ws/pkg/ui" | Out-Null
Copy-Item -Recurse std "$ws/std"
Copy-Item -Recurse pkg/ui/desktop "$ws/pkg/ui/desktop"
Copy-Item tools/verify/windows-cred/main.blood "$ws/pkg/ui/desktop/windows_cred_verify.blood"
$pkg = "$ws/pkg/ui/desktop/package.blood"
$manifest = Get-Content -Raw -LiteralPath $pkg
if (-not $manifest.Contains("    caps: []")) { throw "expected 'caps: []' in staged package.blood" }
Set-Content -LiteralPath $pkg -Value $manifest.Replace("    caps: []", "    caps: [.Stdio, .Clock]") -NoNewline -Encoding ascii
Set-Content -Path "$ws/workspace.blood" -Value 'Workspace { members: ["std", "pkg/ui/desktop"] }'
Push-Location $ws
try {
  $env:BLOOD_STD_STORE = "0"
  blood build --dev ui.desktop.main -o "$ws/windows-cred.exe"
  if ($LASTEXITCODE -ne 0) { throw "windows-cred build failed ($LASTEXITCODE)" }
  & "$ws/windows-cred.exe"
  if ($LASTEXITCODE -ne 0) { throw "windows-cred check failed ($LASTEXITCODE)" }
} finally {
  Pop-Location
  Remove-Item -LiteralPath $ws -Recurse -Force
}
```
