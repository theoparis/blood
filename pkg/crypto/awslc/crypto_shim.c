/*
 * Narrow C11 shim bridging Blood's `pkg/crypto/awslc` to symbol-prefixed AWS-LC
 * (`libanomaly_awslc_crypto`) and reference Argon2 (`libanomaly_argon2`).
 *
 * - Exports strictly the 17 `blood_crypto_*` entry points; all helpers are `static`.
 * - Completely stateless: no global mutable state, no handle table, no lock, no inline assembly,
 *   and no `OSSL_LIB_CTX` / config-file loading.
 * - Clears the thread-local AWS-LC error queue (`ERR_clear_error()`) on entry and exit.
 * - Zeroizes temporary secret material and output buffers on error via `OPENSSL_cleanse`.
 * - Public API validation lives in `live.blood`; this file keeps matching C-ABI safety guards.
 */

#include <limits.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include <openssl/aead.h>
#include <openssl/base.h>
#include <openssl/cipher.h>
#include <openssl/crypto.h>
#include <openssl/curve25519.h>
#include <openssl/digest.h>
#include <openssl/err.h>
#include <openssl/evp.h>
#include <openssl/evp_errors.h>
#include <openssl/hkdf.h>
#include <openssl/hmac.h>
#include <openssl/md5.h>
#include <openssl/mem.h>
#include <openssl/sha.h>
#include <argon2.h>

#ifndef OPENSSL_IS_AWSLC
#error "crypto.awslc requires AWS-LC headers"
#endif
#ifdef OPENSSL_NO_THREADS
#error "crypto.awslc requires AWS-LC built with thread support"
#endif

#define BC_OK 0
#define BC_ERR_BACKEND (-1)
#define BC_ERR_AUTH_FAILED (-2)
#define BC_ERR_INVALID_KEY (-3)
#define BC_ERR_INVALID_PARAMS (-4)

#define BC_HMAC_SHA256 1u
#define BC_HMAC_SHA384 2u
#define BC_HMAC_SHA512 3u
#define BC_HMAC_SHA1 4u

#define BC_DIGEST_SHA256 1u
#define BC_DIGEST_SHA384 2u
#define BC_DIGEST_SHA512 3u
#define BC_DIGEST_SHA1 4u
#define BC_DIGEST_MD5 5u

#define BC_ARGON2_D 0u
#define BC_ARGON2_I 1u
#define BC_ARGON2_ID 2u

#define BC_AES128_KEY_LEN 16u
#define BC_AES256_KEY_LEN 32u
#define BC_AES_GCM_NONCE_LEN 12u
#define BC_AEAD_TAG_LEN 16u
#define BC_CHACHA20_KEY_LEN 32u
#define BC_CHACHA20_NONCE_LEN 12u
#define BC_XCHACHA20_NONCE_LEN 24u
#define BC_SCRYPT_MAX_LOG_N 22u
#define BC_SCRYPT_MAX_RP UINT64_C(1073741823)
#define BC_SHA1_MAX_LEN (UINT64_C(1) << 61)

_Static_assert(INT_MAX == 2147483647, "crypto.awslc expects 32-bit INT_MAX");
_Static_assert(ED25519_SEED_LEN == 32u, "unexpected ED25519_SEED_LEN");
_Static_assert(ED25519_PUBLIC_KEY_LEN == 32u, "unexpected ED25519_PUBLIC_KEY_LEN");
_Static_assert(ED25519_PRIVATE_KEY_LEN == 64u, "unexpected ED25519_PRIVATE_KEY_LEN");
_Static_assert(ED25519_SIGNATURE_LEN == 64u, "unexpected ED25519_SIGNATURE_LEN");
_Static_assert(X25519_PRIVATE_KEY_LEN == 32u, "unexpected X25519_PRIVATE_KEY_LEN");
_Static_assert(X25519_PUBLIC_VALUE_LEN == 32u, "unexpected X25519_PUBLIC_VALUE_LEN");
_Static_assert(X25519_SHARED_KEY_LEN == 32u, "unexpected X25519_SHARED_KEY_LEN");

static const uint8_t EMPTY = 0;

static int valid_buf(const uint8_t *p, size_t n) { return n == 0 || p != NULL; }
static const uint8_t *nonnull_ptr(const uint8_t *p, size_t n) { return n == 0 ? &EMPTY : p; }

static void cleanse_opt(uint8_t *ptr, size_t len) {
    if (ptr != NULL && len > 0) OPENSSL_cleanse(ptr, len);
}

