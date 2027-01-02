/*
 * Narrow C11 shim bridging Blood's `pkg/crypto/awslc` asymmetric operations (RSA PKCS#1 v1.5 /
 * PSS and NIST P-256 / P-384 ECDSA and ECDH) to symbol-prefixed AWS-LC (`libanomaly_awslc_crypto`).
 *
 * - Exports strictly the 7 asymmetric `blood_crypto_*` entry points; all helpers are `static`.
 * - Completely stateless: no global mutable state, no handle table, no lock, no inline assembly,
 *   and no `OSSL_LIB_CTX` / config-file loading.
 * - Clears the thread-local AWS-LC error queue (`ERR_clear_error()`) on entry and exit.
 * - Zeroizes temporary secret material and output buffers on error via `OPENSSL_cleanse`.
 * - Public API validation lives in `live.blood`; this file keeps matching C-ABI safety guards.
 */

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include <openssl/base.h>
#include <openssl/bn.h>
#include <openssl/bytestring.h>
#include <openssl/digest.h>
#include <openssl/ec.h>
#include <openssl/ec_key.h>
#include <openssl/ecdh.h>
#include <openssl/ecdsa.h>
#include <openssl/err.h>
#include <openssl/evp.h>
#include <openssl/mem.h>
#include <openssl/nid.h>
#include <openssl/rsa.h>
#include <openssl/sha.h>

#ifndef OPENSSL_IS_AWSLC
#error "crypto.awslc requires AWS-LC headers"
#endif
#ifdef OPENSSL_NO_THREADS
#error "crypto.awslc requires AWS-LC built with thread support"
#endif

#define BC_OK 0
#define BC_ERR_BACKEND (-1)
#define BC_ERR_INVALID_KEY (-3)

#define BC_RSA_PAD_PKCS1V15 1u
#define BC_RSA_PAD_PSS 2u

#define BC_DIGEST_SHA256 1u
#define BC_DIGEST_SHA384 2u
#define BC_DIGEST_SHA512 3u

#define BC_CURVE_P256 256u
#define BC_CURVE_P384 384u

#define BC_RSA_MIN_BITS 2048u
#define BC_RSA_MAX_BITS 8192u
#define BC_RSA_MAX_MOD_BYTES 1024u
#define BC_RSA_MAX_EXP_BITS 33u
#define BC_RSA_MAX_EXP_BYTES ((BC_RSA_MAX_EXP_BITS + 7u) / 8u)
#define BC_RSA_MIN_EXP 65537u
#define BC_RSA_MAX_PKCS8_BYTES 16384u

typedef struct {
    uint32_t n_len;
    uint32_t e_len;
} blood_crypto_rsa_pub_lens;

static const uint8_t EMPTY = 0;

static int valid_buf(const uint8_t *p, size_t n) { return n == 0 || p != NULL; }
static const uint8_t *nonnull_ptr(const uint8_t *p, size_t n) { return n == 0 ? &EMPTY : p; }

static void cleanse_opt(uint8_t *ptr, size_t len) {
    if (ptr != NULL && len > 0) OPENSSL_cleanse(ptr, len);
}

static const EVP_MD *select_digest(uint32_t digest) {
    switch (digest) {
        case BC_DIGEST_SHA256: return EVP_sha256();
        case BC_DIGEST_SHA384: return EVP_sha384();
        case BC_DIGEST_SHA512: return EVP_sha512();
        default: return NULL;
    }
}

static int valid_rsa_padding(uint32_t padding) {
    return padding == BC_RSA_PAD_PKCS1V15 || padding == BC_RSA_PAD_PSS;
}

static int configure_rsa_padding(EVP_PKEY_CTX *pctx, uint32_t padding, const EVP_MD *md) {
    if (padding == BC_RSA_PAD_PKCS1V15) {
        return EVP_PKEY_CTX_set_rsa_padding(pctx, RSA_PKCS1_PADDING) == 1;
    }
    if (padding == BC_RSA_PAD_PSS) {
        return EVP_PKEY_CTX_set_rsa_padding(pctx, RSA_PKCS1_PSS_PADDING) == 1 &&
               EVP_PKEY_CTX_set_rsa_pss_saltlen(pctx, RSA_PSS_SALTLEN_DIGEST) == 1 &&
               EVP_PKEY_CTX_set_rsa_mgf1_md(pctx, md) == 1;
    }
    return 0;
}

