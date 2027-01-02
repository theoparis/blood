/* Windows Credential Manager backend for `pkg/ui/desktop` (pure C23 Win32, `advapi32`).
 *
 * Stores generic credentials (`CRED_TYPE_GENERIC`, `CRED_PERSIST_LOCAL_MACHINE`) with no
 * in-memory plaintext cache. Because Win32 compares `TargetName` case-insensitively, each
 * `(svc, acct)` pair is encoded as `blood:v1:<hex(svc)>:<hex(acct)>` over validated UTF-8
 * bytes (at most 1,034 ASCII `WCHAR`s + NUL, injective and case-sensitive). `Comment` and
 * `UserName` carry only the validated `svc` and `acct` strings (clamped on a UTF-16
 * codepoint boundary to Win32's field limits), never secret bytes.
 */
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif

#include <windows.h>
#include <wincred.h>
#include <limits.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "../cred_abi.h"

/* `blood:v1:` (9) + hex(svc) (<= 512) + `:` (1) + hex(acct) (<= 512) + NUL (1). */
#define BLOOD_UI_CRED_WIN_TARGET_CAP (9u + 2u * BLOOD_UI_CRED_MAX_KEY_BYTES + 1u + 2u * BLOOD_UI_CRED_MAX_KEY_BYTES + 1u)
/* Each valid UTF-8 byte produces at most one UTF-16 code unit (4-byte -> 2 WCHARs). */
#define BLOOD_UI_CRED_WIN_KEY_WCAP   (BLOOD_UI_CRED_MAX_KEY_BYTES + 1u)

static_assert(BLOOD_UI_CRED_MAX_KEY_BYTES <= (uint64_t)INT_MAX, "key byte cap fits int");
static_assert(BLOOD_UI_CRED_WIN_TARGET_CAP <= (size_t)CRED_MAX_GENERIC_TARGET_NAME_LENGTH,
              "encoded TargetName fits CRED_MAX_GENERIC_TARGET_NAME_LENGTH");
static_assert(CRED_MAX_CREDENTIAL_BLOB_SIZE == 2560,
              "Win32 blob cap matches documented 2,560-byte limit");
static_assert((uint64_t)CRED_MAX_CREDENTIAL_BLOB_SIZE <= (uint64_t)BLOOD_UI_CRED_MAX_SECRET_BYTES,
              "Win32 blob cap does not exceed BLOOD_UI_CRED_MAX_SECRET_BYTES");
static_assert(CRED_MAX_STRING_LENGTH >= 2, "CRED_MAX_STRING_LENGTH holds at least 1 WCHAR + NUL");
static_assert(CRED_MAX_USERNAME_LENGTH >= 2, "CRED_MAX_USERNAME_LENGTH holds at least 1 WCHAR + NUL");

/* Validates a non-empty, NUL-free, strict UTF-8 key and converts it to NUL-terminated UTF-16. */
static bool cred_win_key_to_wide(
    const uint8_t *ptr, uint64_t len,
    WCHAR out[BLOOD_UI_CRED_WIN_KEY_WCAP],
    size_t *out_wlen
) {
    if (ptr == NULL || len == 0u || len > (uint64_t)BLOOD_UI_CRED_MAX_KEY_BYTES) {
        return false;
    }
    if (memchr(ptr, 0, (size_t)len) != NULL) {
        return false;
    }
    int n = MultiByteToWideChar(
        CP_UTF8, MB_ERR_INVALID_CHARS,
        (LPCCH)ptr, (int)len,
        out, (int)BLOOD_UI_CRED_MAX_KEY_BYTES
    );
    if (n <= 0 || (size_t)n > (size_t)BLOOD_UI_CRED_MAX_KEY_BYTES) {
        return false;
    }
    out[n] = L'\0';
    if (out_wlen != NULL) {
        *out_wlen = (size_t)n;
    }
    return true;
}

/* Clamps a NUL-terminated UTF-16 string in place to at most `max_units` code units (excluding
 * NUL), dropping a trailing unpaired high surrogate so the result stays valid UTF-16. */
