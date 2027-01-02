# `mcp.client`

Pure-Blood, zero-unsafe, sans-I/O dual-era Model Context Protocol (MCP) client core
(`namespace mcp.client`, `caps: []`), layered directly on `pkg/mcp` and `pkg/jsonrpc`.

`Client` mirrors `mcp.Session`: callers queue requests, drain encoded `Outbound` frames with
`take_outbound()`, write them over a transport (stdio, Streamable HTTP, or `mcp.testing.Pair`), and
pass each inbound JSON-RPC message to `feed()` in arrival order to receive typed `Event` values.

## Supported protocol revisions

- **Modern (`2026-07-28`):** stamps `_meta["io.modelcontextprotocol/protocolVersion"]`,
  `io.modelcontextprotocol/clientCapabilities` (with per-request override via
  `RequestOptions.capabilities`), and optional `io.modelcontextprotocol/clientInfo`. Supports
  `server/discover`, `CacheHint` (`ttlMs`, `cacheScope`), open `resultType` (`complete`,
  `input_required`, and `Other`), and optional `Prior` hints.
- **Legacy handshake (`2025-11-25` offered):** accepts `2024-11-05`, `2025-03-26`, `2025-06-18`,
  and `2025-11-25` in `initialize` replies, stores the negotiated wire version string, and emits
  `notifications/initialized`.
- **Auto (default):** probes with `server/discover` first, falling back to legacy `initialize` on
  JSON-RPC `-32601`, `-32602`, or `-32600`, on a `DiscoverResult` without `2026-07-28` that lists
  an accepted handshake-era version, or when the caller calls `Client.probe_timed_out()`. Use
  `classify_http_probe(status, body)` for HTTP-level probe responses.

## Design decisions and trade-offs

- **Sans-I/O core (`caps: []`):** `Client` owns no sockets, child processes, clocks, or timers.
  `CallTimeout` and `RetryPolicy` are plain data structs consumed by transport runners. This keeps
  the state machine deterministic and directly testable against `mcp.Session` via
  `mcp.testing.Pair`.
- **Dual-era without JSON-RPC batching or HTTP+SSE:** supports both handshake-era (`2024-11-05`
  through `2025-11-25`) and `2026-07-28` servers. Never sends JSON-RPC batches and rejects inbound
  batches with `Event.InvalidMessage`.
- **No `sampling`, `roots`, or client-side `logging`:** all three are deprecated in MCP
  `2026-07-28` (SEP-2577). On handshake-era sessions, `Client` answers server-initiated `ping` with
  `{}` and rejects other server-initiated requests (such as `sampling/createMessage`) with
  `-32601`. On `2026-07-28`, inbound server-initiated requests are dropped without replying, per
  the spec.
- **Strict receive-order dispatch:** `feed()` processes exactly one JSON-RPC message per call. A
  `notifications/progress` arriving immediately before the final response in the same read batch is
  always yielded before the response settles.
- **Pre-send `CallId` and open routing metadata:** every request method returns its `CallId`
  (exposing a monotonic `i64` wire ID starting at `1`) synchronously before `take_outbound()`.
  `SendContext` carries `mcp_name` (caller-overridable for any method, not a closed table) and
  `headers`. `validate_mcp_headers` and `extract_mcp_headers` validate RFC 9110 `1*tchar`
  `x-mcp-header` annotations and project `Mcp-Param-*` headers without forcing a schema scan on
  stdio transports.
- **`Execution { NotStarted, MayHaveRun }` and no hidden retries:** `take_outbound()` marks drained
  requests as sent. `close()` marks drained calls `MayHaveRun` and unsent calls `NotStarted`,
  failing each pending call once. `stream_ended()` immediately fails a call with `ReplyLost` and
  `MayHaveRun`. `Error.is_transient()` classifies retryable errors (`408`, `429`, `5xx` except
  `501`, and `Transport` when `NotStarted`), leaving retry policy to the runner.
- **`401`/`403` and `408`/`429` are never legacy:** `classify_http_probe` returns `.Auth` for
  `401`/`403` and `.Transient { allow_legacy_fallback: false }` for `408`/`429` so auth failures,
  timeouts, and rate limits are never misclassified as handshake-era servers. For `5xx`, it sets
  `allow_legacy_fallback: true` so a runner may try legacy on a fresh transport without caching it.
- **No hidden cache or relist:** `Client` surfaces `Option<CacheHint>` and `Event.ListChanged`
  directly and never caches responses or issues a hidden `tools/list` before `tools/call`. Requests
  for unadvertised capabilities are still sent; callers may inspect `Client.capabilities()`.
- **Tolerant, lossless decoding and no client-side JSON Schema validation:** `tools/list` decodes
  each tool independently, recording malformed entries in `ToolPage.skipped` instead of failing the
  page. `output_schema` is a loose `Option<mcp.JsonObject>` and `structuredContent` accepts any
  `mcp.JsonValue` (SEP-2106). `tools/call` forwards `arguments` verbatim without validation or
  coercion, and `Content.Unknown` / `CallOutcome.Other` preserve unknown wire extensions.
- **Cancellation:** `Client.cancel(id, reason)` removes `id` from the pending table, drops its
  frame if still unsent, and otherwise queues `notifications/cancelled` (never for `initialize`).
- **Direct `pkg/jsonrpc` framing:** `Client` calls `pkg/jsonrpc` parse/encode helpers directly and
  tracks pending calls in `std.BTreeMap<i64, PendingRequest>` rather than wrapping
  `jsonrpc.Client`.
