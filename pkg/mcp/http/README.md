# `pkg/mcp/http`

> [!WARNING]
> **The Blood TLS and cryptography used by `pkg/http` are early pre-alpha and unaudited. Do not use
> them in production. Their APIs will change.**

Pure-Blood, zero-`unsafe` Model Context Protocol (MCP) Streamable HTTP package
(`namespace mcp.http`), layered on `pkg/mcp`, `pkg/mcp/client`, `pkg/jsonrpc`, and `pkg/http`:

- **Sans-I/O server and SSE framing core** (`Server`, `Request`, `Response`, `SseDecoder`,
  `format_sse_message`, `format_sse_keepalive`): zero `needs` (no sockets, clock, or randomness).
- **Live Streamable HTTP client** (`Client`, `Client.Config`, `Client.Error`): drives
  `mcp.client.Client` over a caller-provided `http.Client` and `std.sys.Clock` (following the
  `pkg/otel/http` pattern). Never opens sockets directly.
- **Live `pkg/http` server adapter** (`Server.handle_http`, `Server.finish_http_response`,
  `Server.http_config`, `from_http_request`, `to_http_response`, `to_http_response_head`,
  `mint_session_id`, `register_routes`): bridges `http.Request` / `http.Response` /
  `http.ResponseHead` and `mcp.http.Server`.

`pkg/mcp/http` declares `caps: [.Clock, .Fs, .Net, .Process, .Random, .Scheduler]` to match its
`pkg/http` dependency, and has no `provide` sites of its own.

## TLS providers (`http.Tls`, `http.tls`, `tls.awslc`)

`mcp.http.Client` depends only on the `http.Client` service. Callers choose the transport and TLS
layer in `provide { ... }`:

- `http.ClientFetch` / `http.Client.Live` / `http.Client.Reactor` require `tls.Tls` (for example
  `tls.Unaudited` from `pkg/tls` for non-production use, or `pkg/tls/awslc` where the AWS-LC
  backend is provided).
- Lower-level `http.HttpStream` callers use `http.Tls` (`http.tls.Live` or `http.TlsNone`).
- `Client.Config.client_fetch_config()` enables `allow_http` and `allow_private_ips` only for a
  valid cleartext IPv4 loopback literal (`http://127.0.0.1[:port]...`, without userinfo or
  fragment); all other endpoints keep `http.ClientFetchConfig.default()` (HTTPS-only, global IPs).
  Because `ClientFetchConfig` applies scope-wide to its `http.ClientFetch` layer, keep it dedicated
  to the MCP client.

## Live client (`mcp.http.Client`)

- **Dual-era Streamable HTTP:** `2026-07-28` and legacy `2025-03-26` / `2025-06-18` / `2025-11-25`.
  Sends `Content-Type: application/json`, `Accept: application/json, text/event-stream`,
  `MCP-Protocol-Version` (omitted only on `initialize`), `Mcp-Session-Id` (legacy, captured from
  `initialize`, committed only once `initialize` settles as ready, rejecting duplicates),
  `Mcp-Method` and `Mcp-Name` (`2026-07-28` SEP-2243, from `SendContext.mcp_name`), and
  caller/`x-mcp-header` (`RequestOptions.headers`) entries. Rejects framing headers (`Host`,
  `Content-Length`, `Transfer-Encoding`), CR/LF/control characters in header values, and spaces or
  non-ASCII bytes in bearer tokens.
- **Responses:** handles `200 application/json`, `200 text/event-stream` (incremental SSE framing in
  strict receive order; empty-data priming events are skipped, and notifications/progress are
  buffered for `Client.take_events` up to `max_buffered_events` (default `1_024`) and
  `max_buffered_event_bytes` (default `16_777_216`, 16 MiB), dropping newest non-reply events when
  either cap is reached without ever dropping the call's reply; total wire bytes per SSE response
  are capped by `max_sse_response_bytes`, default `67_108_864`, 64 MiB), and `202 Accepted` for
  notifications. If an SSE stream ends before the request's reply arrives, the
  call fails immediately with `mcp.client.Error.Kind.ReplyLost`.
- **`Auto` probe:** probes `server/discover` with `min(5s, startup_timeout / 3)` (or `5s` when
  `startup_timeout` is `.None`). **Never** treats `408` or `429` as legacy. Falls back to legacy
  `initialize` on `400`/`404`/`405` or legacy JSON-RPC errors (`-32601`/`-32602`/`-32600`), and on
  probe timeout or `5xx`. Timeout and `5xx` fallbacks leave `Client.cacheable_prior()` as `.None` so
  silence and `5xx` are never cached as legacy, and preserve the original probe error in
  `Client.Error.inner` (with the legacy failure in `fallback_error`) if fallback also fails.