static const EVP_AEAD *select_aes_gcm(size_t key_len) {
    if (key_len == BC_AES128_KEY_LEN) return EVP_aead_aes_128_gcm();
    if (key_len == BC_AES256_KEY_LEN) return EVP_aead_aes_256_gcm();
    return NULL;
}

int32_t blood_crypto_hmac(
    uint32_t alg,
    const uint8_t *key, size_t key_len,
    const uint8_t *data, size_t data_len,
    uint8_t *out, size_t out_len
) {
    ERR_clear_error();
    const EVP_MD *md = NULL;
    size_t expect_len = 0;
    switch (alg) {
        case BC_HMAC_SHA256: md = EVP_sha256(); expect_len = 32u; break;
        case BC_HMAC_SHA384: md = EVP_sha384(); expect_len = 48u; break;
        case BC_HMAC_SHA512: md = EVP_sha512(); expect_len = 64u; break;
        case BC_HMAC_SHA1: md = EVP_sha1(); expect_len = 20u; break;
        default: return BC_ERR_BACKEND;
    }
    if (out == NULL || out_len != expect_len ||
        !valid_buf(key, key_len) || !valid_buf(data, data_len)) {
        return BC_ERR_BACKEND;
    }
    unsigned int written = 0;
    uint8_t *res = HMAC(md, nonnull_ptr(key, key_len), key_len,
                        nonnull_ptr(data, data_len), data_len, out, &written);
    if (res == NULL || (size_t)written != expect_len) {
        cleanse_opt(out, out_len);
        ERR_clear_error();
        return BC_ERR_BACKEND;
    }
    ERR_clear_error();
    return BC_OK;
}

int32_t blood_crypto_pbkdf2_sha256(
    const uint8_t *pass, size_t pass_len,
    const uint8_t *salt, size_t salt_len,
    uint32_t iterations,
    uint8_t *out, size_t out_len
) {
    ERR_clear_error();
    if (iterations == 0 || iterations > (uint32_t)INT_MAX ||
        out_len == 0 || out == NULL ||
        !valid_buf(pass, pass_len) || !valid_buf(salt, salt_len)) {
        return BC_ERR_BACKEND;
    }
    int ok = PKCS5_PBKDF2_HMAC(
        (const char *)nonnull_ptr(pass, pass_len), pass_len,
        nonnull_ptr(salt, salt_len), salt_len,
        iterations, EVP_sha256(), out_len, out
    );
    if (ok != 1) {
        cleanse_opt(out, out_len);
        ERR_clear_error();
        return BC_ERR_BACKEND;
    }
    ERR_clear_error();
    return BC_OK;
}

int32_t blood_crypto_argon2(
    uint32_t variant,
    uint32_t mem_kib,
    uint32_t iterations,
    uint32_t parallelism,
    const uint8_t *pass, size_t pass_len,
    const uint8_t *salt, size_t salt_len,
    uint8_t *out, size_t out_len
) {
    argon2_type type;
    switch (variant) {
        case BC_ARGON2_D: type = Argon2_d; break;
        case BC_ARGON2_I: type = Argon2_i; break;
        case BC_ARGON2_ID: type = Argon2_id; break;
        default: return BC_ERR_BACKEND;
    }
    if (out == NULL || out_len < ARGON2_MIN_OUTLEN || out_len > UINT32_MAX ||
        !valid_buf(pass, pass_len) || pass_len > UINT32_MAX ||
        salt == NULL || salt_len < ARGON2_MIN_SALT_LENGTH || salt_len > UINT32_MAX ||
        parallelism < ARGON2_MIN_LANES || parallelism > ARGON2_MAX_LANES ||
        iterations < ARGON2_MIN_TIME ||
        (uint64_t)mem_kib < (uint64_t)8u * (uint64_t)parallelism) {
        return BC_ERR_BACKEND;
    }

    argon2_context ctx;
    memset(&ctx, 0, sizeof(ctx));
    ctx.out = out;
    ctx.outlen = (uint32_t)out_len;
    /* ARGON2_DEFAULT_FLAGS does not set ARGON2_FLAG_CLEAR_PASSWORD, so pwd is read-only. */
    ctx.pwd = (uint8_t *)(uintptr_t)nonnull_ptr(pass, pass_len);
    ctx.pwdlen = (uint32_t)pass_len;
    ctx.salt = (uint8_t *)(uintptr_t)salt;
    ctx.saltlen = (uint32_t)salt_len;
    ctx.t_cost = iterations;
    ctx.m_cost = mem_kib;
    ctx.lanes = parallelism;
    /* Run all lanes sequentially on the caller thread: identical RFC 9106 output, no hidden
     * OS thread creation inside a `caps: []` package. */
    ctx.threads = 1u;
    ctx.version = ARGON2_VERSION_13;
    ctx.flags = ARGON2_DEFAULT_FLAGS;

    int rc = argon2_ctx(&ctx, type);
    OPENSSL_cleanse(&ctx, sizeof(ctx));
    if (rc != ARGON2_OK) {
        cleanse_opt(out, out_len);
        return BC_ERR_BACKEND;
    }
    return BC_OK;
}

