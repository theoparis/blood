# dtls

Capability-free, sans-I/O, pluggable DTLS 1.2 (RFC 6347) service (`namespace dtls`).

`pkg/dtls` declares `caps: []`, zero `unsafe`, and zero FFI. `dtls.Dtls` has **no default layer** and
is not part of `std.sys.Host`: callers explicitly provide a backend layer at an authorized root:

- [`dtls.awslc`](awslc/README.md) (`allow_ffi: true`, `caps: [.Random]`): AWS-LC DTLS 1.2 client and
  server backend over a datagram-preserving C11 `BIO_METHOD` shim (upstream AWS-LC is maintained
  separately; Blood's thin shim is new, unaudited, and makes no FIPS claim).
- `dtls.Disabled`: fail-closed layer returning `Error.Disabled` for every fallible operation.

## Design

- **Datagram-preserving, sans-I/O:** feed one inbound UDP packet via `Dtls.handle_datagram`, drain
  outbound UDP packets one datagram at a time via `Dtls.poll_datagram` (or `Dtls.drain_datagrams`),
  and drive retransmissions from caller-supplied monotonic `now_ns` via `Dtls.next_timeout_ns` and
  `Dtls.handle_timeout`.
- **Fail-closed peer authentication:** `PeerAuth` offers `Fingerprint { sha256 }`,
  `DeferredFingerprint` (paused before `State.Connected` until `Dtls.set_expected_fingerprint`),
  and server-only `NoClientCert` (rejected on `Role.Client`). There is no silent accept-all mode.
- **WebRTC-compatible defaults:** `TLS_ECDHE_ECDSA_WITH_AES_128_GCM_SHA256` (`0xC02B`) and
  `TLS_ECDHE_ECDSA_WITH_CHACHA20_POLY1305_SHA256` (`0xCCA9`), groups `X25519` and `P-256`,
  `require_ems: true` (RFC 7627), `mtu: 1200`, optional `use_srtp` profile negotiation (RFC 5764 /
  RFC 7714), and RFC 5705 keying material export (`Dtls.export_keying_material`).
- **Self-signed P-256 identities:** `Dtls.generate_identity` and `Dtls.generate_cert` produce
  X.509v3 leaf certificates (`CA:FALSE`, `keyUsage = critical,digitalSignature`) and their SHA-256
  DER fingerprints without pure-Blood X.509 or P-256 math. `SecretKey` and `Identity` are linear and
  redact secret bytes in `std.Show`.
- **Issuer-stamped linear handles:** `Conn` and `Conn.Issuer` match `pkg/tls`, isolating handles
  across provider instances and rejecting stale or foreign handles with `Error.InvalidHandle`.
- **Flat `Error`:** carries no secret bytes or backend diagnostic strings.

## Limits

- DTLS 1.2 only (no DTLS 1.0 or DTLS 1.3).
- No server-side stateless `HelloVerifyRequest` cookie exchange (AWS-LC `v5.19.0-1` omits
  `DTLSv1_listen` and cookie callbacks; WebRTC peers authenticate reachability via ICE first).
- SRTP packet protection itself is out of scope; `pkg/dtls` covers `use_srtp` negotiation and
  RFC 5705 keying material export only.

## Verification

```sh
blood check pkg/dtls/
blood lint pkg/dtls/
blood test pkg/dtls/dtls_tests.blood
```
