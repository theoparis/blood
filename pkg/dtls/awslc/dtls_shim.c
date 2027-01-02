/* Minimal C11 datagram-BIO shim for pkg/dtls/awslc (AWS-LC, DTLS 1.2 client and server).
 *
 * Isolation and ownership properties:
 * - Uses a custom packet-queue BIO_METHOD (BIO_TYPE_SOURCE_SINK) so every BIO_write and BIO_read
 *   preserves exact UDP datagram boundaries (unlike BIO_s_mem, which is a byte stream).
 * - Never performs socket I/O, never reads config files or default CA paths, never prints, and
 *   never aborts/exits.
 * - Drives DTLS retransmission timers solely from caller-supplied monotonic nanoseconds via
 *   SSL_CTX_set_current_time_cb and a thread-local delta set on each synchronous shim entry.
 *   (AWS-LC passes ssl == NULL to the current-time callback.)
 * - Returns opaque heap pointers owned exclusively by live.blood's mutex-guarded SlotMap, which
 *   enforces handle generations, single-caller exclusion per connection, and deferred close.
 * - Never retains borrowed caller slice pointers past return.
 * - Clears the thread-local AWS-LC error queue (ERR_clear_error) on entry and every exit path.
 * - Upstream AWS-LC is maintained separately; this shim is unaudited and makes no FIPS claim.
 */

#ifdef _WIN32
/* Keep <winsock2.h> -> <windows.h> from pulling in <wincrypt.h>, whose
 * X509_NAME / PKCS7_SIGNER_INFO macros collide with AWS-LC headers. */
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOCRYPT
#define NOCRYPT
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#else
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#endif

#include <limits.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#ifdef _WIN32
#include <winsock2.h>
#undef X509_NAME
#undef X509_EXTENSIONS
#undef X509_CERT_PAIR
#undef PKCS7_ISSUER_AND_SERIAL
#undef PKCS7_SIGNER_INFO
#undef OCSP_REQUEST
#undef OCSP_RESPONSE
#else
#include <sys/time.h>
#endif

#include <openssl/asn1.h>
#include <openssl/base.h>
#include <openssl/bio.h>
#include <openssl/bn.h>
#include <openssl/crypto.h>
#include <openssl/ec.h>
#include <openssl/ec_key.h>
#include <openssl/err.h>
#include <openssl/evp.h>
#include <openssl/mem.h>
#include <openssl/nid.h>
#include <openssl/pool.h>
#include <openssl/sha.h>
#include <openssl/ssl.h>
#include <openssl/stack.h>
#include <openssl/x509.h>
#include <openssl/x509v3.h>

#ifndef OPENSSL_IS_AWSLC
#error "pkg/dtls/awslc requires AWS-LC headers"
#endif
#ifdef OPENSSL_NO_THREADS
#error "pkg/dtls/awslc requires AWS-LC built with thread support"
#endif

#if defined(_MSC_VER) && !defined(__clang__)
#define BLOOD_DTLS_THREAD_LOCAL __declspec(thread)
#else
#define BLOOD_DTLS_THREAD_LOCAL _Thread_local
#endif

enum {
    STATUS_OK = 0,
    STATUS_NEED_MORE = 1,
    STATUS_CONNECTED = 2,
    STATUS_APP_DATA = 3,
    STATUS_PEER_CLOSED = 4,

    STATUS_ERR = -1,
    STATUS_ERR_BUF_TOO_SMALL = -2
};

enum {
    ROLE_CLIENT = 0,
    ROLE_SERVER = 1
};

enum {
    AUTH_FINGERPRINT = 0,
    AUTH_DEFERRED_FP = 1,
    AUTH_NO_CLIENT_CERT = 2
};

enum {
    ERR_NONE = 0,
    ERR_INVALID_CONFIG = 1,
    ERR_INVALID_KEY = 2,
    ERR_INVALID_CERT = 3,
    ERR_WRONG_STATE = 4,
    ERR_DATAGRAM_TOO_LARGE = 5,
    ERR_FINGERPRINT_MISMATCH = 6,
    ERR_MISSING_PEER_CERT = 7,
    ERR_MISSING_EMS = 8,
    ERR_HANDSHAKE_FAILED = 9,
    ERR_ALERT = 10,
    ERR_TIMEOUT = 11,
    ERR_CLOSED = 12,
    ERR_UNSUPPORTED = 13,
    ERR_BACKEND = 14
};

enum {
    STATE_HANDSHAKING = 0,
    STATE_CONNECTED = 1,
    STATE_CLOSED = 2,
    STATE_FAILED = 3
};

#define MIN_MTU 256u
#define MAX_MTU 16384u
#define MAX_PLAINTEXT 16384u
#define MAX_DATAGRAM 65535u
#define MAX_COMMON_NAME 64u
#define MAX_QUEUE_PKTS 256u
#define MAX_QUEUE_BYTES (1024u * 1024u)
#define MAX_CERT_DER 65536u
#define NS_PER_SEC 1000000000ULL
#define NS_PER_USEC 1000ULL

typedef struct {
    uint32_t code;
    uint32_t alert;
} blood_dtls_error;

typedef struct {
    uint64_t plain_len;
    uint16_t suite_code;
    uint16_t group_code;
    uint16_t srtp_code;
    uint8_t has_peer_fp;
    uint8_t ems;
    uint8_t peer_fp[32];
} blood_dtls_step_out;

typedef struct dgram_node {
    struct dgram_node *next;
    size_t len;
    uint8_t data[];
} dgram_node;

typedef struct {
    dgram_node *head;
    dgram_node *tail;
    size_t count;
    size_t bytes;
    uint32_t mtu;
} dgram_queue;

typedef struct blood_dtls_conn {
    SSL_CTX *ctx;
    SSL *ssl;
    BIO_METHOD *bio_meth;
    dgram_queue rx_q;
    dgram_queue tx_q;
    uint64_t base_now_ns;
    uint64_t last_now_ns;
    uint32_t role;
    uint32_t peer_auth;
    uint32_t state;
    uint32_t verify_err;
    uint8_t require_ems;
    uint8_t has_expected_fp;
    uint8_t has_peer_fp;
    uint8_t fp_verified;
    uint8_t peer_closed;
    uint8_t expected_fp[32];
    uint8_t peer_fp[32];
} blood_dtls_conn;

static BLOOD_DTLS_THREAD_LOCAL uint64_t g_dtls_clock_delta_ns = 0u;