int32_t blood_crypto_ed25519_public_key(
    const uint8_t *seed, size_t seed_len,
    uint8_t *out, size_t out_len
) {
    ERR_clear_error();
    if (seed == NULL || seed_len != ED25519_SEED_LEN ||
        out == NULL || out_len != ED25519_PUBLIC_KEY_LEN) {
        return BC_ERR_BACKEND;
    }
    uint8_t priv[ED25519_PRIVATE_KEY_LEN];
    ED25519_keypair_from_seed(out, priv, seed);
    OPENSSL_cleanse(priv, sizeof(priv));
    ERR_clear_error();
    return BC_OK;
}

int32_t blood_crypto_ed25519_sign(
    const uint8_t *seed, size_t seed_len,
    const uint8_t *msg, size_t msg_len,
    uint8_t *out, size_t out_len
) {
    ERR_clear_error();
    if (seed == NULL || seed_len != ED25519_SEED_LEN || !valid_buf(msg, msg_len) ||
        out == NULL || out_len != ED25519_SIGNATURE_LEN) {
        return BC_ERR_BACKEND;
    }
    uint8_t pub[ED25519_PUBLIC_KEY_LEN];
    uint8_t priv[ED25519_PRIVATE_KEY_LEN];
    ED25519_keypair_from_seed(pub, priv, seed);
    int ok = ED25519_sign(out, nonnull_ptr(msg, msg_len), msg_len, priv);
    OPENSSL_cleanse(priv, sizeof(priv));
    OPENSSL_cleanse(pub, sizeof(pub));
    if (ok != 1) {
        cleanse_opt(out, out_len);
        ERR_clear_error();
        return BC_ERR_BACKEND;
    }
    ERR_clear_error();
    return BC_OK;
}

int32_t blood_crypto_ed25519_verify(
    const uint8_t *pub, size_t pub_len,
    const uint8_t *msg, size_t msg_len,
    const uint8_t *sig, size_t sig_len
) {
    ERR_clear_error();
    if (pub == NULL || pub_len != ED25519_PUBLIC_KEY_LEN || !valid_buf(msg, msg_len) ||
        sig == NULL || sig_len != ED25519_SIGNATURE_LEN) {
        return 0;
    }
    int ok = ED25519_verify(nonnull_ptr(msg, msg_len), msg_len, sig, pub);
    ERR_clear_error();
    return ok == 1 ? 1 : 0;
}

int32_t blood_crypto_ct_eq(
    const uint8_t *a, size_t a_len,
    const uint8_t *b, size_t b_len
) {
    if (a_len != b_len || !valid_buf(a, a_len) || !valid_buf(b, b_len)) {
        return 0;
    }
    if (a_len == 0) {
        return 1;
    }
    return CRYPTO_memcmp(a, b, a_len) == 0 ? 1 : 0;
}

int32_t blood_crypto_digest(
    uint32_t alg,
    const uint8_t *data, size_t data_len,
    uint8_t *out, size_t out_len
) {
    ERR_clear_error();
    if (out == NULL || !valid_buf(data, data_len)) {
        return BC_ERR_BACKEND;
    }
    const uint8_t *p = nonnull_ptr(data, data_len);
    uint8_t *res = NULL;
    switch (alg) {
        case BC_DIGEST_SHA256:
            if (out_len != 32u) return BC_ERR_BACKEND;
            res = SHA256(p, data_len, out);
            break;
        case BC_DIGEST_SHA384:
            if (out_len != 48u) return BC_ERR_BACKEND;
            res = SHA384(p, data_len, out);
            break;
        case BC_DIGEST_SHA512:
            if (out_len != 64u) return BC_ERR_BACKEND;
            res = SHA512(p, data_len, out);
            break;
        case BC_DIGEST_SHA1:
            if (out_len != 20u || (uint64_t)data_len >= BC_SHA1_MAX_LEN) return BC_ERR_BACKEND;
            res = SHA1(p, data_len, out);
            break;
        case BC_DIGEST_MD5:
            if (out_len != 16u) return BC_ERR_BACKEND;
            res = MD5(p, data_len, out);
            break;
        default:
            return BC_ERR_BACKEND;
    }
    if (res == NULL) {
        cleanse_opt(out, out_len);
        ERR_clear_error();
        return BC_ERR_BACKEND;
    }
    ERR_clear_error();
    return BC_OK;
}

