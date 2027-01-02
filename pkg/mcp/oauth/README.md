# `mcp.oauth`

> [!WARNING]
> **Blood's cryptography and TLS are early pre-alpha and unaudited. Do not use them in
> production.** APIs will change.
>
> PKCE `S256` and callback `state` comparison require `crypto.Crypto` (`crypto.digest.sha256` and `crypto.ct_eq`).
> When pairing this package with HTTPS transport, note that `pkg/tls` is also early pre-alpha and
> unaudited. See the [security policy](../../../.github/SECURITY.md).

Pure-Blood, zero-unsafe, sans-I/O **MCP Authorization (OAuth 2.1)** helpers targeting MCP protocol
revision `2026-07-28` (`namespace mcp.oauth`, `caps: []`). Depends on `std` and `pkg/crypto`.

## What is included

- **Challenges (`challenge.blood`):** `parse_www_authenticate` (RFC 9110 / RFC 6750 / RFC 9728,
  multiple challenges, quoted-string escapes, case-insensitive scheme and parameter names, 16 KiB
  bound, control-character rejection) and `classify_auth_response`.
- **Discovery and metadata (`discovery.blood`):** `canonical_resource_uri` (RFC 8707),
  `MetadataCandidate`, `protected_resource_metadata_candidates`, `protected_resource_metadata_urls`
  (RFC 9728), `auth_server_metadata_urls` (RFC 8414 and OIDC Discovery 1.0 fallback order),
  `parse_protected_resource_metadata`, and `parse_auth_server_metadata` (exact `issuer` match,
  requires PKCE `S256`).
- **Client identity (`registration.blood`):** `select_client_registration`, `validate_cimd_url`,
  `encode_cimd_document` (CIMD `draft-03`), `encode_dcr_request`, and `parse_dcr_response`
  (RFC 7591).
- **Authorization flow (`flow.blood`):** `Pkce.from_entropy` (RFC 7636 `S256`), `select_scope`,
  `merge_scopes`, `build_authorization_url`, and `validate_callback` (constant-time `state` check,
  RFC 9207 `iss` validation, duplicate-parameter rejection).
- **Tokens and lifecycle (`token.blood`):** `encode_basic_auth_header`,
  `encode_code_exchange_form`, `encode_refresh_form`, `parse_token_response`, `TokenKey`,
  `TokenPolicy`, and `token_action`.

Every secret-bearing type (`ClientCredentials`, `DcrResponse`, `Pkce`, `AuthorizationRequest`,
`CallbackResponse`, `CodeExchangeRequest`, `RefreshRequest`, `TokenSet`) implements `std.Show`
manually to redact secrets (`client_secret`, `verifier`, `code_verifier`, `state`, `code`,
`access_token`, `refresh_token`) as `"<redacted>"`.

## Design decisions and trade-offs

- **Sans-I/O with `caps: []`:** callers pass `now_secs: i64` and 32-byte random `[u8; 32]` entropy
  directly, so the package needs no `Clock`, `Random`, `Net`, or `Fs` capabilities and is
  deterministic to test.
- **CIMD primary, DCR fallback:** `select_client_registration` follows MCP `2026-07-28` priority:
  pre-registered credentials, then Client ID Metadata Documents when
  `client_id_metadata_document_supported` is `true`, then RFC 7591 Dynamic Client Registration
  when `registration_endpoint` is present (retained for interoperability with servers that do not
  yet support CIMD). `encode_dcr_request` always emits `application_type`. An invalid configured
  `cimd_url` fails instead of silently falling back to DCR. `validate_cimd_url` rejects
  percent-encoded `.` and `/`, malformed `%` escapes, dot segments, and slash-only paths; it allows
  query components because CIMD `draft-03` says `SHOULD NOT` rather than `MUST NOT`.
- **Strict duplicate-key and loopback boundaries:** metadata, DCR, and token JSON parsers reject
  duplicate top-level keys (matching `pkg/mcp/skills`) to avoid parser differentials on security
  fields. Remote `https://` PRM and AS metadata may not point to loopback `http://` authorization
  servers or endpoints; loopback `http://` is permitted only when the parent `expected_resource` or
  `expected_issuer` host is loopback (`redirect_uri` always permits loopback `http://`).
  `parse_www_authenticate` validates `resource_metadata` and `error_uri` as `https://` or loopback
  `http://`; callers should also check loopback-vs-remote on `resource_metadata` against the MCP
  server's origin before fetching it.
- **Exact RFC 9728 Section 3.3 PRM `resource` matching:** `parse_protected_resource_metadata` always
  requires an exact canonical match against `expected_resource`. For well-known discovery, use
  `protected_resource_metadata_candidates` and pass each `candidate.expected_resource`: the
  path-inserted candidate (`/.well-known/oauth-protected-resource/<path>`) expects
  `<origin>/<path>`, while the root fallback (`/.well-known/oauth-protected-resource`) expects the
  canonical `<origin>` (no path or trailing slash). For a URL returned via `WWW-Authenticate`
  `resource_metadata`, pass the requested MCP server URL. Forward the validated `prm.resource` as
  the RFC 8707 `resource` parameter.
- **No `prompt=consent` injection:** `build_authorization_url` never adds `prompt=consent`,
  avoiding unnecessary re-consent prompts and errors on authorization servers that reject it.
- **`403` triggers auth only on `insufficient_scope`:** `classify_auth_response` always triggers on
  `401`, and triggers on `403` only when a valid `Bearer` challenge carries
  `error="insufficient_scope"`. Generic `403` responses (such as policy denials) return `.None`.
- **Strict RFC 9207 `iss` and `state` ordering:** `validate_callback` checks duplicate parameters,
  `state` (via `crypto.ct_eq`), and `iss` (exact string comparison without URL normalization)
  before returning either `Authorized` or `Denied`, so a mismatched callback never surfaces
  attacker-controlled `error` fields.
- **Issuer-keyed `TokenKey`:** `TokenKey { issuer, resource }` binds cached tokens to both the
  authorization server issuer and target resource, preventing cross-issuer token leakage when a
  server's authorization server changes.
- **`30s` refresh-ahead, never refresh on close:** `TokenPolicy` defaults to
  `refresh_ahead: std.time.seconds(30)` (validated `>= 0`). When `closing` is `true`,
  `token_action` never returns `.Refresh`; shutdown requests such as session `DELETE` reuse the
  last token and return `.Reauthorize` only when no token is present.