- **Safe-on retries:** reuses `mcp.client.RetryPolicy` (default 2 retries: `250 ms`, `1 s`; opt out
  with `mcp.client.RetryPolicy.disabled()`). Retries connect and idempotent read calls on `408`,
  `429`, `5xx` (except `501`), and transient transport errors, honoring `Retry-After` (via
  `http.parse_retry_after_ns`) bounded by the remaining deadline and `max_retry_delay` (default
  `60s`; a larger `Retry-After` stops retrying immediately and returns the error with `retry_after`
  preserved). **Never** retries a `MayHaveRun`
  `tools/call` (or non-idempotent `Client.request`).
- **Timeouts (`Option<Duration>`):** `30s` `startup_timeout`, `15s` `read_timeout`, `30s`
  `list_all_timeout`, `call_timeout` (`idle: 5m`, `total: .None`), and `1s` `delete_timeout` for
  best-effort legacy session `DELETE` on `Client.close` (reuses the last `Authorization` header and
  never triggers token refresh).
- **Auth and session expiry:** `401` and `403` fail with `Execution.NotStarted` and preserve
  `WWW-Authenticate` on `Client.Error.www_authenticate` (multiple headers joined with `", "`) for
  `pkg/mcp/oauth`. Legacy `404` (and uninitialized `400`) session expiry clears `session_id` and
  returns `HttpKind.SessionExpired`.
- **Secret redaction:** `Show` on `Client.Config` redacts `bearer` and `Authorization`,
  `Proxy-Authorization`, and `Cookie` header values; `Show` on `Client` prints only `has_auth`.

## Live server adapter (`pkg/http`)