static const EVP_MD *select_sha2(uint32_t alg, size_t *out_len) {
    switch (alg) {
        case BC_DIGEST_SHA256: *out_len = 32u; return EVP_sha256();
        case BC_DIGEST_SHA384: *out_len = 48u; return EVP_sha384();
        case BC_DIGEST_SHA512: *out_len = 64u; return EVP_sha512();
        default: *out_len = 0u; return NULL;
    }
}

int32_t blood_crypto_hkdf_extract(
    uint32_t alg,
    const uint8_t *salt, size_t salt_len,
    const uint8_t *ikm, size_t ikm_len,
    uint8_t *out, size_t out_len
) {
    ERR_clear_error();
    size_t expect_len = 0;
    const EVP_MD *md = select_sha2(alg, &expect_len);
    if (md == NULL || out == NULL || out_len != expect_len ||
        !valid_buf(salt, salt_len) || !valid_buf(ikm, ikm_len)) {
        return BC_ERR_BACKEND;
    }
    /* AWS-LC's HKDF_extract takes (secret/IKM, salt), opposite of RFC 5869. */
    size_t written = 0;
    int ok = HKDF_extract(out, &written, md,
                          nonnull_ptr(ikm, ikm_len), ikm_len,
                          nonnull_ptr(salt, salt_len), salt_len);
    if (ok != 1 || written != expect_len) {
        cleanse_opt(out, out_len);
        ERR_clear_error();
        return BC_ERR_BACKEND;
    }
    ERR_clear_error();
    return BC_OK;
}

int32_t blood_crypto_hkdf_expand(
    uint32_t alg,
    const uint8_t *prk, size_t prk_len,
    const uint8_t *info, size_t info_len,
    uint8_t *out, size_t out_len
) {
    ERR_clear_error();
    size_t hash_len = 0;
    const EVP_MD *md = select_sha2(alg, &hash_len);
    if (md == NULL || out_len > 255u * hash_len ||
        !valid_buf(prk, prk_len) || !valid_buf(info, info_len) || !valid_buf(out, out_len)) {
        return BC_ERR_BACKEND;
    }
    if (out_len == 0) {
        return BC_OK;
    }
    int ok = HKDF_expand(out, out_len, md,
                         nonnull_ptr(prk, prk_len), prk_len,
                         nonnull_ptr(info, info_len), info_len);
    if (ok != 1) {
        cleanse_opt(out, out_len);
        ERR_clear_error();
        return BC_ERR_BACKEND;
    }
    ERR_clear_error();
    return BC_OK;
}

int32_t blood_crypto_scrypt(
    uint32_t log_n,
    uint32_t r,
    uint32_t p,
    uint64_t max_mem,
    const uint8_t *pass, size_t pass_len,
    const uint8_t *salt, size_t salt_len,
    uint8_t *out, size_t out_len
) {
    ERR_clear_error();
    if (out == NULL || out_len == 0 ||
        !valid_buf(pass, pass_len) || !valid_buf(salt, salt_len)) {
        return BC_ERR_BACKEND;
    }
    if (log_n < 1u || log_n > BC_SCRYPT_MAX_LOG_N || r == 0u || p == 0u ||
        (uint64_t)log_n >= UINT64_C(16) * (uint64_t)r ||
        (uint64_t)r > BC_SCRYPT_MAX_RP / (uint64_t)p ||
        max_mem == 0u || max_mem > (uint64_t)SIZE_MAX) {
        return BC_ERR_INVALID_PARAMS;
    }
    uint64_t n = UINT64_C(1) << log_n;
    int ok = EVP_PBE_scrypt(
        (const char *)nonnull_ptr(pass, pass_len), pass_len,
        nonnull_ptr(salt, salt_len), salt_len,
        n, (uint64_t)r, (uint64_t)p, (size_t)max_mem,
        out, out_len
    );
    if (ok != 1) {
        uint32_t err = ERR_peek_last_error();
        int32_t rc = (ERR_GET_LIB(err) == ERR_LIB_EVP &&
                      ERR_GET_REASON(err) == EVP_R_MEMORY_LIMIT_EXCEEDED)
            ? BC_ERR_INVALID_PARAMS
            : BC_ERR_BACKEND;
        cleanse_opt(out, out_len);
        ERR_clear_error();
        return rc;
    }
    ERR_clear_error();
    return BC_OK;
}

