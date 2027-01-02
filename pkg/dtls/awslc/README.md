# dtls.awslc

AWS-LC DTLS 1.2 client and server backend (`namespace dtls.awslc`) implementing
[`dtls.Dtls`](../service.blood) via `dtls.awslc.Sys` and `dtls.awslc.Live` (or `Store` +
`WithStore`) over a minimal C11 datagram-queue `BIO_METHOD` shim (`dtls_shim.c`).

> **Security boundary:** upstream [AWS-LC](https://github.com/aws/aws-lc) (`v5.19.0`) is maintained
> separately. Blood's thin C11 shim (`dtls_shim.c`) and bindings are new, **unaudited**, and make
> **no FIPS validation claim**.

## Platform and native dependency

- **Pinned prebuilt archives (`Ffi.archives`):** `linux-x64`, `linux-arm64`, `macos-arm64`,
  `macos-x64`, `windows-x64`, `ios-arm64`, `ios-sim-arm64`, and `android-arm64`, from
  [`anomalyco/awslc`](https://github.com/anomalyco/awslc) (`v5.19.0-1`). Statically links
  symbol-prefixed `libanomaly_awslc_ssl` and `libanomaly_awslc_crypto` (same archive and SHA-256
  cache entry as `crypto.awslc` and `tls.awslc`; no system OpenSSL).

## Usage

Opt into native FFI explicitly on the dependency edge:

```blood
Package {
    name: "my_app"
    caps: [.Random]
    deps: [
        Dep { name: "dtls" },
        Dep { name: "dtls.awslc", allow_ffi: true, caps: [.Random] },
    ]
}
```

For a single enclosing scope:

```blood
provide { dtls.awslc.Sys, dtls.awslc.Live } {
    // Call dtls.Dtls operations; remaining connections are wiped and freed on exit.
}
```

For `cdylib` / C FFI hosts where each exported call enters its own `provide` scope, own a
`dtls.awslc.Store` (for example per engine in `std.hot`) and borrow it with `WithStore`:

```blood
let store = dtls.awslc.Store.new()
provide { dtls.awslc.Sys, dtls.awslc.WithStore(store) } {
    // Open or step connections; `store` stays alive when this scope exits.
}
provide { dtls.awslc.Sys } {
    dtls.awslc.Store.close(move store)
}
```

## Trust boundary and capabilities

- **`allow_ffi: true`:** `dtls_shim.c`, `libanomaly_awslc_ssl`, and `libanomaly_awslc_crypto` run as
  trusted native code with full host process privileges. Blood does not sandbox foreign libraries.
  Blood code in this package uses zero `std.Unsafe`, keeps every `Sys` operation `priv fn`, and
  lists the exact 13 `blood_dtls_*` symbols with no wildcards.
- **`caps: [.Random]`:** reflects AWS-LC's own OS-seeded DRBG (key generation, ECDSA nonces, DTLS
  handshake randomness). It does not obey a mocked `std.sys.Random`. No `.Fs`, `.Net`, or `.Clock`
  capability is requested.

## Behavior and limits

- **DTLS 1.2 only, sans-I/O, datagram-preserving:** pins min/max protocol version to
  `DTLS1_2_VERSION`, sets `SSL_OP_NO_TICKET | SSL_OP_NO_QUERY_MTU`, disables session caching
  (`SSL_SESS_CACHE_OFF`) and renegotiation (`ssl_renegotiate_never`), and uses a bounded FIFO
  packet-queue `BIO_METHOD` (256 packets / 1 MiB per direction) instead of `BIO_s_mem` so every
  `BIO_write` and `BIO_read` preserves exact UDP datagram boundaries.
- **Deterministic caller-driven timers:** uses `SSL_CTX_set_current_time_cb` with a per-thread
  monotonic delta updated on each synchronous shim call (AWS-LC passes `ssl == NULL` to that
  callback). Timers are tracked relative to each connection's opening `now_ns` and never read the
  OS clock.
- **Fingerprint pinning:** uses `SSL_CTX_set_custom_verify` over the exact wire leaf DER bytes from
  `SSL_get0_peer_certificates`, comparing SHA-256 digests with `CRYPTO_memcmp` before completing
  the handshake or releasing application data, while AWS-LC still enforces `CertificateVerify` and
  `Finished`. `PeerAuth.DeferredFingerprint` returns `ssl_verify_retry` until
  `Dtls.set_expected_fingerprint` is called.
- **No server-side `HelloVerifyRequest` cookies:** AWS-LC `v5.19.0-1` does not export
  `DTLSv1_listen` or cookie generate/verify callbacks (inherited from BoringSSL).
- **No config or default roots:** never loads `openssl.cnf` or system CA stores. Clears
  `ERR_clear_error()` on every entry and exit path, and cleanses temporary secrets and queued
  packets with `OPENSSL_cleanse` / `BN_clear_free`.
- **Empty client certificate:** passing an empty `cert_der` on `Role.Client` omits the client
  certificate (for connecting to a `PeerAuth.NoClientCert` server; a mutual-auth server rejects it
  with `Error.MissingPeerCert`). On `Role.Server`, empty `cert_der` fails with `Error.InvalidCert`.

## Verification

```sh
blood check pkg/dtls/awslc/
blood lint pkg/dtls/awslc/
blood test pkg/dtls/awslc/awslc_tests.blood
```