static int valid_rsa_pub_bn(const BIGNUM *n, const BIGNUM *e) {
    if (n == NULL || e == NULL || BN_is_negative(n) || BN_is_negative(e)) {
        return 0;
    }
    unsigned n_bits = BN_num_bits(n);
    if (n_bits < BC_RSA_MIN_BITS || n_bits > BC_RSA_MAX_BITS || !BN_is_odd(n)) {
        return 0;
    }
    unsigned e_bits = BN_num_bits(e);
    if (e_bits > BC_RSA_MAX_EXP_BITS || !BN_is_odd(e) ||
        BN_cmp_word(e, (BN_ULONG)BC_RSA_MIN_EXP) < 0 || BN_ucmp(e, n) >= 0) {
        return 0;
    }
    return 1;
}

static EVP_PKEY *parse_rsa_pkcs8(const uint8_t *der, size_t der_len) {
    if (der == NULL || der_len == 0 || der_len > BC_RSA_MAX_PKCS8_BYTES) {
        return NULL;
    }
    CBS cbs;
    CBS_init(&cbs, der, der_len);
    EVP_PKEY *pkey = EVP_parse_private_key(&cbs);
    if (pkey == NULL || CBS_len(&cbs) != 0 || EVP_PKEY_id(pkey) != EVP_PKEY_RSA) {
        EVP_PKEY_free(pkey);
        return NULL;
    }
    const RSA *rsa = EVP_PKEY_get0_RSA(pkey);
    if (rsa == NULL) {
        EVP_PKEY_free(pkey);
        return NULL;
    }
    const BIGNUM *n = NULL;
    const BIGNUM *e = NULL;
    const BIGNUM *d = NULL;
    RSA_get0_key(rsa, &n, &e, &d);
    if (!valid_rsa_pub_bn(n, e) || d == NULL || BN_is_negative(d) || BN_ucmp(d, n) >= 0 ||
        RSA_check_key(rsa) != 1) {
        EVP_PKEY_free(pkey);
        return NULL;
    }
    return pkey;
}

int32_t blood_crypto_rsa_verify(
    const uint8_t *mod, size_t mod_len,
    const uint8_t *exp, size_t exp_len,
    uint32_t padding,
    uint32_t digest,
    const uint8_t *msg, size_t msg_len,
    const uint8_t *sig, size_t sig_len
) {
    ERR_clear_error();
    const EVP_MD *md = select_digest(digest);
    if (md == NULL || !valid_rsa_padding(padding) ||
        !valid_buf(mod, mod_len) || !valid_buf(exp, exp_len) ||
        !valid_buf(msg, msg_len) || !valid_buf(sig, sig_len)) {
        return BC_ERR_BACKEND;
    }

    while (mod_len > 0 && mod[0] == 0) { mod++; mod_len--; }
    while (exp_len > 0 && exp[0] == 0) { exp++; exp_len--; }
    if (mod_len == 0 || mod_len > BC_RSA_MAX_MOD_BYTES ||
        exp_len == 0 || exp_len > BC_RSA_MAX_EXP_BYTES) {
        return BC_ERR_INVALID_KEY;
    }

    int32_t ret = BC_ERR_BACKEND;
    BIGNUM *n = BN_bin2bn(mod, mod_len, NULL);
    BIGNUM *e = BN_bin2bn(exp, exp_len, NULL);
    RSA *rsa = NULL;
    EVP_PKEY *pkey = NULL;
    EVP_MD_CTX *mctx = NULL;

    if (n == NULL || e == NULL) {
        goto done;
    }
    if (!valid_rsa_pub_bn(n, e)) {
        ret = BC_ERR_INVALID_KEY;
        goto done;
    }

    rsa = RSA_new();
    if (rsa == NULL || RSA_set0_key(rsa, n, e, NULL) != 1) {
        goto done;
    }
    n = NULL;
    e = NULL;

    if (RSA_check_key(rsa) != 1) {
        ret = BC_ERR_INVALID_KEY;
        goto done;
    }

    if (sig_len != (size_t)RSA_size(rsa)) {
        ret = 0;
        goto done;
    }

    pkey = EVP_PKEY_new();
    if (pkey == NULL || EVP_PKEY_assign_RSA(pkey, rsa) != 1) {
        goto done;
    }
    rsa = NULL;

    mctx = EVP_MD_CTX_new();
    EVP_PKEY_CTX *pctx = NULL;
    if (mctx == NULL ||
        EVP_DigestVerifyInit(mctx, &pctx, md, NULL, pkey) != 1 ||
        pctx == NULL ||
        !configure_rsa_padding(pctx, padding, md)) {
        goto done;
    }

    int vrc = EVP_DigestVerify(mctx, nonnull_ptr(sig, sig_len), sig_len,
                               nonnull_ptr(msg, msg_len), msg_len);
    if (vrc == 1) {
        ret = 1;
    } else if (vrc == 0) {
        ret = 0;
    } else {
        ret = BC_ERR_BACKEND;
    }

done:
    EVP_MD_CTX_free(mctx);
    EVP_PKEY_free(pkey);
    RSA_free(rsa);
    BN_free(n);
    BN_free(e);
    ERR_clear_error();
    return ret;
}