static void set_err(blood_dtls_error *err, uint32_t code, uint32_t alert) {
    if (err != NULL) {
        err->code = code;
        err->alert = alert;
    }
}

static void dtls_time_cb(const SSL *ssl, struct timeval *out_clock) {
    (void)ssl;
    if (out_clock == NULL) {
        return;
    }
    uint64_t delta = g_dtls_clock_delta_ns;
    uint64_t secs = 1u + (delta / NS_PER_SEC);
    uint64_t usecs = (delta % NS_PER_SEC) / NS_PER_USEC;
#ifdef _WIN32
    if (secs > (uint64_t)LONG_MAX) {
        secs = (uint64_t)LONG_MAX;
    }
    out_clock->tv_sec = (long)secs;
    out_clock->tv_usec = (long)usecs;
#else
    if (secs > (uint64_t)INT64_MAX) {
        secs = (uint64_t)INT64_MAX;
    }
    out_clock->tv_sec = (time_t)secs;
    out_clock->tv_usec = (suseconds_t)usecs;
#endif
}

static void set_conn_clock(blood_dtls_conn *c, uint64_t now_ns) {
    if (now_ns > c->last_now_ns) {
        c->last_now_ns = now_ns;
    }
    g_dtls_clock_delta_ns = c->last_now_ns - c->base_now_ns;
}

static void sync_conn_clock(const blood_dtls_conn *c) {
    g_dtls_clock_delta_ns = c->last_now_ns - c->base_now_ns;
}

/* ---- Datagram FIFO queue & custom BIO_METHOD ---- */

static int dq_push(dgram_queue *q, const uint8_t *data, size_t len) {
    if (len > MAX_DATAGRAM) {
        return 0;
    }
    if (q->count >= MAX_QUEUE_PKTS || len > MAX_QUEUE_BYTES - q->bytes) {
        return 0;
    }
    if (len > SIZE_MAX - sizeof(dgram_node)) {
        return 0;
    }
    dgram_node *node = (dgram_node *)malloc(sizeof(dgram_node) + len);
    if (node == NULL) {
        return 0;
    }
    node->next = NULL;
    node->len = len;
    if (len > 0u && data != NULL) {
        memcpy(node->data, data, len);
    }
    if (q->tail != NULL) {
        q->tail->next = node;
    } else {
        q->head = node;
    }
    q->tail = node;
    q->count += 1u;
    q->bytes += len;
    return 1;
}

static dgram_node *dq_pop(dgram_queue *q) {
    dgram_node *node = q->head;
    if (node == NULL) {
        return NULL;
    }
    q->head = node->next;
    if (q->head == NULL) {
        q->tail = NULL;
    }
    q->count -= 1u;
    q->bytes -= node->len;
    node->next = NULL;
    return node;
}

static void dq_free_node(dgram_node *node) {
    if (node == NULL) {
        return;
    }
    if (node->len > 0u) {
        OPENSSL_cleanse(node->data, node->len);
    }
    free(node);
}

static void dq_clear(dgram_queue *q) {
    dgram_node *cur = q->head;
    while (cur != NULL) {
        dgram_node *next = cur->next;
        dq_free_node(cur);
        cur = next;
    }
    q->head = NULL;
    q->tail = NULL;
    q->count = 0u;
    q->bytes = 0u;
}

static int dgram_bio_write(BIO *bio, const char *in, int inl) {
    BIO_clear_retry_flags(bio);
    if (inl < 0 || (inl > 0 && in == NULL)) {
        return -1;
    }
    if (inl == 0) {
        return 0;
    }
    dgram_queue *q = (dgram_queue *)BIO_get_data(bio);
    if (q == NULL) {
        return -1;
    }
    size_t len = (size_t)inl;
    if (!dq_push(q, (const uint8_t *)in, len)) {
        BIO_set_retry_write(bio);
        return -1;
    }
    return inl;
}

static int dgram_bio_read(BIO *bio, char *out, int outl) {
    BIO_clear_retry_flags(bio);
    if (outl <= 0 || out == NULL) {
        return 0;
    }
    dgram_queue *q = (dgram_queue *)BIO_get_data(bio);
    if (q == NULL) {
        return -1;
    }
    dgram_node *node = dq_pop(q);
    if (node == NULL) {
        BIO_set_retry_read(bio);
        return -1;
    }
    size_t cap = (size_t)outl;
    size_t n = node->len < cap ? node->len : cap;
    if (n > 0u) {
        memcpy(out, node->data, n);
    }
    dq_free_node(node);
    return (int)n;
}

static long dgram_bio_ctrl(BIO *bio, int cmd, long num, void *ptr) {
    (void)num;
    (void)ptr;
    dgram_queue *q = (dgram_queue *)BIO_get_data(bio);
    switch (cmd) {
        case BIO_CTRL_FLUSH:
            return 1L;
        case BIO_CTRL_EOF:
            return 0L;
        case BIO_CTRL_PENDING:
            if (q == NULL || q->head == NULL) {
                return 0L;
            }
            return q->head->len > (size_t)LONG_MAX ? LONG_MAX : (long)q->head->len;
        case BIO_CTRL_WPENDING:
            return 0L;
        case BIO_CTRL_DGRAM_QUERY_MTU:
        case BIO_CTRL_DGRAM_GET_MTU:
        case BIO_CTRL_DGRAM_GET_FALLBACK_MTU:
            return q != NULL ? (long)q->mtu : 1200L;
        case BIO_CTRL_DGRAM_MTU_EXCEEDED:
            return 0L;
        default:
            return 0L;
    }
}

static int dgram_bio_create(BIO *bio) {
    BIO_set_init(bio, 1);
    return 1;
}

static int dgram_bio_destroy(BIO *bio) {
    if (bio == NULL) {
        return 0;
    }
    BIO_set_data(bio, NULL);
    BIO_set_init(bio, 0);
    return 1;
}

static BIO_METHOD *make_dgram_bio_method(void) {
    BIO_METHOD *m = BIO_meth_new(BIO_TYPE_SOURCE_SINK, "blood_dtls_dgram");
    if (m == NULL) {
        return NULL;
    }
    if (!BIO_meth_set_write(m, dgram_bio_write) ||
        !BIO_meth_set_read(m, dgram_bio_read) ||
        !BIO_meth_set_ctrl(m, dgram_bio_ctrl) ||
        !BIO_meth_set_create(m, dgram_bio_create) ||
        !BIO_meth_set_destroy(m, dgram_bio_destroy)) {
        BIO_meth_free(m);
        return NULL;
    }
    return m;
}