int32_t blood_crypto_x25519_public_key(
    const uint8_t *scalar, size_t scalar_len,
    uint8_t *out, size_t out_len
) {
    ERR_clear_error();
    if (scalar == NULL || scalar_len != X25519_PRIVATE_KEY_LEN ||
        out == NULL || out_len != X25519_PUBLIC_VALUE_LEN) {
        return BC_ERR_BACKEND;
    }
    X25519_public_from_private(out, scalar);
    ERR_clear_error();
    return BC_OK;
}

int32_t blood_crypto_x25519_shared(
    const uint8_t *scalar, size_t scalar_len,
    const uint8_t *peer, size_t peer_len,
    uint8_t *out, size_t out_len
) {
    static const uint8_t ZERO32[X25519_SHARED_KEY_LEN] = {0};
    ERR_clear_error();
    if (scalar == NULL || scalar_len != X25519_PRIVATE_KEY_LEN ||
        peer == NULL || peer_len != X25519_PUBLIC_VALUE_LEN ||
        out == NULL || out_len != X25519_SHARED_KEY_LEN) {
        return BC_ERR_BACKEND;
    }
    int ok = X25519(out, scalar, peer);
    if (ok != 1 || CRYPTO_memcmp(out, ZERO32, X25519_SHARED_KEY_LEN) == 0) {
        cleanse_opt(out, out_len);
        ERR_clear_error();
        return BC_ERR_INVALID_KEY;
    }
    ERR_clear_error();
    return BC_OK;
}

static const EVP_AEAD *select_chacha20_poly1305(size_t key_len, size_t nonce_len) {
    if (key_len != BC_CHACHA20_KEY_LEN) return NULL;
    if (nonce_len == BC_CHACHA20_NONCE_LEN) return EVP_aead_chacha20_poly1305();
    if (nonce_len == BC_XCHACHA20_NONCE_LEN) return EVP_aead_xchacha20_poly1305();
    return NULL;
}

static int32_t aead_seal(
    const EVP_AEAD *aead,
    const uint8_t *key, size_t key_len,
    const uint8_t *nonce, size_t nonce_len,
    const uint8_t *aad, size_t aad_len,
    const uint8_t *plain, size_t plain_len,
    uint8_t *out, size_t out_len
) {
    if (aead == NULL || key == NULL || nonce == NULL ||
        !valid_buf(aad, aad_len) || !valid_buf(plain, plain_len) || out == NULL ||
        plain_len > SIZE_MAX - BC_AEAD_TAG_LEN ||
        out_len != plain_len + BC_AEAD_TAG_LEN) {
        return BC_ERR_BACKEND;
    }
    EVP_AEAD_CTX ctx;
    EVP_AEAD_CTX_zero(&ctx);
    int32_t rc = BC_ERR_BACKEND;
    if (EVP_AEAD_CTX_init(&ctx, aead, key, key_len, BC_AEAD_TAG_LEN, NULL) != 1) goto done;
    size_t written = 0;
    if (EVP_AEAD_CTX_seal(&ctx, out, &written, out_len,
                          nonce, nonce_len,
                          nonnull_ptr(plain, plain_len), plain_len,
                          nonnull_ptr(aad, aad_len), aad_len) != 1 ||
        written != out_len) {
        goto done;
    }
    rc = BC_OK;

done:
    EVP_AEAD_CTX_cleanup(&ctx);
    /* Wipe inline key schedule / GHASH / ChaCha20 key material on the stack. */
    OPENSSL_cleanse(&ctx, sizeof(ctx));
    if (rc != BC_OK) cleanse_opt(out, out_len);
    ERR_clear_error();
    return rc;
}