int32_t blood_crypto_rsa_sign(
    const uint8_t *der, size_t der_len,
    uint32_t padding,
    uint32_t digest,
    const uint8_t *msg, size_t msg_len,
    uint8_t *out, size_t out_len
) {
    ERR_clear_error();
    const EVP_MD *md = select_digest(digest);
    if (md == NULL || !valid_rsa_padding(padding) ||
        out == NULL || out_len == 0 || out_len > BC_RSA_MAX_MOD_BYTES ||
        !valid_buf(der, der_len) || !valid_buf(msg, msg_len)) {
        return BC_ERR_BACKEND;
    }

    int32_t ret = BC_ERR_BACKEND;
    EVP_PKEY *pkey = parse_rsa_pkcs8(der, der_len);
    EVP_MD_CTX *mctx = NULL;
    if (pkey == NULL) {
        ret = BC_ERR_INVALID_KEY;
        goto done;
    }

    mctx = EVP_MD_CTX_new();
    EVP_PKEY_CTX *pctx = NULL;
    if (mctx == NULL ||
        EVP_DigestSignInit(mctx, &pctx, md, NULL, pkey) != 1 ||
        pctx == NULL ||
        !configure_rsa_padding(pctx, padding, md)) {
        goto done;
    }

    size_t sig_len = out_len;
    if (EVP_DigestSign(mctx, out, &sig_len, nonnull_ptr(msg, msg_len), msg_len) != 1 ||
        sig_len == 0 || sig_len > out_len) {
        goto done;
    }
    ret = (int32_t)sig_len;

done:
    if (ret <= 0) {
        cleanse_opt(out, out_len);
    }
    EVP_MD_CTX_free(mctx);
    EVP_PKEY_free(pkey);
    ERR_clear_error();
    return ret;
}

int32_t blood_crypto_rsa_public_key(
    const uint8_t *der, size_t der_len,
    uint8_t *out_n, size_t out_n_cap,
    uint8_t *out_e, size_t out_e_cap,
    blood_crypto_rsa_pub_lens *out_lens
) {
    ERR_clear_error();
    if (out_n == NULL || out_e == NULL || out_lens == NULL || !valid_buf(der, der_len)) {
        return BC_ERR_BACKEND;
    }
    out_lens->n_len = 0;
    out_lens->e_len = 0;

    int32_t ret = BC_ERR_BACKEND;
    EVP_PKEY *pkey = parse_rsa_pkcs8(der, der_len);
    if (pkey == NULL) {
        ret = BC_ERR_INVALID_KEY;
        goto done;
    }

    const RSA *rsa = EVP_PKEY_get0_RSA(pkey);
    const BIGNUM *n = NULL;
    const BIGNUM *e = NULL;
    RSA_get0_key(rsa, &n, &e, NULL);
    size_t n_bytes = BN_num_bytes(n);
    size_t e_bytes = BN_num_bytes(e);
    if (n_bytes == 0 || n_bytes > out_n_cap || e_bytes == 0 || e_bytes > out_e_cap) {
        goto done;
    }
    size_t nw = BN_bn2bin(n, out_n);
    size_t ew = BN_bn2bin(e, out_e);
    if (nw != n_bytes || ew != e_bytes) {
        goto done;
    }
    out_lens->n_len = (uint32_t)nw;
    out_lens->e_len = (uint32_t)ew;
    ret = BC_OK;

done:
    if (ret != BC_OK) {
        cleanse_opt(out_n, out_n_cap);
        cleanse_opt(out_e, out_e_cap);
    }
    EVP_PKEY_free(pkey);
    ERR_clear_error();
    return ret;
}