/* ---- P-256 key and self-signed X.509v3 leaf certificate helpers ---- */

static EVP_PKEY *load_p256_pkey(const uint8_t *scalar, size_t scalar_len) {
    if (scalar == NULL || scalar_len != 32u) {
        return NULL;
    }
    EC_KEY *ec = EC_KEY_new_by_curve_name(NID_X9_62_prime256v1);
    BIGNUM *priv = BN_bin2bn(scalar, scalar_len, NULL);
    EC_POINT *pub = NULL;
    EVP_PKEY *pkey = NULL;
    if (ec == NULL || priv == NULL) {
        goto done;
    }
    const EC_GROUP *group = EC_KEY_get0_group(ec);
    const BIGNUM *order = group != NULL ? EC_GROUP_get0_order(group) : NULL;
    if (group == NULL || order == NULL) {
        goto done;
    }
    if (BN_is_zero(priv) || BN_cmp(priv, order) >= 0) {
        goto done;
    }
    pub = EC_POINT_new(group);
    if (pub == NULL) {
        goto done;
    }
    if (EC_POINT_mul(group, pub, priv, NULL, NULL, NULL) != 1) {
        goto done;
    }
    if (EC_KEY_set_private_key(ec, priv) != 1 ||
        EC_KEY_set_public_key(ec, pub) != 1 ||
        EC_KEY_check_key(ec) != 1) {
        goto done;
    }
    pkey = EVP_PKEY_new();
    if (pkey == NULL || EVP_PKEY_assign_EC_KEY(pkey, ec) != 1) {
        EVP_PKEY_free(pkey);
        pkey = NULL;
        goto done;
    }
    ec = NULL; /* owned by pkey */
done:
    EC_POINT_free(pub);
    BN_clear_free(priv);
    EC_KEY_free(ec);
    return pkey;
}

static int add_x509_ext(X509 *cert, int nid, const char *value) {
    X509V3_CTX ctx;
    X509V3_set_ctx_nodb(&ctx);
    X509V3_set_ctx(&ctx, cert, cert, NULL, NULL, 0);
    X509_EXTENSION *ext = X509V3_EXT_conf_nid(NULL, &ctx, nid, value);
    if (ext == NULL) {
        return 0;
    }
    int ok = X509_add_ext(cert, ext, -1);
    X509_EXTENSION_free(ext);
    return ok == 1;
}

int32_t blood_dtls_generate_key(
    uint8_t *out,
    size_t out_len,
    blood_dtls_error *err
) {
    ERR_clear_error();
    set_err(err, ERR_NONE, 0u);
    if (out == NULL || out_len != 32u) {
        set_err(err, ERR_INVALID_CONFIG, 0u);
        ERR_clear_error();
        return STATUS_ERR;
    }
    EC_KEY *ec = EC_KEY_new_by_curve_name(NID_X9_62_prime256v1);
    if (ec == NULL || EC_KEY_generate_key(ec) != 1) {
        EC_KEY_free(ec);
        OPENSSL_cleanse(out, out_len);
        set_err(err, ERR_BACKEND, 0u);
        ERR_clear_error();
        return STATUS_ERR;
    }
    const BIGNUM *priv = EC_KEY_get0_private_key(ec);
    if (priv == NULL || BN_bn2bin_padded(out, 32u, priv) != 1) {
        EC_KEY_free(ec);
        OPENSSL_cleanse(out, out_len);
        set_err(err, ERR_BACKEND, 0u);
        ERR_clear_error();
        return STATUS_ERR;
    }
    EC_KEY_free(ec);
    ERR_clear_error();
    return STATUS_OK;
}

int32_t blood_dtls_generate_cert(
    const uint8_t *scalar,
    size_t scalar_len,
    const uint8_t *cn,
    size_t cn_len,
    const uint8_t *serial,
    size_t serial_len,
    int64_t not_before_secs,
    int64_t not_after_secs,
    uint8_t *der_out,
    size_t der_cap,
    uint64_t *der_len_out,
    uint8_t *fp_out,
    size_t fp_len,
    blood_dtls_error *err
) {
    ERR_clear_error();
    set_err(err, ERR_NONE, 0u);
    if (der_len_out != NULL) {
        *der_len_out = 0u;
    }
    if (cn == NULL || cn_len == 0u || cn_len > MAX_COMMON_NAME ||
        serial == NULL || serial_len != 16u ||
        not_before_secs < 0 || not_before_secs >= not_after_secs ||
        der_len_out == NULL || fp_out == NULL || fp_len != 32u ||
        (der_cap > 0u && der_out == NULL)) {
        set_err(err, ERR_INVALID_CONFIG, 0u);
        ERR_clear_error();
        return STATUS_ERR;
    }
    if (memchr(cn, '\0', cn_len) != NULL) {
        set_err(err, ERR_INVALID_CONFIG, 0u);
        ERR_clear_error();
        return STATUS_ERR;
    }

    int32_t rc = STATUS_ERR;
    EVP_PKEY *pkey = load_p256_pkey(scalar, scalar_len);
    X509 *x = NULL;
    BIGNUM *ser_bn = NULL;
    uint8_t *der_buf = NULL;
    uint8_t norm_serial[16];

    if (pkey == NULL) {
        set_err(err, ERR_INVALID_KEY, 0u);
        goto done;
    }

    memcpy(norm_serial, serial, 16u);
    norm_serial[0] &= 0x7fu;
    uint8_t any_nz = 0u;
    for (size_t i = 0u; i < 16u; i++) {
        any_nz |= norm_serial[i];
    }
    if (any_nz == 0u) {
        norm_serial[15] = 1u;
    }

    x = X509_new();
    ser_bn = BN_bin2bn(norm_serial, 16u, NULL);
    if (x == NULL || ser_bn == NULL) {
        set_err(err, ERR_BACKEND, 0u);
        goto done;
    }
    if (X509_set_version(x, 2L) != 1 ||
        BN_to_ASN1_INTEGER(ser_bn, X509_get_serialNumber(x)) == NULL ||
        ASN1_TIME_set_posix(X509_getm_notBefore(x), not_before_secs) == NULL ||
        ASN1_TIME_set_posix(X509_getm_notAfter(x), not_after_secs) == NULL ||
        X509_set_pubkey(x, pkey) != 1) {
        set_err(err, ERR_INVALID_CONFIG, 0u);
        goto done;
    }
    X509_NAME *name = X509_get_subject_name(x);
    if (name == NULL ||
        X509_NAME_add_entry_by_txt(name, "CN", MBSTRING_UTF8, cn, (int)cn_len, -1, 0) != 1 ||
        X509_set_issuer_name(x, name) != 1) {
        set_err(err, ERR_INVALID_CONFIG, 0u);
        goto done;
    }
    if (!add_x509_ext(x, NID_basic_constraints, "critical,CA:FALSE") ||
        !add_x509_ext(x, NID_key_usage, "critical,digitalSignature")) {
        set_err(err, ERR_BACKEND, 0u);
        goto done;
    }
    if (X509_sign(x, pkey, EVP_sha256()) <= 0) {
        set_err(err, ERR_BACKEND, 0u);
        goto done;
    }

    int dlen = i2d_X509(x, &der_buf);
    if (dlen <= 0 || der_buf == NULL) {
        set_err(err, ERR_BACKEND, 0u);
        goto done;
    }
    size_t ulen = (size_t)dlen;
    *der_len_out = (uint64_t)ulen;
    if (ulen > der_cap) {
        rc = STATUS_ERR_BUF_TOO_SMALL;
        goto done;
    }
    memcpy(der_out, der_buf, ulen);
    SHA256(der_buf, ulen, fp_out);
    rc = STATUS_OK;

done:
    OPENSSL_free(der_buf);
    BN_clear_free(ser_bn);
    X509_free(x);
    EVP_PKEY_free(pkey);
    OPENSSL_cleanse(norm_serial, sizeof(norm_serial));
    ERR_clear_error();
    return rc;
}

