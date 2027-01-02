# jwt.http

> [!WARNING]
> **The Blood `pkg/jwt/http` package is early pre-alpha and unaudited. Do not use it in production.** APIs will change.

Cached HTTP JWKS fetcher and `kid`-based key rotation in pure Blood (`caps: [.Clock]`, zero `.Net`,
zero FFI, zero `unsafe`), built on `jwt`, `http.Client`, and `crypto.Crypto`.

This package never opens sockets directly and never provides a backend layer. Callers supply
`http.Client`, `crypto.Crypto`, and `std.sys.Clock` at the application root or in tests.

## Usage

```blood
let cache = jwt.http.JwksCache.new(jwt.http.Config {
    url: "https://issuer.example/.well-known/jwks.json",
})?
let validation = jwt.Validation.new(.EdDSA, now_unix_secs)
let token = cache.verify(raw_jwt, validation)?
```

Use `cache.verify_typed<MyClaims>(raw_jwt, validation)?` to decode a verified payload into a
`@derive(std.Json)` struct, or `cache.refresh()?` to force a fetch (subject to cooldown).

## Contracts

- **HTTPS by default:** `Config.tls` defaults to `.RequireHttps`. `JwksCache.new` validates `url`
  via `http.parse_url` and rejects userinfo, `#` fragments, whitespace, control bytes, non-ASCII
  bytes, backslashes, and non-`http`/`https` schemes. Pass `.AllowHttp` only for local testing.
  Avoid embedding secret query tokens in `Config.url` if formatting `Config` via `Show`.
- **Single-hop `http.Client` expectation:** provide a single-hop `http.Client` layer. Do not stack
  `http.Client.Redirects` unless you intentionally trust redirect targets for key material.
- **Pre-fetch header and algorithm check:** `verify` and `verify_typed` check non-empty algorithm
  policy, compact framing, and the header and algorithm via `jwt.Jwks.peek_header` (rejecting
  symmetric `HS*` and disallowed algorithms) before any HTTP call; payload and signature decoding
  happen once a key set is available.
- **Bounded body read and error redaction:** `refresh` sends `GET` with
  `Accept: application/jwk-set+json, application/json`, requires HTTP `200`, reads at most
  `Config.jwks.max_bytes` bytes (failing `.BodyTooLarge` on `max_bytes + 1`), and always closes the
  response `http.BodyHandle`. `Error` carries only trusted local messages and never includes raw
  URLs, query strings, redirect targets, headers, or response bodies.
- **Monotonic TTL and cooldown:** cache expiry (`ttl`, default 300 s) starts when a fetched JWKS
  finishes parsing, while refresh throttling (`min_refresh_interval`, default 10 s) is anchored at
  dispatch, both using `std.sys.Clock.now()` with saturating math. Failed refreshes still record
  the dispatch timestamp (triggering cooldown) and leave any prior cached JWKS and expiry untouched.
  Expired entries are never served; if refreshing an expired cache fails (including when
  `ttl < min_refresh_interval` hits `.RefreshCooldown`), verification fails closed.
- **Key rotation:** on `.KeyNotFound` for a token carrying a `kid` (when this call has not already
  refreshed), `verify` and `verify_typed` refresh once and retry. If still inside cooldown, they
  return `.Jwt(.KeyNotFound)` rather than `.RefreshCooldown`. `kid`-less `.KeyNotFound`,
  `InvalidSignature`, claims errors, and `Crypto` errors never trigger a refresh.
- **Concurrency:** `JwksCache` is single-owner with `mut` methods and contains no internal lock.
  Wrap it in `std.sync.Mutex` to share one cache across tasks.
- **Deferred:** HTTP `Cache-Control`, `Expires`, `ETag`, and `If-None-Match` handling are not yet
  implemented.