static void cred_win_clamp_utf16(WCHAR *buf, size_t wlen, size_t max_units) {
    if (wlen <= max_units) {
        return;
    }
    size_t n = max_units;
    if (n > 0u && (uint32_t)buf[n - 1u] >= 0xD800u && (uint32_t)buf[n - 1u] <= 0xDBFFu) {
        n -= 1u;
    }
    buf[n] = L'\0';
}

static size_t cred_win_append_hex(WCHAR *dst, size_t pos, const uint8_t *src, size_t len) {
    static const WCHAR hex[] = L"0123456789abcdef";
    for (size_t i = 0u; i < len; i++) {
        dst[pos++] = hex[(src[i] >> 4) & 0x0Fu];
        dst[pos++] = hex[src[i] & 0x0Fu];
    }
    return pos;
}

static void cred_win_format_target(
    const uint8_t *svc, size_t svc_len,
    const uint8_t *acct, size_t acct_len,
    WCHAR out[BLOOD_UI_CRED_WIN_TARGET_CAP]
) {
    static const WCHAR prefix[] = L"blood:v1:";
    size_t pos = (sizeof(prefix) / sizeof(prefix[0])) - 1u;
    memcpy(out, prefix, pos * sizeof(WCHAR));
    pos = cred_win_append_hex(out, pos, svc, svc_len);
    out[pos++] = L':';
    pos = cred_win_append_hex(out, pos, acct, acct_len);
    out[pos] = L'\0';
}

static int32_t cred_win_map_error(DWORD err) {
    switch (err) {
        case ERROR_NOT_FOUND:
            return BLOOD_UI_CRED_ERR_NOT_FOUND;
        case ERROR_ACCESS_DENIED:
        case ERROR_PRIVILEGE_NOT_HELD:
        case ERROR_LOGON_FAILURE:
        case ERROR_CANCELLED:
            return BLOOD_UI_CRED_ERR_ACCESS_DENIED;
        case ERROR_NO_SUCH_LOGON_SESSION:
            return BLOOD_UI_CRED_ERR_UNSUPPORTED;
        case ERROR_INVALID_PARAMETER:
        case ERROR_BAD_USERNAME:
            return BLOOD_UI_CRED_ERR_INVALID_KEY;
        default:
            return BLOOD_UI_CRED_ERR_FAILED;
    }
}

static void cred_win_free_credential(PCREDENTIALW cred) {
    if (cred == NULL) {
        return;
    }
    if (cred->CredentialBlob != NULL && cred->CredentialBlobSize > 0u) {
        SecureZeroMemory(cred->CredentialBlob, (size_t)cred->CredentialBlobSize);
    }
    CredFree(cred);
}

int32_t blood_ui_desktop_cred_get(
    const uint8_t *svc, uint64_t svc_len,
    const uint8_t *acct, uint64_t acct_len,
    uint8_t *out, uint64_t out_cap,
    uint64_t *out_len
) {
    if (out_len == NULL) {
        return BLOOD_UI_CRED_ERR_FAILED;
    }
    *out_len = 0u;

    WCHAR svc_w[BLOOD_UI_CRED_WIN_KEY_WCAP];
    WCHAR acct_w[BLOOD_UI_CRED_WIN_KEY_WCAP];
    if (!cred_win_key_to_wide(svc, svc_len, svc_w, NULL) ||
        !cred_win_key_to_wide(acct, acct_len, acct_w, NULL)) {
        return BLOOD_UI_CRED_ERR_INVALID_KEY;
    }

    WCHAR target[BLOOD_UI_CRED_WIN_TARGET_CAP];
    cred_win_format_target(svc, (size_t)svc_len, acct, (size_t)acct_len, target);

    PCREDENTIALW cred = NULL;
    if (!CredReadW(target, CRED_TYPE_GENERIC, 0u, &cred)) {
        DWORD err = GetLastError();
        cred_win_free_credential(cred);
        return cred_win_map_error(err);
    }
    if (cred == NULL) {
        return BLOOD_UI_CRED_ERR_FAILED;
    }

    uint64_t len = (uint64_t)cred->CredentialBlobSize;
    if (len == 0u || len > (uint64_t)BLOOD_UI_CRED_MAX_SECRET_BYTES || cred->CredentialBlob == NULL) {
        cred_win_free_credential(cred);
        return BLOOD_UI_CRED_ERR_FAILED;
    }

    *out_len = len;
    if (out == NULL || out_cap < len) {
        cred_win_free_credential(cred);
        return BLOOD_UI_CRED_ERR_BUFFER_TOO_SMALL;
    }

    memcpy(out, cred->CredentialBlob, (size_t)len);
    cred_win_free_credential(cred);
    return BLOOD_UI_CRED_OK;
}

