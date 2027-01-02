# ipc

**Early pre-alpha and unaudited.** Do not use in production. APIs will change.

Pure-Blood, zero-`unsafe`, zero-FFI, sans-I/O local IPC protocol and framing core
(`namespace ipc`, `caps: []`). Depends on `jsonrpc`, `jsonschema`, and `mcp`.

## Wire format

Every frame begins with a fixed 12-byte header (`HEADER_BYTES`):

| Offset | Size | Field | Notes |
| --- | --- | --- | --- |
| 0 | 4 | magic | `0xB1 0x49 0x50 0x43` |
| 4 | 1 | version | `PROTOCOL_VERSION` (`1`); other values fail `Error.Unsupported` |
| 5 | 1 | flags | bits `0..1`: kind (`0` Request, `1` Response, `2` Stream); `0x04`: `end`; `0x08`: binary tail |
| 6 | 2 | reserved | little-endian `u16`, must be `0` |
| 8 | 4 | len | little-endian `u32` payload length after the 12-byte header |

- **Immediate CSRF rejection:** `Frame.decode` and `Frame.decode_header` reject byte 0 `!= 0xB1`
  with `Error.CsrfRejected` as soon as the first byte arrives, dropping ASCII HTTP requests such
  as `GET ` or `POST` before a full header is read. Mismatches in bytes `1..4` fail
  `Error.InvalidFrame`.
- **Early header checks:** once 12 bytes arrive, `Frame.decode_header` and `Frame.decode` validate
  the header (including rejecting `has_tail` with `len < 4`) and clamp `max_bytes` to
  `min(max_bytes, MAX_EXTENDED_FRAME_BYTES)` (matching `Frame.encode`; standard `MAX_FRAME_BYTES`
  is 16 MiB, hard ceiling `MAX_EXTENDED_FRAME_BYTES` is 64 MiB) before waiting for the payload.
- **Payload and binary tail:** when `0x08` is clear, the payload is UTF-8 JSON. When `0x08` is
  set, the payload is `json_len: u32 LE` followed by UTF-8 JSON bytes and arbitrary raw `tail`
  bytes. `Frame.parse_message` parses `Frame.json` with `pkg/jsonrpc`.

## Tokens and redaction

- **`AuthToken`:** `pub linear struct` wrapping `std.crypto.Secret<[u8; 32]>`. Implicit copies and
  silent drops are refused; consume every token with `AuthToken.wipe`. All-zero tokens are
  rejected via `std.crypto.ct_eq`, `from_hex` wipes its scratch buffer on every exit path,
  `std.Eq` compares with `std.crypto.ct_eq`, and `std.Show` always emits `"<REDACTED>"`.
  `AuthToken.to_hex` returns 64 lowercase hexadecimal characters for writing to a `0600`
  discovery file.
- **`Discovery`:** JSON-serializable metadata (`DISCOVERY_SCHEMA = 1`). `token_hex` is a plain
  `Option<str>` DTO field (not auto-wiped; omitted `token_hex` decodes as `.None`).
  `Discovery.parse_json` validates `token_hex` through `AuthToken.from_hex` (and wipes the
  temporary token). `std.Eq` compares `token_hex` with `std.crypto.ct_eq`, and `std.Show` always
  prints `Some("<REDACTED>")` when `token_hex` is present and `None` otherwise.

## Routing, verbs, and MCP

- `MethodScope.classify` routes `ipc.{hello,subscribe,unsubscribe,verbs}` to `.Transport`,
  `ui.<rest>` to `.Ui`, and `app.<rest>` to `.App`. Verb names are `1..=128` bytes of
  `[a-z0-9_.-]` with no leading, trailing, or consecutive `.` (and `app.<rest>` forbids a `ui.`,
  `app.`, or `ipc.` prefix).
- `VerbSpec.validate` checks the bare name, rejects lone UTF-16 surrogates and duplicate JSON object keys with
  `Error.InvalidVerb` (via `std.json.Value.has_duplicate_keys`), and compiles `params_schema_json`
  (default `{"type":"object"}`) as a JSON Schema object via `jsonschema.Schema.compile`.
- `VerbSpec.to_mcp_tool` and `mcp_tools` parse and validate `params_schema_json` once, then
  preserve the parsed `std.json.Value` as an `mcp.Tool` (`app.<name>`) via `mcp.Schema.from_value`
  (re-encoding may normalize valid JSON escapes; requires top-level `"type": "object"`; an explicit `"{}"` passes
  `VerbSpec.validate` and fails `to_mcp_tool` with `Error.InvalidVerb`). `mcp_tools` returns `[]`
  unless `DomainPolicy` is `.Enabled { allow_mcp: true, .. }`, and rejects duplicate verb names.
