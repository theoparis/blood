# `pkg/mcp` and `pkg/mcp/stdio`

Pure-Blood, zero-`unsafe`, sans-I/O Model Context Protocol (MCP) server core (`namespace mcp`,
`caps: []`) layered on `pkg/jsonrpc`, paired with a thin newline-delimited JSON-RPC transport
(`pkg/mcp/stdio`, `namespace mcp.stdio`, `caps: [.Stdio]`).

Instead of storing callbacks or erasing effects behind a trait, `mcp.Session` answers protocol
requests (`server/discover`, `initialize`, `ping`, cached `*/list`, `logging/setLevel`) directly
and yields typed `mcp.Event` values to your own loop. Handlers run with arbitrary `needs`, `fails`,
mutable local state, and `std.mem.Arena`.

## Supported protocol surface

- **Versions (dual-era):** `2025-06-18`, `2025-11-25`, and `2026-07-28` (default/latest).
  - *Modern era (`2026-07-28`, `Version.Era.Modern`):* stateless and handshake-free. Every request
    carries `params._meta["io.modelcontextprotocol/protocolVersion"]` and required
    `params._meta["io.modelcontextprotocol/clientCapabilities"]` (plus optional `clientInfo` and
    `logLevel`, surfaced on `RequestMetadata` alongside `client_capabilities` and verbatim compact
    `raw`). Discovery uses `server/discover`; removed methods (`initialize`, `ping`,
    `logging/setLevel`, `resources/subscribe`, `resources/unsubscribe`) return `-32601`. Unknown or
    handshake-era versions
    sent in `_meta` return `ERROR_UNSUPPORTED_PROTOCOL_VERSION` (`-32022`) with
    `data: {"supported":[...],"requested":"..."}` (supported modern-era versions, newest to oldest;
    `server/discover`'s `supportedVersions` lists the same modern-era versions).
  - *Handshake era (`2025-06-18`, `2025-11-25`, `Version.Era.Handshake`):* legacy `initialize`
    negotiates up to `Version.latest_handshake()` (`2025-11-25`). Clients requesting older,
    unknown, or modern versions (such as `2024-11-05`, `2026-07-28`, or `2099-01-01`) via
    `initialize` negotiate to `2025-11-25`.
- **Lifecycle:** legacy handshake sessions follow `Uninitialized -> Initializing -> Ready`; `ping`
  works in every phase; pipelined requests are accepted in `Initializing` and `Ready`; capabilities
  are snapshotted at `initialize`; unsolicited notifications (`log`, `*/list_changed`) queue only in
  `Ready`. Modern `2026-07-28` requests never require `initialize`, do not mutate `Session.phase()`,
  and compute capabilities live from the current `Catalog` and `Session.Config`.
- **Modern result envelope & caching:** every `2026-07-28` result includes `"resultType":"complete"`
  and `_meta["io.modelcontextprotocol/serverInfo"]`. `CacheableResult` methods (`server/discover`,
  `tools/list`, `resources/list`, `resources/templates/list`, `resources/read`, `prompts/list`)
  also include `ttlMs` and `cacheScope` configured session-wide via `Session.Config.cache`
  (`CachePolicy` and `CachePolicy.Scope`, defaulting to `ttl: .None` / `"ttlMs":0` and `.Private`),
  or overridden for one `resources/read` reply via `Session.reply_resource_contents`'s optional
  `cache` parameter. Negative durations fail `Session.new` and `Session.reply_resource_contents`
  with `Error.Kind.InvalidConfig` (leaving the call pending on reply); sub-millisecond durations
  truncate toward zero. Because this setting covers dynamic `resources/read` contents as well as
  discovery and lists, set `.Public` only when no cacheable response is user-specific (it allows
  shared caches to reuse responses across authorization contexts). `tools/call` and `prompts/get`
  are uncached.
- **Primitives:** tools (`inputSchema`, `outputSchema`, `structuredContent`, `Tool.Annotations`,
  `isError`, `_meta` on `Tool` and `Tool.Result`, `Tool.Visibility` for unlisted callable tools,
  and optional `Catalog.Spec.tools_page_size` pagination), resources (static or dynamic, with
  per-item
  `_meta` on `Resource.Contents` including embedded `Content.Resource`), static URI templates,
  prompts (static or dynamic, with `Vec<(str, str)>` arguments to avoid unseeded map HashDoS), and
  cursor-based `Page<T>` (static `*/list` requests reject any `cursor` with `-32602`). On modern
  `resources/read` calls, `ERROR_RESOURCE_NOT_FOUND` (`-32002`) is translated automatically to
  `-32602` (`jsonrpc.ERR_INVALID_PARAMS`) per SEP-2164 while preserving `message` and `data`.
- **Notifications & hooks:** inbound `notifications/cancelled` (with bounded FIFO
  recent-cancellation tracking), request `_meta.progressToken` (string or integer `i64`;
  notification `_meta` stays an open JSON object), outbound `notifications/progress` via
  `Session.notify_progress(call, Progress { progress, total, message })` (using the token stored for
  `call` and requiring strictly increasing finite `progress`), legacy `logging/setLevel` +
  `Session.log`, per-request `Session.log_call` (emits `Outbound.Kind.CallNotification(call)`;
  modern calls require `_meta["io.modelcontextprotocol/logLevel"]` and are suppressed when absent),
  automatic `*/list_changed` on `Session.set_catalog`, manual
  `Session.notify_list_changed(ListKind)` for dynamic lists, and handshake-era
  `Session.notify_resource_updated(uri)` for `notifications/resources/updated`.
- **Subscriptions (`2026-07-28` `subscriptions/listen`):** opt-in, sans-I/O helpers layered on
  `UnhandledRequestPolicy.Forward` + `Event.Request`: `parse_listen_request`, `SubscriptionFilter`
  (typed `toolsListChanged`, `promptsListChanged`, `resourcesListChanged`, `resourceSubscriptions`,
  plus open `extra` JSON object fields for extensions such as `taskIds`),
  `Session.ack_subscription`,
  `Session.notify_subscription`, `Session.notify_subscription_list_changed`,
  `Session.notify_subscription_resource_updated`, `Session.close_subscription` (graceful closure
  with `resultType: "complete"` and `_meta["io.modelcontextprotocol/subscriptionId"]`), and
  `extract_subscription_id`. `pkg/mcp/client` adds `Client.listen_subscriptions`,
  `decode_subscription_ack`, `decode_subscription_result`, `decode_resource_updated`, and
  `subscription_id_matches_call`. `server/discover` omits `listChanged` and `resources.subscribe`
  on `2026-07-28` by default; set `Session.Config.modern_subscriptions = true` (to advertise
  `listChanged: true` for `.Notify` domains) and `Session.Config.resource_subscriptions = true`
  (to advertise `resources.subscribe: true` in both `initialize` and `server/discover`) when
  handling forwarded `resources/subscribe` / `resources/unsubscribe` (handshake era) and
  `subscriptions/listen` (modern era) requests.
- **Multi-round-trip requests (`input_required`, SEP-2322):** `2026-07-28` `tools/call`,
  `prompts/get`, and `resources/read` support single-shot `input_required` replies via
  `encode_input_required` and `Session.reply_input_required` (delegating to `Session.reply_raw`),
  with typed form and URL `elicitation/create` (`InputRequest.ElicitForm`, `InputRequest.ElicitUrl`)
  plus open `InputRequest.Other` / `InputResponse.Other` for other methods. `Session` forwards
  top-level `params.inputResponses` and opaque `params.requestState` on `Tool.Call.input`,
  `Resource.Read.input`, and `Prompt.Get.input` (rejecting non-object `inputResponses` and
  non-string `requestState` with `-32602`). `elicitation_support`, `elicitation_capability`, and
  `missing_client_capability` (`ERROR_MISSING_CLIENT_CAPABILITY`, `-32021`) cover capability
  checks. There is no hidden retry loop (callers drive each round with a fresh request ID so human
  wait is never charged to network timers) and no runtime JSON Schema validator (`requestedSchema`
  is checked only for top-level `"type": "object"` and an object `"properties"` field). URL-mode
  targets allow `https://` or loopback `http://` only, rejecting userinfo, spaces, and control
  characters; `requestState` is bounded by `InputLimits` and never echoed in error messages.
- **Extensions in sibling packages:** `io.modelcontextprotocol/tasks` (`pkg/mcp/tasks`),
  `io.modelcontextprotocol/events` (`pkg/mcp/events`), and `io.modelcontextprotocol/skills`
  (`pkg/mcp/skills`).
- **Framing & safety:** `id: null` and JSON-RPC batches are rejected with `-32600` (malformed
  batches such as `[1, bad` return `-32700`). Invalid UTF-8 and lone UTF-16 surrogates return
  `-32700`. Error responses with an unreadable `id` omit `"id"` once `2025-11-25` is negotiated or
  any `_meta["io.modelcontextprotocol/protocolVersion"]` string has been seen (and emit
  `"id":null` otherwise, such as while `Uninitialized` or on `2025-06-18`). `Schema`, `JsonObject`,
  and `JsonValue` are sealed, validated, and compacted with no `\r` or `\n` while preserving exact
  number lexemes. `Schema` (used for `Tool.input_schema`) validates strict JSON syntax and
  top-level `"type": "object"`; `Tool.output_schema` accepts any `JsonObject` and
  `Tool.Result.structured` accepts any `JsonValue` (SEP-2106, passed through as-is across eras;
  handshake-era `2025-*` clients expect objects). Callers own full JSON Schema dialect validation,
  input validation, and output conformance. `LineFramer` strips a trailing `\r`, skips blank lines,
  flushes a non-empty
  final line at EOF, and discards overlong lines in O(1) memory until `\n`.
- **Limits & outbound backpressure:** `mcp.stdio.Runner` reads `session.max_message_bytes()`
  (default 16 MiB, matching `jsonrpc.DEFAULT_MAX_PAYLOAD_BYTES`) as the single source of truth for
  inbound line length; `mcp.stdio.Config` only sets `read_chunk_bytes` (default 64 KiB).
  `Session.Config` also bounds `max_id_bytes` (1 KiB), `max_progress_token_bytes` (1 KiB),
  `max_cursor_bytes` (64 KiB), `max_outbound_messages` (256), and `max_outbound_bytes` (16 MiB);
  `0` fails `Session.new` with `InvalidConfig`. When the outbound queue is full, `log`, `log_call`,
  `notify_progress`, and `notify_resource_updated` drop and return `false`, `list_changed` coalesces
  to one pending frame per
  `ListKind`, and replies are never dropped (bounded by `max_in_flight`, default 64).

## Broken pipes and stderr

`mcp.stdio.Runner` writes outbound frames through `std.sys.Stdio.write_out_no_sigpipe`, so a closed
stdout pipe yields `StopReason.BrokenPipe` instead of terminating the process with `SIGPIPE` on
POSIX. Callers do not need `std.sys.Process` or `ignore_sigpipe()`. `Runner` never writes to
stderr.

To send unsolicited notifications while waiting for stdin without widening `caps: [.Stdio]`, create
a bounded `mcp.stdio.Inbox`, bind `let sink = inbox.sink()`, move `sink` into a caller-spawned
thread that calls `mcp.stdio.pump_stdin(sink)` and then `std.sync.Sink.release(move sink)`, drive
`runner.next_from(mut session, inbox)`, and call `Waker.wake()` from notifier threads (wakes
coalesce and are not dropped when the inbox is full). Note that `read_in_max` blocks and retries
`EINTR` and `std.sys.Thread` has no `detach`, so joining the reader thread waits for stdin EOF if
the client keeps stdin open.

## Design decisions and trade-offs

- **Sans-I/O, event-yielding core (`caps: []`):** `Session` returns typed `Event` values instead of
  taking trait callbacks, so handlers keep arbitrary `needs`, `fails`, and mutable state, and can
  answer or cancel calls asynchronously. The trade-off is that callers drive flushing (or use
  `mcp.stdio.Runner`).
- **Dual-era, no deprecated transports or features:** supports `2025-06-18`, `2025-11-25`, and
  `2026-07-28`. Excludes deprecated HTTP+SSE, JSON-RPC batching, `2025-11-25` experimental core
  tasks, `sampling`, and `roots` (deprecated in `2026-07-28`, SEP-2577).
- **Extension-agnostic core:** extensions (such as Events, Tasks, Skills, and Apps) live outside
  `pkg/mcp` and compose over `Session.Config.extensions`, `UnhandledRequestPolicy.Forward` +
  `Event.Request`, `Session.reply_raw` (with open `result_type`), `Session.notify_call`, and
  lossless `_meta` / `client_capabilities`.
- **Duplicate JSON keys:** follows `std.json` (last-key-wins for `DocNode.get`, `Value.get_view`,
  and `prompts/get` `arguments`), while `pkg/jsonrpc` rejects duplicate envelope fields and
  `@derive(std.Json)` rejects duplicate struct fields. Raw `JsonObject`/`JsonValue`/`Schema` bytes
  are not rewritten on the hot path.
- **JSON nesting depth (128):** follows `std.json.MAX_DEPTH` (128) without adding a separate
  MCP-level wrapper headroom limit; `Schema`, `JsonObject`, and `JsonValue` validate standalone, and
  `pkg/jsonrpc` fails closed with `-32603` if a wrapped result exceeds 128 levels.
- **No JSON Schema validator in core:** `Schema` checks strict JSON syntax and top-level
  `"type": "object"` only; callers own dialect validation and input/output conformance.

## Minimal stdio example

```blood
namespace greet

@derive(std.Json)
@std.Json(deny_unknown_fields)
pub struct GreetArgs {
    pub name: str
}

pub fn main() -> u8 needs { std.sys.Stdio } {
    try {
        let schema = mcp.Schema.parse(
            r#"{"type":"object","properties":{"name":{"type":"string"}},"required":["name"]}"#,
        )?
        let catalog = mcp.Catalog.new(
            tools: [mcp.Tool.new("greet", "Say hello.", move schema)],
        )?
        let session = mcp.Session.new(mcp.Session.Config.new("greet", "0.1.0"), move catalog)?
        let runner = mcp.stdio.Runner.new()
        while runner.next(mut session)? is .Some(event) {
            match move event {
                .CallTool(call) => {
                    let out = match try call.decode<GreetArgs>() {
                        .Ok(args) => mcp.Tool.Result.text("Hello, ${args.name}!"),
                        .Err(bad) => mcp.Tool.Result.error(bad.format()),
                    }
                    let _ = session.reply_tool(call.id, move out)
                }
                _ => ()
            }
        }
        0
    } catch {
        mcp.Error { message, .. } => { std.sys.Stdio.eprintln("greet: $message"); 1 }
        mcp.stdio.Error { message, .. } => { std.sys.Stdio.eprintln("greet: $message"); 1 }
    }
}
```