int32_t blood_ui_desktop_cred_set(
    const uint8_t *svc, uint64_t svc_len,
    const uint8_t *acct, uint64_t acct_len,
    const uint8_t *secret, uint64_t secret_len
) {
    WCHAR svc_w[BLOOD_UI_CRED_WIN_KEY_WCAP];
    WCHAR acct_w[BLOOD_UI_CRED_WIN_KEY_WCAP];
    size_t svc_wlen = 0u;
    size_t acct_wlen = 0u;
    if (!cred_win_key_to_wide(svc, svc_len, svc_w, &svc_wlen) ||
        !cred_win_key_to_wide(acct, acct_len, acct_w, &acct_wlen)) {
        return BLOOD_UI_CRED_ERR_INVALID_KEY;
    }
    if (secret == NULL || secret_len == 0u ||
        secret_len > (uint64_t)BLOOD_UI_CRED_MAX_SECRET_BYTES ||
        secret_len > (uint64_t)CRED_MAX_CREDENTIAL_BLOB_SIZE) {
        return BLOOD_UI_CRED_ERR_INVALID_SECRET;
    }

    cred_win_clamp_utf16(svc_w, svc_wlen, (size_t)CRED_MAX_STRING_LENGTH - 1u);
    cred_win_clamp_utf16(acct_w, acct_wlen, (size_t)CRED_MAX_USERNAME_LENGTH - 1u);

    WCHAR target[BLOOD_UI_CRED_WIN_TARGET_CAP];
    cred_win_format_target(svc, (size_t)svc_len, acct, (size_t)acct_len, target);

    /* Borrow the caller's secret buffer for the synchronous CredWriteW call to avoid a
     * second plaintext copy. */
    CREDENTIALW cred = { 0 };
    cred.Type = CRED_TYPE_GENERIC;
    cred.TargetName = target;
    cred.Comment = svc_w;
    cred.CredentialBlobSize = (DWORD)secret_len;
    cred.CredentialBlob = (LPBYTE)(uintptr_t)secret;
    cred.Persist = CRED_PERSIST_LOCAL_MACHINE;
    cred.UserName = acct_w;

    BOOL ok = CredWriteW(&cred, 0u);
    DWORD err = ok ? 0u : GetLastError();
    SecureZeroMemory(&cred, sizeof(cred));
    return ok ? BLOOD_UI_CRED_OK : cred_win_map_error(err);
}

int32_t blood_ui_desktop_cred_delete(
    const uint8_t *svc, uint64_t svc_len,
    const uint8_t *acct, uint64_t acct_len
) {
    WCHAR svc_w[BLOOD_UI_CRED_WIN_KEY_WCAP];
    WCHAR acct_w[BLOOD_UI_CRED_WIN_KEY_WCAP];
    if (!cred_win_key_to_wide(svc, svc_len, svc_w, NULL) ||
        !cred_win_key_to_wide(acct, acct_len, acct_w, NULL)) {
        return BLOOD_UI_CRED_ERR_INVALID_KEY;
    }

    WCHAR target[BLOOD_UI_CRED_WIN_TARGET_CAP];
    cred_win_format_target(svc, (size_t)svc_len, acct, (size_t)acct_len, target);

    if (!CredDeleteW(target, CRED_TYPE_GENERIC, 0u)) {
        return cred_win_map_error(GetLastError());
    }
    return BLOOD_UI_CRED_OK;
}