/* ---- Peer certificate fingerprint verification ---- */

static enum ssl_verify_result_t dtls_custom_verify_cb(SSL *ssl, uint8_t *out_alert) {
    if (ssl == NULL) {
        if (out_alert != NULL) {
            *out_alert = SSL_AD_INTERNAL_ERROR;
        }
        return ssl_verify_invalid;
    }
    blood_dtls_conn *c = (blood_dtls_conn *)SSL_get_app_data(ssl);
    if (c == NULL) {
        if (out_alert != NULL) {
            *out_alert = SSL_AD_INTERNAL_ERROR;
        }
        return ssl_verify_invalid;
    }
    const STACK_OF(CRYPTO_BUFFER) *chain = SSL_get0_peer_certificates(ssl);
    if (chain == NULL || sk_CRYPTO_BUFFER_num(chain) == 0u) {
        c->verify_err = ERR_MISSING_PEER_CERT;
        if (out_alert != NULL) {
            *out_alert = SSL_AD_BAD_CERTIFICATE;
        }
        return ssl_verify_invalid;
    }
    const CRYPTO_BUFFER *leaf = sk_CRYPTO_BUFFER_value(chain, 0u);
    if (leaf == NULL || CRYPTO_BUFFER_len(leaf) == 0u) {
        c->verify_err = ERR_MISSING_PEER_CERT;
        if (out_alert != NULL) {
            *out_alert = SSL_AD_BAD_CERTIFICATE;
        }
        return ssl_verify_invalid;
    }
    SHA256(CRYPTO_BUFFER_data(leaf), CRYPTO_BUFFER_len(leaf), c->peer_fp);
    c->has_peer_fp = 1u;

    if (!c->has_expected_fp) {
        if (c->peer_auth == AUTH_DEFERRED_FP) {
            return ssl_verify_retry;
        }
        c->verify_err = ERR_FINGERPRINT_MISMATCH;
        if (out_alert != NULL) {
            *out_alert = SSL_AD_BAD_CERTIFICATE;
        }
        return ssl_verify_invalid;
    }
    if (CRYPTO_memcmp(c->peer_fp, c->expected_fp, 32u) != 0) {
        c->verify_err = ERR_FINGERPRINT_MISMATCH;
        if (out_alert != NULL) {
            *out_alert = SSL_AD_BAD_CERTIFICATE;
        }
        return ssl_verify_invalid;
    }
    c->fp_verified = 1u;
    return ssl_verify_ok;
}

static int build_cipher_list(const uint16_t *codes, size_t count, char *buf, size_t cap) {
    if (count == 0u) {
        const char *def = "ECDHE-ECDSA-AES128-GCM-SHA256:ECDHE-ECDSA-CHACHA20-POLY1305";
        size_t n = strlen(def);
        if (n + 1u > cap) {
            return 0;
        }
        memcpy(buf, def, n + 1u);
        return 1;
    }
    size_t pos = 0u;
    for (size_t i = 0u; i < count; i++) {
        const char *name = NULL;
        if (codes[i] == 0xc02bu) {
            name = "ECDHE-ECDSA-AES128-GCM-SHA256";
        } else if (codes[i] == 0xcca9u) {
            name = "ECDHE-ECDSA-CHACHA20-POLY1305";
        } else {
            return 0;
        }
        size_t n = strlen(name);
        size_t need = n + (pos > 0u ? 1u : 0u) + 1u;
        if (need > cap - pos) {
            return 0;
        }
        if (pos > 0u) {
            buf[pos++] = ':';
        }
        memcpy(buf + pos, name, n);
        pos += n;
        buf[pos] = '\0';
    }
    return pos > 0u;
}

static int build_srtp_list(const uint16_t *codes, size_t count, char *buf, size_t cap) {
    size_t pos = 0u;
    for (size_t i = 0u; i < count; i++) {
        const char *name = NULL;
        if (codes[i] == SRTP_AES128_CM_SHA1_80) {
            name = "SRTP_AES128_CM_SHA1_80";
        } else if (codes[i] == SRTP_AES128_CM_SHA1_32) {
            name = "SRTP_AES128_CM_SHA1_32";
        } else if (codes[i] == SRTP_AEAD_AES_128_GCM) {
            name = "SRTP_AEAD_AES_128_GCM";
        } else if (codes[i] == SRTP_AEAD_AES_256_GCM) {
            name = "SRTP_AEAD_AES_256_GCM";
        } else {
            return 0;
        }
        size_t n = strlen(name);
        size_t need = n + (pos > 0u ? 1u : 0u) + 1u;
        if (need > cap - pos) {
            return 0;
        }
        if (pos > 0u) {
            buf[pos++] = ':';
        }
        memcpy(buf + pos, name, n);
        pos += n;
        buf[pos] = '\0';
    }
    return pos > 0u;
}

