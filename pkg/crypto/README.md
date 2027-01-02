# crypto

> [!WARNING]
> **EARLY PRE-ALPHA and UNAUDITED. Do not use in production.** APIs will change.

Capability-free, swappable cryptography interface (`caps: []`, no FFI) built around the shareable
`crypto.Crypto` service, flat `crypto.Error`, fail-closed `crypto.Disabled`, and the opt-in
pure-Blood `crypto.Unaudited` layer.

## Wiring and capabilities

`crypto.Crypto` declares **no `default` layer** and is **not** included in `std.sys.Host`.
Callers must explicitly choose a backend at an entry point or test:

```blood
provide { crypto.Unaudited } {
    let tag = crypto.hmac.sha256(b"key", b"message")?
}
```

`crypto.Unaudited` delegates to `std.crypto` and is strictly unaudited pure Blood, not for
production; it fails `crypto.Error.Unsupported` for RSA, P-256, P-384 (ECDSA and ECDH), and
XChaCha20-Poly1305 (no unaudited pure-Blood RSA/NIST-EC math, and `std.crypto` has no
XChaCha20-Poly1305). `crypto.Disabled` fails every fallible operation with
`crypto.Error.Unsupported` and returns `false` from `ct_eq` and `ed25519_verify`. Native or test
backends
implement `crypto.Crypto` directly and may report `crypto.Error.Unsupported` or
`crypto.Error.Backend`.

`pkg/crypto` keeps `caps: []` (`test_caps: [.Scheduler]` is used only by its own concurrency test).
Key-generation helpers (`generate()`) and `Crypto.random_bytes` are intentionally omitted so
depending on `crypto` never pulls in `.Random`; callers obtain entropy from `std.sys.Random`, pass
the bytes to `from_bytes`, and wipe their temporary buffer.

`std.crypto` remains pure Blood for non-secret hashing (such as SHA-256, SHA-512, SHA-3, and
BLAKE2) and low-level primitives that do not need backend swapping.

## Sub-namespaces

| Namespace | Main items | Notes |
| --- | --- | --- |
| `crypto` | `Crypto`, `Disabled`, `Unaudited`, `Error`, `ct_eq` | Shareable service (41 ops), fail-closed and opt-in layers, flat error enum, constant-time equality |
| `crypto.digest` | `sha256`, `sha384`, `sha512`, `sha1`, `md5` | One-shot unkeyed digests (`sha1` and `md5` are legacy-protocol only) |
| `crypto.hmac` | `sha1`, `sha256`, `sha384`, `sha512` | RFC 2104 HMAC returning fixed-size arrays (`sha1` is legacy-protocol only) |
| `crypto.hkdf` | `sha{256,384,512}_{extract,expand,expand_into}` | RFC 5869 HKDF (`(salt, ikm)` order) |
| `crypto.pbkdf2` | `sha256`, `sha256_into` | RFC 8018 PBKDF2-HMAC-SHA-256 |
| `crypto.scrypt` | `Params`, `hash`, `hash_into` | RFC 7914 scrypt (`log_n` in `1..=22`, `max_mem` default 128 MiB) |
| `crypto.argon2` | `Variant`, `Params`, `hash`, `hash_into` | RFC 9106 Argon2 (v0x13) |
| `crypto.ed25519` | `SecretKey`, `PublicKey`, `Signature` | RFC 8032; `SecretKey` is linear |
| `crypto.x25519` | `SecretKey`, `PublicKey`, `SharedSecret` | RFC 7748 X25519 (rejects all-zero output); `SecretKey` and `SharedSecret` are linear |
| `crypto.aes_gcm` | `Key`, `Nonce` | AES-128/256-GCM (96-bit nonce, 128-bit tag) |
| `crypto.chacha20_poly1305` | `Key`, `Nonce` | RFC 8439 ChaCha20-Poly1305 (96-bit nonce, 128-bit tag) |
| `crypto.xchacha20_poly1305` | `NONCE_LEN`, `Key`, `Nonce` | XChaCha20-Poly1305 (192-bit nonce, 128-bit tag) |
| `crypto.rsa` | `Digest`, `Padding`, `SecretKey`, `PublicKey` | PKCS#1 v1.5 and PSS (2048..=8192-bit, PKCS#8 DER); `SecretKey` is linear |
| `crypto.p256` | `SecretKey`, `PublicKey`, `Signature`, `SharedSecret` | NIST P-256 ECDSA-SHA-256 (64 B IEEE P1363 `r \|\| s`) and ECDH; `SecretKey` and `SharedSecret` are linear |
| `crypto.p384` | `SecretKey`, `PublicKey`, `Signature`, `SharedSecret` | NIST P-384 ECDSA-SHA-384 (96 B IEEE P1363 `r \|\| s`, non-`Copy`) and ECDH; `SecretKey` and `SharedSecret` are linear |

`ed25519.SecretKey`, `x25519.{SecretKey,SharedSecret}`, `aes_gcm.Key`, `chacha20_poly1305.Key`,
`xchacha20_poly1305.Key`, `rsa.SecretKey`, `p256.{SecretKey,SharedSecret}`, and
`p384.{SecretKey,SharedSecret}` are
`linear`, store key material in a heap-boxed `std.crypto.Secret<...>`, format as `"<REDACTED>"`
via `std.Show`, and must be consumed with `.wipe()`. `crypto.Error` carries no secret bytes or
messages.

## Argon2 parameter types

`crypto.argon2.Params` and `crypto.argon2.Variant` are decoupled from `std.crypto.Argon2*` so
`crypto.Crypto` and native backends do not depend on `std.crypto`'s Argon2 types, and to avoid
`Argon2*` name stutter inside `crypto.argon2`. `Params {}` uses the RFC 9106 section 4
second-recommended defaults (`Argon2id`, 65,536 KiB, 3 iterations, 4 lanes). Callers accepting
untrusted `mem_kib`, `iterations`, or `out_len` must enforce their own upper bounds, and 32-bit
targets such as `wasm32` must stay within linear-memory limits.
