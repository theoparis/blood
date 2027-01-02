# s3

> [!WARNING]
> **The Blood `pkg/s3` package is early pre-alpha and unaudited. Do not use it in production.** APIs will change.

Pure-Blood S3-compatible object storage client built on `http.Client`, `s3.sigv4`, `crypto.Crypto`,
and `xml`. Zero FFI and zero `unsafe`.

Operations declare only `needs { http.Client, crypto.Crypto, std.sys.Clock }` (or
`needs { crypto.Crypto, std.sys.Clock }` for presigning, and `needs { http.Client }` for
`finish_put` / `finish_part`). Provide backend layers at the entry point: `crypto.awslc.Sys`,
`crypto.awslc.Live` and `tls.awslc.Sys`, `tls.awslc.Live` for real apps (with `allow_ffi: true`,
trusted native code), or `crypto.Unaudited` and `tls.Unaudited` for tests. The package never opens
sockets directly and declares only `caps: [.Clock]` alongside the capability-free `http` contract
package.

## Usage

```blood
let client = s3.Client.new(s3.Config {
    endpoint: "https://s3.us-east-1.amazonaws.com",
    region_name: "us-east-1",
    credentials: s3.sigv4.Credentials {
        access_key_id: "AKIAIOSFODNN7EXAMPLE",
        secret_access_key: std.Redacted.new("wJalrXUtnFEMI/K7MDENG/bPxRfiCYEXAMPLEKEY"),
    },
})?
let obj = client.get("example-bucket", "notes/hello.txt")?
```

## Contracts

- **Endpoints and TLS:** `Client.new` requires `https://` by default (`TlsPolicy.RequireHttps`);
  pass `TlsPolicy.AllowHttp` for plaintext `http://` endpoints. Userinfo, paths, queries,
  fragments, backslashes, whitespace, control bytes, and invalid ports are rejected. A single
  optional trailing slash and default ports (`:443` / `:80`) are stripped so the signed `host` matches the wire
  `Host` header. `PayloadMode.Unsigned` and `PayloadHash.Unsigned` are permitted over `http://`
  when `AllowHttp` is explicitly enabled and are never chosen implicitly.
- **Buckets and keys:** Buckets must be `3..=63` lowercase ASCII bytes (`a-z`, `0-9`, `-`, `.`),
  start and end with `a-z` or `0-9`, contain no `..`, and not be formatted as an IPv4 address.
  `AddressingStyle.VirtualHosted` rejects IP-literal endpoints and dotted bucket names over HTTPS.
  Keys must be `1..=1024` UTF-8 bytes and reject CR, LF, NUL, `?`, and `#` (matching
  `s3.sigv4.SignInput.path`).
- **Signing parity:** Endpoint normalization, credential/scope validation, and the wire path and
  sorted query string come directly from `s3.sigv4` (`Endpoint.parse`, `Credentials.validate`,
  `Scope.validate`, and `SignedHeaders.{wire_path, canonical_query}` under `PathEncoding.Single`).
  `range`, `if-match`, `if-none-match`, `content-type`, `cache-control`, and `x-amz-meta-*` are
  always signed. Non-empty uploads without an explicit `content_type` send and sign
  `application/octet-stream`. `delete_many` signs `x-amz-checksum-sha256` (base64 SHA-256 of the
  XML body). On `put_stream`, `payload_hash` is authoritative and `options.payload_mode` is
  ignored.
- **Ranges and limits:** `ByteRange` rejects `lo > hi` and `Suffix(0)` with `Error.Kind.InvalidRange`.
  `Inclusive` / `From` with `lo > 0` and all `Suffix` requests require HTTP `206` and a matching
  `Content-Range` header (both `get` and `get_stream`), rejecting short `Inclusive`/`From` ranges
  when total length is known, contradictory `Content-Length` headers, and (on `get`) bodies whose
  length does not match the `Content-Range` span. Response bodies are strictly capped inside
  the read loop (`64 KiB` error XML, `256 KiB` multipart XML, `2 MiB` delete XML, `8 MiB` list XML,
  clamped by `Config.max_response_bytes` for non-error responses). `list` always sends `encoding-type=url`, decodes `Key` and
  `CommonPrefixes/Prefix` when `<EncodingType>url</EncodingType>` is returned (leaving
  `NextContinuationToken` untouched), and rejects `max_keys` outside `1..=1000` with
  `Error.Kind.InvalidConfig`.
- **Multipart:** `complete_multipart` requires `1..=10_000` strictly ascending parts with non-empty
  ETags and inspects the XML root even on HTTP `200 OK` to surface embedded `<Error>` responses.
  `put_multipart` requires `part_bytes >= 5_242_880` (5 MiB) and at most `10_000` parts, and
  best-effort aborts the upload on failure.
- **Streaming helpers:** `ObjectMeta.from_headers` extracts metadata and `x-amz-meta-*` entries
  from `get_stream` response headers, and `ContentRange.parse` parses satisfied HTTP `206`
  `bytes <lo>-<hi>/<total|*>` headers into `ContentRange { lo, hi, total }`.
  `MultipartUpload.plan_parts` and `Client.complete_or_abort_multipart` expose the shared
  multipart preflight and completion/abort policy used by `put_multipart`.
- **Redirects:** Provide a single-hop `http.Client` and do not stack `http.Client.Redirects` beneath
  `s3.Client`. SigV4 signatures bind the original host, path, and query, so redirected requests
  must be re-signed rather than replayed.
- **Secrets:** `Config` redacts secrets via `std.Redacted`. Client-constructed `Error.message`
  values use only trusted local descriptions (never raw server `<Message>` text, request URLs,
  presigned query strings, credentials, session tokens, or signatures). Server-supplied `code` and
  `request_id` are kept only when they are `1..=64` ASCII `[A-Za-z0-9._-]` bytes; `Error`'s
  `std.Show` prints only `kind`, `status`, recognized S3 `code` values, and `message` (omitting
  unrecognized `code` values and `request_id`). Note that `std.Redacted<str>` does not zeroize on
  drop.