static void map_ssl_error(const blood_dtls_conn *c, blood_dtls_error *err) {
    if (c->verify_err != ERR_NONE) {
        set_err(err, c->verify_err, 0u);
        return;
    }
    uint32_t packed = ERR_peek_last_error();
    if (packed != 0u && ERR_GET_LIB(packed) == ERR_LIB_SSL) {
        int reason = ERR_GET_REASON(packed);
        if (reason == SSL_R_PEER_DID_NOT_RETURN_A_CERTIFICATE) {
            set_err(err, ERR_MISSING_PEER_CERT, 0u);
            return;
        }
        if (reason >= SSL_AD_REASON_OFFSET && reason <= SSL_AD_REASON_OFFSET + 255) {
            set_err(err, ERR_ALERT, (uint32_t)(reason - SSL_AD_REASON_OFFSET));
            return;
        }
    }
    set_err(err, ERR_HANDSHAKE_FAILED, 0u);
}

void blood_dtls_conn_free(blood_dtls_conn *c) {
    ERR_clear_error();
    if (c == NULL) {
        return;
    }
    if (c->ssl != NULL) {
        SSL_set_app_data(c->ssl, NULL);
        SSL_free(c->ssl);
        c->ssl = NULL;
    }
    if (c->ctx != NULL) {
        SSL_CTX_free(c->ctx);
        c->ctx = NULL;
    }
    if (c->bio_meth != NULL) {
        BIO_meth_free(c->bio_meth);
        c->bio_meth = NULL;
    }
    dq_clear(&c->rx_q);
    dq_clear(&c->tx_q);
    OPENSSL_cleanse(c, sizeof(*c));
    free(c);
    ERR_clear_error();
}

