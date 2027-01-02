# mcp-conformance

> [!WARNING]
> **Blood's cryptography and TLS (`pkg/tls`, `pkg/mcp/oauth`) are EARLY PRE-ALPHA and UNAUDITED.
> Do not use them in production.** This harness wires `tls.Unaudited` and enables cleartext
> loopback HTTP strictly for local conformance runs.

Standalone pure-Blood server and client harness (`mcp_conformance.main`) for running the official
`@modelcontextprotocol/conformance` suite against `pkg/mcp`, `pkg/mcp/client`, `pkg/mcp/http`,
`pkg/mcp/oauth`, `pkg/mcp/tasks`, `pkg/mcp/skills`, and `pkg/http`.

Like `tools/bconform` and `tools/tls-bogo`, this package sits outside the root `workspace.blood` so
the compiler bootstrap load does not carry it.

## Build

Prerequisites: `blood` and Node.js (`npx`). Stage a disposable workspace with `std`, `pkg`, and
`tools/mcp-conformance`:

```sh
WORK=$(mktemp -d)
mkdir -p "$WORK/tools"
cp -R std "$WORK/std"
cp -R pkg "$WORK/pkg"
cp -R tools/mcp-conformance "$WORK/tools/mcp-conformance"
printf 'Workspace { members: ["std", "pkg/**", "tools/mcp-conformance"] }\n' > "$WORK/workspace.blood"

(cd "$WORK" && blood load --stage-only . && blood check tools/mcp-conformance/ && blood lint tools/mcp-conformance/ && blood test tools/mcp-conformance/)
(cd "$WORK" && blood build --dev mcp_conformance.main -o "$WORK/mcp-conformance")
```

## Run

### Server suites

Start the loopback server (default port `18775`, serves `http://127.0.0.1:<port>/mcp`):

```sh
"$WORK/mcp-conformance" server 18775 &
SRV_PID=$!

npx --yes @modelcontextprotocol/conformance@0.2.0 server \
  --url http://127.0.0.1:18775/mcp --requirements 2026-07-28

npx --yes @modelcontextprotocol/conformance@0.2.0 server \
  --url http://127.0.0.1:18775/mcp --requirements 2025-11-25

# SEP-2640 Skills extension (server)
for sc in sep-2640-skills-enumeration sep-2640-skills-manifest sep-2640-skills-directory; do
  npx --yes @modelcontextprotocol/conformance@0.2.0 server \
    --url http://127.0.0.1:18775/mcp --scenario "$sc"
done

kill "$SRV_PID"
```

### Client suites

```sh
# 2026-07-28 core and OAuth 2.1 (scored)
npx --yes @modelcontextprotocol/conformance@0.2.0 client \
  --command "$WORK/mcp-conformance client" --suite core --spec-version 2026-07-28

npx --yes @modelcontextprotocol/conformance@0.2.0 client \
  --command "$WORK/mcp-conformance client" --suite auth --spec-version 2026-07-28

# 2025-11-25 core
npx --yes @modelcontextprotocol/conformance@0.2.0 client \
  --command "$WORK/mcp-conformance client" --suite core --spec-version 2025-11-25

# SEP-2640 Skills extension (client)
for sc in sep-2640-client-no-prefetch sep-2640-client-verify-digest \
          sep-2640-client-verify-size sep-2640-client-verify-frontmatter; do
  npx --yes @modelcontextprotocol/conformance@0.2.0 client \
    --command "$WORK/mcp-conformance client" --scenario "$sc"
done
```

## Intentionally excluded scenarios

- `sampling` and `roots` (deprecated in `2026-07-28` SEP-2577): `tools-call-sampling`,
  `input-required-result-basic-sampling`, `input-required-result-basic-list-roots`,
  `input-required-result-multiple-input-requests`, and `input-required-result-capability-check`.
- `2025-11-25` legacy server-initiated elicitation: `tools-call-elicitation`,
  `elicitation-sep1034-defaults`, `elicitation-sep1330-enums`, and
  `elicitation-sep1034-client-defaults`.
- `2025-11-25` experimental core tasks (replaced by the `2026-07-28` SEP-2663
  `io.modelcontextprotocol/tasks` extension, which this harness does wire via `pkg/mcp/tasks`).
- `sse-retry`: legacy `2025-11-25` client `GET` SSE stream reconnection (SEP-1699).
- Optional unscored `auth/*` extensions (`client-credentials-*`,
  `enterprise-managed-authorization`, `dpop*`, `wif-jwt-bearer`).