static int select_curve(uint32_t curve, int *out_nid, size_t *out_coord_len) {
    if (curve == BC_CURVE_P256) {
        *out_nid = NID_X9_62_prime256v1;
        *out_coord_len = 32u;
        return 1;
    }
    if (curve == BC_CURVE_P384) {
        *out_nid = NID_secp384r1;
        *out_coord_len = 48u;
        return 1;
    }
    return 0;
}

static int hash_for_curve(uint32_t curve, const uint8_t *msg, size_t msg_len, uint8_t out[48]) {
    const uint8_t *p = nonnull_ptr(msg, msg_len);
    if (curve == BC_CURVE_P256) {
        return SHA256(p, msg_len, out) != NULL;
    }
    if (curve == BC_CURVE_P384) {
        return SHA384(p, msg_len, out) != NULL;
    }
    return 0;
}

int32_t blood_crypto_ecdsa_public_key(
    uint32_t curve,
    const uint8_t *scalar, size_t scalar_len,
    uint8_t *out_xy, size_t out_xy_len
) {
    ERR_clear_error();
    int nid = 0;
    size_t coord_len = 0;
    if (!select_curve(curve, &nid, &coord_len) ||
        scalar == NULL || scalar_len != coord_len ||
        out_xy == NULL || out_xy_len != 2u * coord_len) {
        return BC_ERR_BACKEND;
    }

    int32_t ret = BC_ERR_BACKEND;
    EC_KEY *eckey = EC_KEY_new_by_curve_name(nid);
    BIGNUM *d = NULL;
    BIGNUM *x = NULL;
    BIGNUM *y = NULL;
    EC_POINT *pub = NULL;

    if (eckey == NULL) {
        goto done;
    }
    const EC_GROUP *group = EC_KEY_get0_group(eckey);
    const BIGNUM *order = group != NULL ? EC_GROUP_get0_order(group) : NULL;
    d = BN_bin2bn(scalar, coord_len, NULL);
    if (group == NULL || order == NULL || d == NULL) {
        goto done;
    }
    if (BN_is_zero(d) || BN_ucmp(d, order) >= 0) {
        ret = BC_ERR_INVALID_KEY;
        goto done;
    }

    pub = EC_POINT_new(group);
    x = BN_new();
    y = BN_new();
    if (pub == NULL || x == NULL || y == NULL ||
        EC_POINT_mul(group, pub, d, NULL, NULL, NULL) != 1 ||
        EC_POINT_is_at_infinity(group, pub) ||
        EC_POINT_get_affine_coordinates_GFp(group, pub, x, y, NULL) != 1 ||
        BN_bn2bin_padded(out_xy, coord_len, x) != 1 ||
        BN_bn2bin_padded(out_xy + coord_len, coord_len, y) != 1) {
        goto done;
    }
    ret = BC_OK;

done:
    if (ret != BC_OK) {
        cleanse_opt(out_xy, out_xy_len);
    }
    EC_POINT_free(pub);
    BN_clear_free(x);
    BN_clear_free(y);
    BN_clear_free(d);
    EC_KEY_free(eckey);
    ERR_clear_error();
    return ret;
}