blood_dtls_conn *blood_dtls_conn_new(
    uint32_t role,
    uint32_t peer_auth,
    const uint8_t *expected_fp,
    size_t expected_fp_len,
    uint32_t mtu,
    uint32_t initial_timeout_ms,
    uint32_t require_ems,
    const uint16_t *suite_codes,
    size_t suite_count,
    const uint16_t *group_codes,
    size_t group_count,
    const uint16_t *srtp_codes,
    size_t srtp_count,
    const uint8_t *cert_der,
    size_t cert_der_len,
    const uint8_t *key_scalar,
    size_t key_scalar_len,
    uint64_t now_ns,
    blood_dtls_error *err
) {
    ERR_clear_error();
    set_err(err, ERR_NONE, 0u);

    if ((role != ROLE_CLIENT && role != ROLE_SERVER) ||
        (peer_auth != AUTH_FINGERPRINT && peer_auth != AUTH_DEFERRED_FP &&
         peer_auth != AUTH_NO_CLIENT_CERT) ||
        (role == ROLE_CLIENT && peer_auth == AUTH_NO_CLIENT_CERT) ||
        (peer_auth == AUTH_FINGERPRINT && (expected_fp == NULL || expected_fp_len != 32u)) ||
        mtu < MIN_MTU || mtu > MAX_MTU ||
        initial_timeout_ms == 0u || initial_timeout_ms > 60000u ||
        (suite_count > 0u && suite_codes == NULL) || suite_count > 8u ||
        (group_count > 0u && group_codes == NULL) || group_count > 8u ||
        (srtp_count > 0u && srtp_codes == NULL) || srtp_count > 8u ||
        cert_der_len > MAX_CERT_DER ||
        (cert_der_len > 0u && cert_der == NULL)) {
        set_err(err, ERR_INVALID_CONFIG, 0u);
        ERR_clear_error();
        return NULL;
    }
    if (role == ROLE_SERVER && cert_der_len == 0u) {
        set_err(err, ERR_INVALID_CERT, 0u);
        ERR_clear_error();
        return NULL;
    }

    char cipher_buf[256];
    if (!build_cipher_list(suite_codes, suite_count, cipher_buf, sizeof(cipher_buf))) {
        set_err(err, ERR_INVALID_CONFIG, 0u);
        ERR_clear_error();
        return NULL;
    }

    int groups[8];
    size_t ngroups = 0u;
    if (group_count == 0u) {
        groups[0] = NID_X25519;
        groups[1] = NID_X9_62_prime256v1;
        ngroups = 2u;
    } else {
        for (size_t i = 0u; i < group_count; i++) {
            if (group_codes[i] == 0x001du) {
                groups[ngroups++] = NID_X25519;
            } else if (group_codes[i] == 0x0017u) {
                groups[ngroups++] = NID_X9_62_prime256v1;
            } else {
                set_err(err, ERR_INVALID_CONFIG, 0u);
                ERR_clear_error();
                return NULL;
            }
        }
    }

    char srtp_buf[256];
    if (srtp_count > 0u && !build_srtp_list(srtp_codes, srtp_count, srtp_buf, sizeof(srtp_buf))) {
        set_err(err, ERR_INVALID_CONFIG, 0u);
        ERR_clear_error();
        return NULL;
    }

    blood_dtls_conn *c = (blood_dtls_conn *)calloc(1u, sizeof(blood_dtls_conn));
    if (c == NULL) {
        set_err(err, ERR_BACKEND, 0u);
        ERR_clear_error();
        return NULL;
    }
    c->role = role;
    c->peer_auth = peer_auth;
    c->state = STATE_HANDSHAKING;
    c->require_ems = require_ems != 0u ? 1u : 0u;
    c->base_now_ns = now_ns;
    c->last_now_ns = now_ns;
    c->rx_q.mtu = mtu;
    c->tx_q.mtu = mtu;
    if (peer_auth == AUTH_FINGERPRINT) {
        memcpy(c->expected_fp, expected_fp, 32u);
        c->has_expected_fp = 1u;
    }

    sync_conn_clock(c);

    c->ctx = SSL_CTX_new(DTLS_method());
    if (c->ctx == NULL) {
        set_err(err, ERR_BACKEND, 0u);
        goto fail;
    }
    SSL_CTX_set_current_time_cb(c->ctx, dtls_time_cb);
    if (SSL_CTX_set_min_proto_version(c->ctx, DTLS1_2_VERSION) != 1 ||
        SSL_CTX_set_max_proto_version(c->ctx, DTLS1_2_VERSION) != 1) {
        set_err(err, ERR_BACKEND, 0u);
        goto fail;
    }
    SSL_CTX_set_options(c->ctx, SSL_OP_NO_TICKET | SSL_OP_NO_QUERY_MTU);
    SSL_CTX_set_session_cache_mode(c->ctx, SSL_SESS_CACHE_OFF);

    if (SSL_CTX_set_strict_cipher_list(c->ctx, cipher_buf) != 1 ||
        SSL_CTX_set1_groups(c->ctx, groups, ngroups) != 1) {
        set_err(err, ERR_INVALID_CONFIG, 0u);
        goto fail;
    }

    static const uint16_t k_sign_algs[1] = { SSL_SIGN_ECDSA_SECP256R1_SHA256 };
    static const uint16_t k_verify_algs[2] = {
        SSL_SIGN_ECDSA_SECP256R1_SHA256,
        SSL_SIGN_ECDSA_SECP384R1_SHA384
    };
    if (SSL_CTX_set_signing_algorithm_prefs(c->ctx, k_sign_algs, 1u) != 1 ||
        SSL_CTX_set_verify_algorithm_prefs(c->ctx, k_verify_algs, 2u) != 1) {
        set_err(err, ERR_BACKEND, 0u);
        goto fail;
    }

    if (srtp_count > 0u && SSL_CTX_set_srtp_profiles(c->ctx, srtp_buf) != 1) {
        set_err(err, ERR_INVALID_CONFIG, 0u);
        goto fail;
    }

    if (cert_der_len > 0u) {
        const uint8_t *p = cert_der;
        X509 *cert = d2i_X509(NULL, &p, (long)cert_der_len);
        if (cert == NULL || (size_t)(p - cert_der) != cert_der_len) {
            X509_free(cert);
            set_err(err, ERR_INVALID_CERT, 0u);
            goto fail;
        }
        EVP_PKEY *pkey = load_p256_pkey(key_scalar, key_scalar_len);
        if (pkey == NULL) {
            X509_free(cert);
            set_err(err, ERR_INVALID_KEY, 0u);
            goto fail;
        }
        int ok = SSL_CTX_use_certificate(c->ctx, cert) == 1 &&
                 SSL_CTX_use_PrivateKey(c->ctx, pkey) == 1 &&
                 SSL_CTX_check_private_key(c->ctx) == 1;
        X509_free(cert);
        EVP_PKEY_free(pkey);
        if (!ok) {
            set_err(err, ERR_INVALID_CERT, 0u);
            goto fail;
        }
    }

    if (peer_auth == AUTH_NO_CLIENT_CERT) {
        SSL_CTX_set_verify(c->ctx, SSL_VERIFY_NONE, NULL);
    } else {
        int vmode = role == ROLE_SERVER
            ? (SSL_VERIFY_PEER | SSL_VERIFY_FAIL_IF_NO_PEER_CERT)
            : SSL_VERIFY_PEER;
        SSL_CTX_set_custom_verify(c->ctx, vmode, dtls_custom_verify_cb);
    }

    c->bio_meth = make_dgram_bio_method();
    if (c->bio_meth == NULL) {
        set_err(err, ERR_BACKEND, 0u);
        goto fail;
    }
    BIO *rbio = BIO_new(c->bio_meth);
    BIO *wbio = BIO_new(c->bio_meth);
    if (rbio == NULL || wbio == NULL) {
        BIO_free(rbio);
        BIO_free(wbio);
        set_err(err, ERR_BACKEND, 0u);
        goto fail;
    }
    BIO_set_data(rbio, &c->rx_q);
    BIO_set_data(wbio, &c->tx_q);

    c->ssl = SSL_new(c->ctx);
    if (c->ssl == NULL) {
        BIO_free(rbio);
        BIO_free(wbio);
        set_err(err, ERR_BACKEND, 0u);
        goto fail;
    }
    SSL_set_bio(c->ssl, rbio, wbio); /* transfers ownership */
    if (SSL_set_app_data(c->ssl, c) != 1) {
        set_err(err, ERR_BACKEND, 0u);
        goto fail;
    }
    SSL_set_renegotiate_mode(c->ssl, ssl_renegotiate_never);
    if (SSL_set_mtu(c->ssl, (unsigned)mtu) != 1) {
        set_err(err, ERR_INVALID_CONFIG, 0u);
        goto fail;
    }
    DTLSv1_set_initial_timeout_duration(c->ssl, (unsigned)initial_timeout_ms);

    if (role == ROLE_CLIENT) {
        SSL_set_connect_state(c->ssl);
    } else {
        SSL_set_accept_state(c->ssl);
    }

    ERR_clear_error();
    return c;

fail:
    blood_dtls_conn_free(c);
    ERR_clear_error();
    return NULL;
}

int32_t blood_dtls_conn_set_expected_fp(
    blood_dtls_conn *c,
    const uint8_t *fp,
    size_t fp_len,
    blood_dtls_error *err
) {
    ERR_clear_error();
    set_err(err, ERR_NONE, 0u);
    if (c == NULL || fp == NULL || fp_len != 32u) {
        set_err(err, ERR_INVALID_CONFIG, 0u);
        ERR_clear_error();
        return STATUS_ERR;
    }
    if (c->state != STATE_HANDSHAKING || c->peer_auth != AUTH_DEFERRED_FP || c->has_expected_fp) {
        set_err(err, ERR_WRONG_STATE, 0u);
        ERR_clear_error();
        return STATUS_ERR;
    }
    memcpy(c->expected_fp, fp, 32u);
    c->has_expected_fp = 1u;
    ERR_clear_error();
    return STATUS_OK;
}

int32_t blood_dtls_conn_feed(
    blood_dtls_conn *c,
    const uint8_t *data,
    size_t len,
    uint64_t now_ns,
    blood_dtls_error *err
) {
    ERR_clear_error();
    set_err(err, ERR_NONE, 0u);
    if (c == NULL || (len > 0u && data == NULL)) {
        set_err(err, ERR_INVALID_CONFIG, 0u);
        ERR_clear_error();
        return STATUS_ERR;
    }
    if (c->state == STATE_CLOSED || c->state == STATE_FAILED) {
        set_err(err, ERR_CLOSED, 0u);
        ERR_clear_error();
        return STATUS_ERR;
    }
    if (len > MAX_DATAGRAM) {
        set_err(err, ERR_DATAGRAM_TOO_LARGE, 0u);
        ERR_clear_error();
        return STATUS_ERR;
    }
    set_conn_clock(c, now_ns);
    if (len == 0u) {
        ERR_clear_error();
        return STATUS_OK;
    }
    if (!dq_push(&c->rx_q, data, len)) {
        set_err(err, ERR_BACKEND, 0u);
        ERR_clear_error();
        return STATUS_ERR;
    }
    ERR_clear_error();
    return STATUS_OK;
}

