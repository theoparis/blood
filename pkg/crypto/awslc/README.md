# crypto.awslc

> [!WARNING]
> **EARLY PRE-ALPHA and UNAUDITED bindings.** APIs will change. Upstream AWS-LC and reference
> Argon2 are maintained separately; these Blood bindings, `crypto_shim.c`, and
> `crypto_asym_shim.c` are unaudited. This
> package makes **no FIPS validation claim**.

AWS-LC + reference Argon2 backend for [`crypto.Crypto`](../) (`pkg/crypto`), exposing
`crypto.awslc.Sys` and `crypto.awslc.Live` over pinned, symbol-prefixed static archives from
[`anomalyco/awslc`](https://github.com/anomalyco/awslc) (`v5.19.0-1`: AWS-LC `v5.19.0` prefixed
with `anomaly_awslc_`, `phc-winner-argon2` `20190702` prefixed with `anomaly_argon2_`).

## Platforms and native dependency

- **Pinned prebuilt archives (`Ffi.archives`):** `linux-x64`, `linux-arm64`, `macos-arm64`,
  `macos-x64`, `windows-x64`, `ios-arm64`, `ios-sim-arm64`, and `android-arm64`. Blood downloads
  only the archive for the target being built into `<pkg_cache>/native/<sha256>/` and verifies its
  SHA-256 before unpacking. No system OpenSSL, CMake, NASM, Perl, or Go is required, and the
  resulting binary does not dynamically link `libssl` or `libcrypto`.
- **Shared archive with `tls.awslc`:** `crypto.awslc` and `tls.awslc` pin the exact same
  `awslc-5.19.0-1` archive SHA-256s, so they share one cache entry and link cleanly in the same
  binary.
- **Capabilities and trust boundary:** `crypto.awslc` declares `caps: [.Random]` for AWS-LC's own
  OS-seeded DRBG (used for ECDSA nonces, RSA-PSS salt, and RSA blinding; `Live` does not add
  `std.sys.Random` to `needs` and does not obey a mocked `std.sys.Random`). It implements all 41
  `crypto.Crypto` operations (`test_caps: [.Scheduler]` is used only by its own concurrency test),
  uses zero `std.Unsafe`, and restricts `ffi.symbols` to the 24 `blood_crypto_*` functions. All raw
  operations on `Sys` are `priv fn`. Linking this package executes trusted native C code from
  `crypto_shim.c`, `crypto_asym_shim.c`, `libanomaly_awslc_crypto`, and `libanomaly_argon2` with
  host process privileges; Blood does not sandbox foreign code.

## Wiring

There is no `default` layer and no silent fallback to `crypto.Unaudited`. Opt in with
`allow_ffi: true` on the dependency edge (or a root `Grant` for transitive use):

```blood
Package {
    name: "my_app"
    caps: [.Random]
    deps: [
        Dep { name: "crypto" },
        Dep { name: "crypto.awslc", allow_ffi: true, caps: [.Random] },
    ]
}
```

Wire both `crypto.awslc.Sys` and `crypto.awslc.Live` at an authorized root (`main` or `test`):

```blood
provide { crypto.awslc.Sys, crypto.awslc.Live } {
    let tag = crypto.hmac.sha256(b"key", b"message")?
}
```

## Operations and limits