int32_t blood_crypto_ecdsa_sign(
    uint32_t curve,
    const uint8_t *scalar, size_t scalar_len,
    const uint8_t *msg, size_t msg_len,
    uint8_t *out_sig, size_t out_sig_len
) {
    ERR_clear_error();
    int nid = 0;
    size_t coord_len = 0;
    if (!select_curve(curve, &nid, &coord_len) ||
        scalar == NULL || scalar_len != coord_len ||
        !valid_buf(msg, msg_len) ||
        out_sig == NULL || out_sig_len != 2u * coord_len) {
        return BC_ERR_BACKEND;
    }

    int32_t ret = BC_ERR_BACKEND;
    uint8_t digest[48];
    memset(digest, 0, sizeof(digest));
    EC_KEY *eckey = EC_KEY_new_by_curve_name(nid);
    BIGNUM *d = NULL;
    ECDSA_SIG *sig = NULL;

    if (eckey == NULL) {
        goto done;
    }
    const EC_GROUP *group = EC_KEY_get0_group(eckey);
    const BIGNUM *order = group != NULL ? EC_GROUP_get0_order(group) : NULL;
    d = BN_bin2bn(scalar, coord_len, NULL);
    if (group == NULL || order == NULL || d == NULL) {
        goto done;
    }
    if (BN_is_zero(d) || BN_ucmp(d, order) >= 0) {
        ret = BC_ERR_INVALID_KEY;
        goto done;
    }
    if (EC_KEY_set_private_key(eckey, d) != 1 ||
        !hash_for_curve(curve, msg, msg_len, digest)) {
        goto done;
    }

    sig = ECDSA_do_sign(digest, coord_len, eckey);
    if (sig == NULL) {
        goto done;
    }
    const BIGNUM *r = NULL;
    const BIGNUM *s = NULL;
    ECDSA_SIG_get0(sig, &r, &s);
    if (r == NULL || s == NULL ||
        BN_bn2bin_padded(out_sig, coord_len, r) != 1 ||
        BN_bn2bin_padded(out_sig + coord_len, coord_len, s) != 1) {
        goto done;
    }
    ret = BC_OK;

done:
    OPENSSL_cleanse(digest, sizeof(digest));
    if (ret != BC_OK) {
        cleanse_opt(out_sig, out_sig_len);
    }
    ECDSA_SIG_free(sig);
    BN_clear_free(d);
    EC_KEY_free(eckey);
    ERR_clear_error();
    return ret;
}

int32_t blood_crypto_ecdsa_verify(
    uint32_t curve,
    const uint8_t *pub_xy, size_t pub_xy_len,
    const uint8_t *msg, size_t msg_len,
    const uint8_t *sig_rs, size_t sig_rs_len
) {
    ERR_clear_error();
    int nid = 0;
    size_t coord_len = 0;
    if (!select_curve(curve, &nid, &coord_len) ||
        pub_xy == NULL || pub_xy_len != 2u * coord_len ||
        !valid_buf(msg, msg_len) ||
        sig_rs == NULL || sig_rs_len != 2u * coord_len) {
        return BC_ERR_BACKEND;
    }

    int32_t ret = BC_ERR_BACKEND;
    uint8_t sec1[97];
    uint8_t digest[48];
    memset(digest, 0, sizeof(digest));
    sec1[0] = 0x04u;
    memcpy(sec1 + 1, pub_xy, 2u * coord_len);

    EC_KEY *eckey = EC_KEY_new_by_curve_name(nid);
    EC_POINT *pub = NULL;
    BIGNUM *r = NULL;
    BIGNUM *s = NULL;
    ECDSA_SIG *sig = NULL;

    if (eckey == NULL) {
        goto done;
    }
    const EC_GROUP *group = EC_KEY_get0_group(eckey);
    const BIGNUM *order = group != NULL ? EC_GROUP_get0_order(group) : NULL;
    if (group == NULL || order == NULL) {
        goto done;
    }
    pub = EC_POINT_new(group);
    if (pub == NULL) {
        goto done;
    }
    if (EC_POINT_oct2point(group, pub, sec1, 1u + 2u * coord_len, NULL) != 1 ||
        EC_POINT_is_at_infinity(group, pub)) {
        ret = BC_ERR_INVALID_KEY;
        goto done;
    }
    if (EC_KEY_set_public_key(eckey, pub) != 1) {
        goto done;
    }
    if (EC_KEY_check_key(eckey) != 1) {
        ret = BC_ERR_INVALID_KEY;
        goto done;
    }

    r = BN_bin2bn(sig_rs, coord_len, NULL);
    s = BN_bin2bn(sig_rs + coord_len, coord_len, NULL);
    if (r == NULL || s == NULL) {
        goto done;
    }
    if (BN_is_zero(r) || BN_ucmp(r, order) >= 0 ||
        BN_is_zero(s) || BN_ucmp(s, order) >= 0) {
        ret = 0;
        goto done;
    }

    sig = ECDSA_SIG_new();
    if (sig == NULL || ECDSA_SIG_set0(sig, r, s) != 1) {
        goto done;
    }
    r = NULL;
    s = NULL;

    if (!hash_for_curve(curve, msg, msg_len, digest)) {
        goto done;
    }
    int vrc = ECDSA_do_verify(digest, coord_len, sig, eckey);
    if (vrc == 1) {
        ret = 1;
    } else if (vrc == 0) {
        ret = 0;
    } else {
        ret = BC_ERR_BACKEND;
    }

done:
    OPENSSL_cleanse(digest, sizeof(digest));
    ECDSA_SIG_free(sig);
    BN_free(r);
    BN_free(s);
    EC_POINT_free(pub);
    EC_KEY_free(eckey);
    ERR_clear_error();
    return ret;
}