- `Server.http_config()` returns an `http.Config` matching `max_message_bytes`, `max_header_bytes`,
  and `max_headers` (replacing `pkg/http`'s 1 MiB / 32-header defaults).
- `from_http_request` copies every header line in wire order (preserving duplicates so `Server`
  rejects duplicate `Origin`, `Host`, `Content-Type`, `MCP-Protocol-Version`, `Mcp-Session-Id`,
  `Mcp-Method`, `Mcp-Name`, and `Mcp-Param-*`) and rejects bodies above `max_body_bytes` with
  `Error.Kind.BodyTooLarge` before copying.
- `Server.handle_http` enforces `max_headers` (`431`), `max_message_bytes` (`413`), and UTF-8 header
  decoding (`400`), supplies `std.sys.Clock.now()`, and calls `mint_session_id()` (128 bits from
  `std.sys.Random`, 32 lowercase hex chars) only when a legacy `initialize` arrives.
- Synchronous handlers (for example `http.Routes.Compiled.dispatch` or a plain
  `http.Router`) call `Server.finish_http_response` (returning
  `application/json` via `take_json_reply` with `2026-07-28` error-status mapping when no call
  notifications were emitted, or `200 text/event-stream` via `take_stream_frames` otherwise).
  Streaming `http.Exchange` handlers
  (including incremental `POST` SSE and legacy `GET` SSE listen streams) use `to_http_response_head`
  with `http.Outcome.Pull` / `http.Outcome.Sse`, `Server.take_stream_frames`, and
  `Server.disconnect`.
- **Session and extension bridge (`Server.with_session`, `Server.request_id`):** call
  `Server.with_session(stream_id) { sess, call => ... }` to invoke `mcp.Session` helpers that are
  not wrapped directly on `Server`, including `subscriptions/listen` (`ack_subscription`,
  `notify_subscription*`, `close_subscription`), `Session.log_call`, and extension packages
  (`mcp.tasks`, `mcp.skills`, `mcp.events`). Outbound frames are drained and routed into the stream
  on both normal return and failure, marking the stream finished when a reply is queued.
  `Server.request_id(stream_id)` returns the opening JSON-RPC wire `id` for an active call stream.

## Supported server protocol surface

- **Dual-era Streamable HTTP:** `2025-06-18`, `2025-11-25`, and `2026-07-28` (set
  `Server.Config.era = .ModernOnly` to disable legacy sessions and return `405` with `Allow: POST`
  on `GET` and `DELETE`). Deprecated HTTP+SSE (`2024-11-05`), JSON-RPC batching, and `Last-Event-ID`
  resumption (removed in `2026-07-28`, SEP-2575) are intentionally excluded.
- **Stateless `2026-07-28` isolation (SEP-2567):** every `2026-07-28` `POST` runs against its own
  fresh `mcp.Session` keyed by a monotonic `stream_id: u64`. Concurrent clients sending identical
  JSON-RPC IDs never collide, `saw_modern` never leaks across requests, and `Mcp-Session-Id` is
  never minted or required.
- **Legacy `Mcp-Session-Id` sessions (`2025-06-18`, `2025-11-25`):** stored in a `std.BTreeMap`,
  bounded by `max_sessions` (default `1_024`, `503` when full after eviction) and `session_ttl_ns`
  (default 30 minutes). `DELETE` removes the session, closes its active streams, and returns `204`.
  `Server.disconnect` cancels unfinished legacy calls directly via `mcp.Session.cancel` to free
  their in-flight slot.
- **DNS rebinding protection:** `OriginPolicy` defaults to `.LoopbackOnly` (`localhost`,
  `127.0.0.1`, `[::1]`, ports `1..=65535`). Missing `Origin` is allowed for non-browser clients.
  Duplicate or CTL-bearing `Host` headers are rejected (`403`), as are requests without a `Host`
  header under `.LoopbackOnly` (even when `allowed_hosts` is empty).
- **HTTP and SEP-2243 header validation:** enforces `max_headers` (`128`), `max_header_bytes`
  (`65_536`), `max_streams` (`1_024`), `max_listen_streams_per_session` (`4`),
  `max_stream_buffer_bytes` (16 MiB; drops notifications when full, never final replies),
  `max_message_bytes` (16 MiB, `413`), `Content-Type: application/json` (`415`), `Accept` (`406`),
  `MCP-Protocol-Version`, `Mcp-Method`, `Mcp-Name`, and `Mcp-Param-*` (`x-mcp-header`,
  last-key-wins).

## Design decisions and trade-offs

- **One package (`pkg/otel/http` pattern):** `pkg/mcp/http` wires directly onto `pkg/http` instead
  of splitting out a separate `mcp.http.io` package, while keeping `Server` and `SseDecoder` free of
  I/O effects (`needs`).
- **Why `SseDecoder` and `format_sse_message` stay here:** `pkg/http`'s `http.SseParser` hardcodes
  `SSE_LINE_MAX` at 1 MiB and `SSE_DATA_MAX` at 4 MiB (below MCP's configurable 16 MiB default
  `max_message_bytes`), and both `http.SseParser` and `http.SseWriter` expose `std.bytes.Bytes` in
  their public API. Keeping `mcp.http.SseDecoder` preserves configurable per-event bounds,
  `Vec<u8>`/`[u8]` public signatures, and strict rejection of embedded CR/LF with no `id:` field.
- **No `std.bytes.Bytes` in `pub` signatures:** request/response bodies and SSE frames use
  `Vec<u8>` and `[u8]`.
- **Single-value header discipline:** duplicate `Origin`, `Host`, `Content-Type`,
  `MCP-Protocol-Version`, `Mcp-Session-Id`, `Mcp-Method`, `Mcp-Name`, or recognized `Mcp-Param-*`
  headers are rejected rather than picking the first or last value.
- **Per-request `Catalog` clone on `2026-07-28`:** each stateless request constructs a fresh
  `mcp.Session` from `Server`'s stored `Session.Config` and `Catalog` snapshot for strict isolation.
- **Honest `pkg/http` limitations:**
  - `http.ClientFetch` buffers the entire response body inside `http.Client.open` (capped by
    `max_response_bytes`, set to `max_message_bytes`), so SSE events are delivered after the server
    finishes the response rather than chunk-by-chunk, and a long SSE stream's total wire size is
    capped at `max_message_bytes` plus SSE framing headroom. Provide `http.Client.Reactor` for
    incremental chunk streaming and keep-alive pooling; note that `http.Client.Live` and
    `http.Client.Reactor` do not enforce `ClientRequest.max_response_bytes` on `open`, so
    `mcp.http.Client` enforces `max_sse_response_bytes` and `max_buffered_event_bytes` itself (and
    every non-empty SSE chunk, including comments, refreshes the idle timer).
  - `http.Client.open` enforces `ClientTimeout` (`connect_ms`, `headers_ms`, `idle_ms`, `total_ms`)
    at millisecond granularity (`0` disables a phase). Per-chunk idle resets are enforced by the
    underlying `http.Client` layer's `idle_ms` plus `Client`'s loop check on each returned chunk;
    `http.Client.read_body` does not accept a separate per-call deadline argument.
  - `http.ClientFetch` is single-hop (no automatic redirects); neither
    `http://localhost` nor `http://[::1]` is enabled by `client_fetch_config()`.
  - `mcp.http.Client` does not open a background legacy `GET` SSE listen stream for unsolicited
    server-initiated notifications; `POST` SSE responses are handled directly.