| Operation | Native API | Notes |
| --- | --- | --- |
| `ct_eq` | `CRYPTO_memcmp` | Returns `false` on length mismatch; `true` for two empty slices |
| `sha{256,384,512}`, `sha1`, `md5` | `SHA256`, `SHA384`, `SHA512`, `SHA1`, `MD5` | One-shot; `sha1` rejects `>= 2^61` B; `sha1`/`md5` are legacy-protocol only |
| `hmac_sha{1,256,384,512}` | `HMAC` | Empty key and data supported; `size_t` lengths |
| `hkdf_sha{256,384,512}_{extract,expand_into}` | `HKDF_extract`, `HKDF_expand` | `out.len() <= 255 * HashLen`; `0`-byte expand is a no-op |
| `pbkdf2_sha256_into` | `PKCS5_PBKDF2_HMAC` | `iterations` in `1..=2_147_483_647` (`INT_MAX`) |
| `scrypt_into` | `EVP_PBE_scrypt` | `log_n` in `1..=22`, `log_n < 16 * r`, `r * p < 2^30`, checked `max_mem` |
| `argon2_hash_into` | `argon2_ctx` (`libanomaly_argon2`) | Argon2d/i/id, v`0x13`, `lanes = parallelism`, `threads = 1` |
| `ed25519_{public_key,sign,verify}` | `ED25519_keypair_from_seed`, `ED25519_sign`, `ED25519_verify` | Stack-only; see strictness note below |
| `x25519_{public_key,shared_into}` | `X25519_public_from_private`, `X25519` | Rejects all-zero shared secret (`Error.InvalidKey`) and cleanses `out` |
| `aes_gcm_{seal,open}_into` | `EVP_AEAD_CTX_seal`, `EVP_AEAD_CTX_open_gather` | 12 B nonce, 16 B tag, `size_t` lengths |
| `chacha20_poly1305_{seal,open}_into` | `EVP_aead_chacha20_poly1305` | 32 B key, 12 B nonce, 16 B tag |
| `xchacha20_poly1305_{seal,open}_into` | `EVP_aead_xchacha20_poly1305` | 32 B key, 24 B nonce, 16 B tag |
| `rsa_{public_key,sign,verify}` | `EVP_parse_private_key`, `EVP_DigestSign`, `EVP_DigestVerify` | Strict PKCS#8 DER, `2048..=8192`-bit odd `n`, odd `65537 <= e < 2^33`, PKCS#1 v1.5 and PSS (MGF1 = digest, `salt_len = digest_len`) |
| `p256_{public_key,sign,verify,ecdh_into}` | `EC_POINT_mul`, `EC_POINT_oct2point`, `ECDSA_do_{sign,verify}`, `ECDH_compute_key` | SHA-256, 64 B IEEE P1363 `r \|\| s`, 32 B ECDH x-coord, on-curve/non-identity check |
| `p384_{public_key,sign,verify,ecdh_into}` | `EC_POINT_mul`, `EC_POINT_oct2point`, `ECDSA_do_{sign,verify}`, `ECDH_compute_key` | SHA-384, 96 B IEEE P1363 `r \|\| s`, 48 B ECDH x-coord, on-curve/non-identity check |

- **Stateless and thread-safe:** unlike OpenSSL 3, AWS-LC needs no `OSSL_LIB_CTX`, provider
  fetching, or `OPENSSL_CONF` suppression. Every C call clears `ERR_clear_error()` on entry and exit
  and zeroizes temporary secret buffers (such as the 64-byte expanded Ed25519 private key) and
  failed outputs with `OPENSSL_cleanse`.
- **Argon2:** runs all `parallelism` lanes sequentially on the calling thread (`threads = 1`) so
  output matches RFC 9106 identically without spawning hidden OS threads.
- **PBKDF2 iterations:** AWS-LC's `PKCS5_PBKDF2_HMAC` rejects `iterations > INT_MAX`
  (`2_147_483_647`); `live.blood` fails `crypto.Error.InvalidParams` before calling `Sys`.
- **AES-GCM error hygiene:** `live.blood` enforces 16/32-byte keys, `sealed.len() >= 16`, NIST
  SP 800-38D plaintext/ciphertext/AAD limits, and output-length overflow before touching `out`.
  Failures (`crypto.Error.AuthFailed` or `crypto.Error.Backend`) leave `out`'s length, contents, and
  capacity unchanged with zero unauthenticated plaintext exposed.

## Ed25519 strictness vs `crypto.Unaudited`

`ed25519_verify` first validates the public key `A` with `std.crypto.ed25519_public_key_valid`
(an unaudited pure-Blood check rejecting identity, small-order, mixed-order, and non-canonical
encodings identically to `crypto.Unaudited`), then delegates to AWS-LC's `ED25519_verify`
(cofactorless `S * B - k * A == R`
check, returning `true` strictly when AWS-LC returns `1`), which also rejects `S >= L`,
non-canonical `R`, and cofactored-only signatures.