int32_t blood_crypto_ecdh(
    uint32_t curve,
    const uint8_t *scalar, size_t scalar_len,
    const uint8_t *peer_xy, size_t peer_xy_len,
    uint8_t *out, size_t out_len
) {
    static const uint8_t ZERO48[48] = {0};
    ERR_clear_error();
    int nid = 0;
    size_t coord_len = 0;
    if (!select_curve(curve, &nid, &coord_len) ||
        scalar == NULL || scalar_len != coord_len ||
        peer_xy == NULL || peer_xy_len != 2u * coord_len ||
        out == NULL || out_len != coord_len) {
        return BC_ERR_BACKEND;
    }

    int32_t ret = BC_ERR_BACKEND;
    uint8_t sec1[97];
    sec1[0] = 0x04u;
    memcpy(sec1 + 1, peer_xy, 2u * coord_len);

    EC_KEY *priv_key = EC_KEY_new_by_curve_name(nid);
    EC_KEY *peer_key = EC_KEY_new_by_curve_name(nid);
    EC_POINT *peer_pt = NULL;
    BIGNUM *d = NULL;

    if (priv_key == NULL || peer_key == NULL) {
        goto done;
    }
    const EC_GROUP *group = EC_KEY_get0_group(priv_key);
    const BIGNUM *order = group != NULL ? EC_GROUP_get0_order(group) : NULL;
    d = BN_bin2bn(scalar, coord_len, NULL);
    if (group == NULL || order == NULL || d == NULL) {
        goto done;
    }
    if (BN_is_zero(d) || BN_ucmp(d, order) >= 0) {
        ret = BC_ERR_INVALID_KEY;
        goto done;
    }
    if (EC_KEY_set_private_key(priv_key, d) != 1) {
        goto done;
    }

    peer_pt = EC_POINT_new(group);
    if (peer_pt == NULL) {
        goto done;
    }
    if (EC_POINT_oct2point(group, peer_pt, sec1, 1u + 2u * coord_len, NULL) != 1 ||
        EC_POINT_is_at_infinity(group, peer_pt)) {
        ret = BC_ERR_INVALID_KEY;
        goto done;
    }
    if (EC_KEY_set_public_key(peer_key, peer_pt) != 1) {
        goto done;
    }
    if (EC_KEY_check_key(peer_key) != 1) {
        ret = BC_ERR_INVALID_KEY;
        goto done;
    }

    int written = ECDH_compute_key(out, coord_len, peer_pt, priv_key, NULL);
    if (written < 0 || (size_t)written != coord_len) {
        goto done;
    }
    if (CRYPTO_memcmp(out, ZERO48, coord_len) == 0) {
        ret = BC_ERR_INVALID_KEY;
        goto done;
    }
    ret = BC_OK;

done:
    if (ret != BC_OK) {
        cleanse_opt(out, out_len);
    }
    EC_POINT_free(peer_pt);
    BN_clear_free(d);
    EC_KEY_free(peer_key);
    EC_KEY_free(priv_key);
    ERR_clear_error();
    return ret;
}