static int32_t aead_open(
    const EVP_AEAD *aead,
    const uint8_t *key, size_t key_len,
    const uint8_t *nonce, size_t nonce_len,
    const uint8_t *aad, size_t aad_len,
    const uint8_t *ct, size_t ct_len,
    const uint8_t *tag, size_t tag_len,
    uint8_t *out_pt, size_t out_pt_len
) {
    if (aead == NULL || key == NULL || nonce == NULL ||
        !valid_buf(aad, aad_len) || !valid_buf(ct, ct_len) ||
        tag == NULL || tag_len != BC_AEAD_TAG_LEN ||
        out_pt_len != ct_len || !valid_buf(out_pt, out_pt_len)) {
        return BC_ERR_BACKEND;
    }
    EVP_AEAD_CTX ctx;
    EVP_AEAD_CTX_zero(&ctx);
    uint8_t empty_out = 0;
    uint8_t *dst = ct_len == 0 ? &empty_out : out_pt;
    int32_t rc = BC_ERR_BACKEND;
    if (EVP_AEAD_CTX_init(&ctx, aead, key, key_len, BC_AEAD_TAG_LEN, NULL) != 1) goto done;
    if (EVP_AEAD_CTX_open_gather(&ctx, dst,
                                 nonce, nonce_len,
                                 nonnull_ptr(ct, ct_len), ct_len,
                                 tag, tag_len,
                                 nonnull_ptr(aad, aad_len), aad_len) != 1) {
        uint32_t err = ERR_peek_last_error();
        rc = (ERR_GET_LIB(err) == ERR_LIB_CIPHER && ERR_GET_REASON(err) == CIPHER_R_BAD_DECRYPT)
            ? BC_ERR_AUTH_FAILED
            : BC_ERR_BACKEND;
        goto done;
    }
    rc = BC_OK;

done:
    EVP_AEAD_CTX_cleanup(&ctx);
    /* Wipe inline key schedule / GHASH / ChaCha20 key material on the stack. */
    OPENSSL_cleanse(&ctx, sizeof(ctx));
    if (rc != BC_OK) cleanse_opt(out_pt, out_pt_len);
    ERR_clear_error();
    return rc;
}

int32_t blood_crypto_aes_gcm_seal(
    const uint8_t *key, size_t key_len,
    const uint8_t *nonce, size_t nonce_len,
    const uint8_t *aad, size_t aad_len,
    const uint8_t *plain, size_t plain_len,
    uint8_t *out, size_t out_len
) {
    ERR_clear_error();
    if (nonce_len != BC_AES_GCM_NONCE_LEN) return BC_ERR_BACKEND;
    return aead_seal(select_aes_gcm(key_len), key, key_len, nonce, nonce_len,
                     aad, aad_len, plain, plain_len, out, out_len);
}

int32_t blood_crypto_aes_gcm_open(
    const uint8_t *key, size_t key_len,
    const uint8_t *nonce, size_t nonce_len,
    const uint8_t *aad, size_t aad_len,
    const uint8_t *ct, size_t ct_len,
    const uint8_t *tag, size_t tag_len,
    uint8_t *out_pt, size_t out_pt_len
) {
    ERR_clear_error();
    if (nonce_len != BC_AES_GCM_NONCE_LEN) return BC_ERR_BACKEND;
    return aead_open(select_aes_gcm(key_len), key, key_len, nonce, nonce_len,
                     aad, aad_len, ct, ct_len, tag, tag_len, out_pt, out_pt_len);
}

int32_t blood_crypto_chacha20_poly1305_seal(
    const uint8_t *key, size_t key_len,
    const uint8_t *nonce, size_t nonce_len,
    const uint8_t *aad, size_t aad_len,
    const uint8_t *plain, size_t plain_len,
    uint8_t *out, size_t out_len
) {
    ERR_clear_error();
    return aead_seal(select_chacha20_poly1305(key_len, nonce_len), key, key_len, nonce, nonce_len,
                     aad, aad_len, plain, plain_len, out, out_len);
}

int32_t blood_crypto_chacha20_poly1305_open(
    const uint8_t *key, size_t key_len,
    const uint8_t *nonce, size_t nonce_len,
    const uint8_t *aad, size_t aad_len,
    const uint8_t *ct, size_t ct_len,
    const uint8_t *tag, size_t tag_len,
    uint8_t *out_pt, size_t out_pt_len
) {
    ERR_clear_error();
    return aead_open(select_chacha20_poly1305(key_len, nonce_len), key, key_len, nonce, nonce_len,
                     aad, aad_len, ct, ct_len, tag, tag_len, out_pt, out_pt_len);
}