static int fill_session_info(const blood_dtls_conn *c, blood_dtls_step_out *out) {
    const SSL_CIPHER *cipher = SSL_get_current_cipher(c->ssl);
    if (cipher == NULL) {
        return 0;
    }
    uint16_t suite = SSL_CIPHER_get_protocol_id(cipher);
    uint16_t group = SSL_get_group_id(c->ssl);
    if ((suite != 0xc02bu && suite != 0xcca9u) || (group != 0x001du && group != 0x0017u)) {
        return 0;
    }
    out->suite_code = suite;
    out->group_code = group;
    out->ems = SSL_get_extms_support(c->ssl) == 1 ? 1u : 0u;
    const SRTP_PROTECTION_PROFILE *srtp = SSL_get_selected_srtp_profile(c->ssl);
    out->srtp_code = (srtp != NULL && srtp->id <= 0xffffu) ? (uint16_t)srtp->id : 0u;
    if (c->peer_auth != AUTH_NO_CLIENT_CERT && c->has_peer_fp && c->fp_verified) {
        out->has_peer_fp = 1u;
        memcpy(out->peer_fp, c->peer_fp, 32u);
    } else {
        out->has_peer_fp = 0u;
        memset(out->peer_fp, 0, 32u);
    }
    return 1;
}

int32_t blood_dtls_conn_step(
    blood_dtls_conn *c,
    uint64_t now_ns,
    uint8_t *plain_out,
    size_t plain_cap,
    blood_dtls_step_out *out,
    blood_dtls_error *err
) {
    ERR_clear_error();
    set_err(err, ERR_NONE, 0u);
    if (out != NULL) {
        memset(out, 0, sizeof(*out));
    }
    if (c == NULL || out == NULL || (plain_cap > 0u && plain_out == NULL)) {
        set_err(err, ERR_INVALID_CONFIG, 0u);
        ERR_clear_error();
        return STATUS_ERR;
    }
    if (c->state == STATE_CLOSED || c->state == STATE_FAILED) {
        set_err(err, ERR_CLOSED, 0u);
        ERR_clear_error();
        return STATUS_ERR;
    }

    set_conn_clock(c, now_ns);

    if (c->state == STATE_HANDSHAKING) {
        int r = SSL_do_handshake(c->ssl);
        if (r == 1) {
            if (c->peer_auth != AUTH_NO_CLIENT_CERT && !c->fp_verified) {
                c->state = STATE_FAILED;
                dq_clear(&c->tx_q);
                set_err(err, ERR_FINGERPRINT_MISMATCH, 0u);
                ERR_clear_error();
                return STATUS_ERR;
            }
            if (c->require_ems && SSL_get_extms_support(c->ssl) != 1) {
                c->state = STATE_FAILED;
                dq_clear(&c->tx_q);
                set_err(err, ERR_MISSING_EMS, 0u);
                ERR_clear_error();
                return STATUS_ERR;
            }
            if (!fill_session_info(c, out)) {
                c->state = STATE_FAILED;
                dq_clear(&c->tx_q);
                set_err(err, ERR_BACKEND, 0u);
                ERR_clear_error();
                return STATUS_ERR;
            }
            c->state = STATE_CONNECTED;
            ERR_clear_error();
            return STATUS_CONNECTED;
        }
        int serr = SSL_get_error(c->ssl, r);
        if (serr == SSL_ERROR_WANT_READ ||
            serr == SSL_ERROR_WANT_WRITE ||
            serr == SSL_ERROR_WANT_CERTIFICATE_VERIFY) {
            ERR_clear_error();
            return STATUS_NEED_MORE;
        }
        c->state = STATE_FAILED;
        map_ssl_error(c, err);
        ERR_clear_error();
        return STATUS_ERR;
    }

    /* STATE_CONNECTED */
    if (c->peer_closed) {
        ERR_clear_error();
        return STATUS_NEED_MORE;
    }
    if (plain_cap == 0u || plain_cap > (size_t)INT_MAX) {
        set_err(err, ERR_INVALID_CONFIG, 0u);
        ERR_clear_error();
        return STATUS_ERR;
    }
    int n = SSL_read(c->ssl, plain_out, (int)plain_cap);
    if (n > 0) {
        out->plain_len = (uint64_t)n;
        ERR_clear_error();
        return STATUS_APP_DATA;
    }
    int serr = SSL_get_error(c->ssl, n);
    if (serr == SSL_ERROR_WANT_READ || serr == SSL_ERROR_WANT_WRITE) {
        ERR_clear_error();
        return STATUS_NEED_MORE;
    }
    if (serr == SSL_ERROR_ZERO_RETURN) {
        c->peer_closed = 1u;
        ERR_clear_error();
        return STATUS_PEER_CLOSED;
    }
    c->state = STATE_FAILED;
    map_ssl_error(c, err);
    ERR_clear_error();
    return STATUS_ERR;
}

int32_t blood_dtls_conn_send(
    blood_dtls_conn *c,
    const uint8_t *plain,
    size_t plain_len,
    uint64_t now_ns,
    blood_dtls_error *err
) {
    ERR_clear_error();
    set_err(err, ERR_NONE, 0u);
    if (c == NULL || (plain_len > 0u && plain == NULL)) {
        set_err(err, ERR_INVALID_CONFIG, 0u);
        ERR_clear_error();
        return STATUS_ERR;
    }
    if (c->state == STATE_HANDSHAKING) {
        set_err(err, ERR_WRONG_STATE, 0u);
        ERR_clear_error();
        return STATUS_ERR;
    }
    if (c->state != STATE_CONNECTED) {
        set_err(err, ERR_CLOSED, 0u);
        ERR_clear_error();
        return STATUS_ERR;
    }
    if (plain_len > MAX_PLAINTEXT) {
        set_err(err, ERR_DATAGRAM_TOO_LARGE, 0u);
        ERR_clear_error();
        return STATUS_ERR;
    }
    set_conn_clock(c, now_ns);
    if (plain_len == 0u) {
        ERR_clear_error();
        return STATUS_OK;
    }
    int n = SSL_write(c->ssl, plain, (int)plain_len);
    if (n <= 0 || (size_t)n != plain_len) {
        set_err(err, ERR_BACKEND, 0u);
        ERR_clear_error();
        return STATUS_ERR;
    }
    ERR_clear_error();
    return STATUS_OK;
}

