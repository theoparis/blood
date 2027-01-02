# s3.sigv4

> [!WARNING]
> **The Blood `pkg/s3/sigv4` package is early pre-alpha and unaudited. Do not use it in production.** APIs will change.

Pure-Blood AWS Signature Version 4 (`AWS4-HMAC-SHA256`) request header and presigned URL signing.
Zero FFI, `caps: []`, and a single dependency on `crypto`.

`hash_payload`, `sign`, and `presign_url` declare `needs { crypto.Crypto }` for SHA-256 hashing
and HMAC-SHA-256 key derivation and signing. Provide a backend layer at the entry point (such as
`crypto.awslc.Sys` and `crypto.awslc.Live` at an authorized root, or `crypto.Unaudited` in tests).

## Usage

```blood
let credentials = s3.sigv4.Credentials {
    access_key_id: "AKIAIOSFODNN7EXAMPLE",
    secret_access_key: std.Redacted.new("wJalrXUtnFEMI/K7MDENG/bPxRfiCYEXAMPLEKEY"),
}
let scope = s3.sigv4.Scope { region_name: "us-east-1" }
let signed = provide { crypto.Unaudited } {
    let input = s3.sigv4.SignInput {
        method: "GET",
        path: "/test.txt",
        headers: [("host", "examplebucket.s3.amazonaws.com")],
        payload: s3.sigv4.hash_payload(b"")?,
        timestamp: std.time.parse_rfc3339("2013-05-24T00:00:00Z")?,
    }
    s3.sigv4.sign(credentials, scope, input)?
}
```

## Contracts

- **Paths:** `SignInput.path` is raw (unencoded), must start with `'/'`, and rejects CR, LF, NUL,
  `'?'`, and `'#'`. `path_encoding` defaults to `PathEncoding.Single` (for S3), which preserves
  `//` and keeps `.`/`..` literal in the URL, percent-encoding each segment once with RFC 3986
  unreserved bytes and uppercase hex. Pass `PathEncoding.Double` for most non-S3 services: it
  collapses `//`, resolves `.`/`..`, encodes once for the returned URL in `presign_url`, and encodes
  twice for the canonical request.
- **Headers:** `headers` must contain a single non-empty `host`. Names are lowercased and sorted;
  values reject ASCII control bytes forbidden by RFC 9110 §5.5 (`< 0x20` except HTAB, and `0x7F`),
  are trimmed, collapse internal SP/HTAB runs to a single SP, and merge duplicates with `,` in
  input order. `sign` supplies `x-amz-date`, `x-amz-content-sha256`, and optional
  `x-amz-security-token`, rejecting caller-supplied copies of those headers or `authorization`,
  and returns the exact `wire_path` and `canonical_query` it signed on `SignedHeaders`.
  `Endpoint.parse`, `Credentials.validate`, `Scope.validate`, `validate_path`, and
  `validate_query_part` expose the same normalization and validation rules for callers that check
  configuration or request targets up front.
- **Presigned URLs:** `endpoint` must be `http://` or `https://` plus `host[:port]` (optional
  single trailing `'/'`, no userinfo, path, query, or fragment). Both `endpoint` and `host` are
  ASCII-lowercased with the scheme's default port (`:443` for `https`, `:80` for `http`) stripped,
  must match, and share that single normalized authority in the signature and emitted URL.
  `expires` must be whole seconds in `1..=604_800`. Reserved `X-Amz-*` query keys and
  caller-supplied `authorization`, `x-amz-date`, and `x-amz-security-token` headers are rejected.
  A caller-supplied `x-amz-content-sha256` header must match `input.payload`. S3 presigned URLs
  normally use `payload: .Unsigned`; passing `PayloadHash.Sha256` for `s3` requires a matching
  `x-amz-content-sha256` header in `input.headers`.
- **Timestamps:** UTC timestamps are truncated to whole seconds; timestamps before
  `1970-01-01T00:00:00Z` fail with `Error.Kind.InvalidTimestamp`.
- **Secrets:** `Credentials` and `SignedHeaders` redact secrets, tokens, and `authorization` in
  `std.Show`, and `SignedHeaders` omits `wire_path` and `canonical_query` so query parameters and
  object keys do not leak into logs. `Error` messages never echo secrets, tokens, or signatures. Intermediate signing keys,
  the signature buffer, and the pre-sized canonical request and string to sign are wiped via
  `std.crypto.Wipe.wipe_in_place`. Note that `std.Redacted<str>` does not zeroize on drop, and
  `presign_url` holds the percent-encoded `X-Amz-Security-Token` in `str`.