int32_t blood_dtls_conn_pop_tx(
    blood_dtls_conn *c,
    uint8_t *out,
    size_t out_cap,
    uint64_t *out_len
) {
    ERR_clear_error();
    if (out_len != NULL) {
        *out_len = 0u;
    }
    if (c == NULL || out_len == NULL || (out_cap > 0u && out == NULL)) {
        ERR_clear_error();
        return STATUS_ERR;
    }
    dgram_node *head = c->tx_q.head;
    if (head == NULL) {
        ERR_clear_error();
        return STATUS_NEED_MORE;
    }
    *out_len = (uint64_t)head->len;
    if (head->len > out_cap) {
        ERR_clear_error();
        return STATUS_ERR_BUF_TOO_SMALL;
    }
    dgram_node *node = dq_pop(&c->tx_q);
    if (node != NULL) {
        if (node->len > 0u) {
            memcpy(out, node->data, node->len);
        }
        dq_free_node(node);
    }
    ERR_clear_error();
    return STATUS_OK;
}

int32_t blood_dtls_conn_next_timeout(
    const blood_dtls_conn *c,
    uint64_t *deadline_ns_out
) {
    ERR_clear_error();
    if (deadline_ns_out != NULL) {
        *deadline_ns_out = 0u;
    }
    if (c == NULL || deadline_ns_out == NULL ||
        (c->state != STATE_HANDSHAKING && c->state != STATE_CONNECTED)) {
        ERR_clear_error();
        return 0;
    }
    sync_conn_clock(c);
    struct timeval tv;
    memset(&tv, 0, sizeof(tv));
    if (DTLSv1_get_timeout(c->ssl, &tv) != 1) {
        ERR_clear_error();
        return 0;
    }
    uint64_t rem_ns = 0u;
    if (tv.tv_sec > 0) {
        uint64_t s = (uint64_t)tv.tv_sec;
        rem_ns = s > UINT64_MAX / NS_PER_SEC ? UINT64_MAX : s * NS_PER_SEC;
    }
    if (tv.tv_usec > 0) {
        uint64_t u = (uint64_t)tv.tv_usec;
        uint64_t uns = u > UINT64_MAX / NS_PER_USEC ? UINT64_MAX : u * NS_PER_USEC;
        rem_ns = uns > UINT64_MAX - rem_ns ? UINT64_MAX : rem_ns + uns;
    }
    *deadline_ns_out = rem_ns > UINT64_MAX - c->last_now_ns
        ? UINT64_MAX
        : c->last_now_ns + rem_ns;
    ERR_clear_error();
    return 1;
}

int32_t blood_dtls_conn_handle_timeout(
    blood_dtls_conn *c,
    uint64_t now_ns,
    blood_dtls_error *err
) {
    ERR_clear_error();
    set_err(err, ERR_NONE, 0u);
    if (c == NULL) {
        set_err(err, ERR_INVALID_CONFIG, 0u);
        ERR_clear_error();
        return STATUS_ERR;
    }
    if (c->state == STATE_CLOSED || c->state == STATE_FAILED) {
        set_err(err, ERR_CLOSED, 0u);
        ERR_clear_error();
        return STATUS_ERR;
    }
    set_conn_clock(c, now_ns);
    int r = DTLSv1_handle_timeout(c->ssl);
    if (r == 0) {
        ERR_clear_error();
        return 0;
    }
    if (r > 0) {
        ERR_clear_error();
        return 1;
    }
    int serr = SSL_get_error(c->ssl, r);
    if (serr == SSL_ERROR_WANT_WRITE) {
        set_err(err, ERR_BACKEND, 0u);
        ERR_clear_error();
        return STATUS_ERR;
    }
    c->state = STATE_FAILED;
    set_err(err, ERR_TIMEOUT, 0u);
    ERR_clear_error();
    return STATUS_ERR;
}

int32_t blood_dtls_conn_export_keying_material(
    blood_dtls_conn *c,
    const uint8_t *label,
    size_t label_len,
    const uint8_t *context,
    size_t context_len,
    uint32_t use_context,
    uint8_t *out,
    size_t out_len,
    blood_dtls_error *err
) {
    ERR_clear_error();
    set_err(err, ERR_NONE, 0u);
    if (c == NULL || (label_len > 0u && label == NULL) ||
        (context_len > 0u && context == NULL) ||
        (out_len > 0u && out == NULL)) {
        set_err(err, ERR_INVALID_CONFIG, 0u);
        ERR_clear_error();
        return STATUS_ERR;
    }
    if (c->state == STATE_HANDSHAKING) {
        set_err(err, ERR_WRONG_STATE, 0u);
        ERR_clear_error();
        return STATUS_ERR;
    }
    if (c->state != STATE_CONNECTED) {
        set_err(err, ERR_CLOSED, 0u);
        ERR_clear_error();
        return STATUS_ERR;
    }
    if (out_len == 0u) {
        ERR_clear_error();
        return STATUS_OK;
    }
    const char *lbl = label_len > 0u ? (const char *)label : "";
    const uint8_t dummy = 0u;
    const uint8_t *ctx_ptr = context_len > 0u ? context : &dummy;
    if (SSL_export_keying_material(
            c->ssl, out, out_len, lbl, label_len,
            ctx_ptr, context_len, use_context != 0u ? 1 : 0) != 1) {
        OPENSSL_cleanse(out, out_len);
        set_err(err, ERR_BACKEND, 0u);
        ERR_clear_error();
        return STATUS_ERR;
    }
    ERR_clear_error();
    return STATUS_OK;
}

int32_t blood_dtls_conn_shutdown(blood_dtls_conn *c, uint64_t now_ns) {
    ERR_clear_error();
    if (c == NULL || c->state != STATE_CONNECTED) {
        ERR_clear_error();
        return 0;
    }
    set_conn_clock(c, now_ns);
    int r = SSL_shutdown(c->ssl);
    c->state = STATE_CLOSED;
    ERR_clear_error();
    return r >= 0 ? 1 : 0;
}
