#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    const uint8_t *p;
    const uint8_t *end;
    uint64_t nodes;
    uint64_t strings;
    uint64_t numbers;
    uint64_t max_depth;
    uint64_t str_bytes;
} Parser;

static void skip_ws(Parser *ps) {
    while (ps->p < ps->end) {
        uint8_t c = *ps->p;
        if (c == ' ' || c == '\t' || c == '\n' || c == '\r') {
            ps->p++;
        } else {
            break;
        }
    }
}

static int parse_value(Parser *ps, uint64_t depth);

static int parse_string(Parser *ps) {
    if (ps->p >= ps->end || *ps->p != '"') {
        return 0;
    }
    ps->p++;
    ps->strings++;
    while (ps->p < ps->end) {
        uint8_t c = *ps->p++;
        ps->str_bytes++;
        if (c == '"') {
            return 1;
        }
        if (c == '\\') {
            if (ps->p >= ps->end) {
                return 0;
            }
            uint8_t e = *ps->p++;
            ps->str_bytes++;
            if (e == 'u') {
                if (ps->end - ps->p < 4) {
                    return 0;
                }
                for (int i = 0; i < 4; i++) {
                    uint8_t h = *ps->p++;
                    int ok = (h >= '0' && h <= '9') || (h >= 'a' && h <= 'f') || (h >= 'A' && h <= 'F');
                    if (!ok) {
                        return 0;
                    }
                }
            } else if (e != '"' && e != '\\' && e != '/' && e != 'b' &&
                       e != 'f' && e != 'n' && e != 'r' && e != 't') {
                return 0;
            }
        } else if (c < 0x20u) {
            return 0;
        }
    }
    return 0;
}

static int parse_number(Parser *ps) {
    if (ps->p < ps->end && *ps->p == '-') {
        ps->p++;
    }
    if (ps->p >= ps->end) {
        return 0;
    }
    if (*ps->p == '0') {
        ps->p++;
    } else if (*ps->p >= '1' && *ps->p <= '9') {
        ps->p++;
        while (ps->p < ps->end && *ps->p >= '0' && *ps->p <= '9') {
            ps->p++;
        }
    } else {
        return 0;
    }
    if (ps->p < ps->end && *ps->p == '.') {
        ps->p++;
        if (ps->p >= ps->end || *ps->p < '0' || *ps->p > '9') {
            return 0;
        }
        while (ps->p < ps->end && *ps->p >= '0' && *ps->p <= '9') {
            ps->p++;
        }
    }
    if (ps->p < ps->end && (*ps->p == 'e' || *ps->p == 'E')) {
        ps->p++;
        if (ps->p < ps->end && (*ps->p == '+' || *ps->p == '-')) {
            ps->p++;
        }
        if (ps->p >= ps->end || *ps->p < '0' || *ps->p > '9') {
            return 0;
        }
        while (ps->p < ps->end && *ps->p >= '0' && *ps->p <= '9') {
            ps->p++;
        }
    }
    ps->numbers++;
    return 1;
}

static int parse_literal(Parser *ps, const char *lit) {
    size_t len = strlen(lit);
    if ((size_t)(ps->end - ps->p) < len) {
        return 0;
    }
    if (memcmp(ps->p, lit, len) != 0) {
        return 0;
    }
    ps->p += len;
    return 1;
}

static int parse_array(Parser *ps, uint64_t depth) {
    ps->p++;
    skip_ws(ps);
    if (ps->p < ps->end && *ps->p == ']') {
        ps->p++;
        return 1;
    }
    for (;;) {
        if (!parse_value(ps, depth + 1u)) {
            return 0;
        }
        skip_ws(ps);
        if (ps->p >= ps->end) {
            return 0;
        }
        if (*ps->p == ',') {
            ps->p++;
            skip_ws(ps);
            continue;
        }
        if (*ps->p == ']') {
            ps->p++;
            return 1;
        }
        return 0;
    }
}

static int parse_object(Parser *ps, uint64_t depth) {
    ps->p++;
    skip_ws(ps);
    if (ps->p < ps->end && *ps->p == '}') {
        ps->p++;
        return 1;
    }
    for (;;) {
        if (!parse_string(ps)) {
            return 0;
        }
        skip_ws(ps);
        if (ps->p >= ps->end || *ps->p != ':') {
            return 0;
        }
        ps->p++;
        skip_ws(ps);
        if (!parse_value(ps, depth + 1u)) {
            return 0;
        }
        skip_ws(ps);
        if (ps->p >= ps->end) {
            return 0;
        }
        if (*ps->p == ',') {
            ps->p++;
            skip_ws(ps);
            continue;
        }
        if (*ps->p == '}') {
            ps->p++;
            return 1;
        }
        return 0;
    }
}

static int parse_value(Parser *ps, uint64_t depth) {
    skip_ws(ps);
    if (ps->p >= ps->end) {
        return 0;
    }
    ps->nodes++;
    if (depth > ps->max_depth) {
        ps->max_depth = depth;
    }
    uint8_t c = *ps->p;
    if (c == '{') {
        return parse_object(ps, depth);
    }
    if (c == '[') {
        return parse_array(ps, depth);
    }
    if (c == '"') {
        return parse_string(ps);
    }
    if (c == 't') {
        return parse_literal(ps, "true");
    }
    if (c == 'f') {
        return parse_literal(ps, "false");
    }
    if (c == 'n') {
        return parse_literal(ps, "null");
    }
    return parse_number(ps);
}

typedef struct {
    char *data;
    size_t len;
    size_t cap;
} Builder;

static void b_append(Builder *b, const char *s) {
    size_t l = strlen(s);
    if (b->len + l >= b->cap) {
        return;
    }
    memcpy(b->data + b->len, s, l);
    b->len += l;
    b->data[b->len] = 0;
}

static void b_int(Builder *b, uint64_t v) {
    char tmp[32];
    int n = 0;
    if (v == 0) {
        tmp[n++] = '0';
    } else {
        while (v > 0 && n < 31) {
            tmp[n++] = (char)('0' + (v % 10u));
            v /= 10u;
        }
    }
    for (int i = 0; i < n; i++) {
        if (b->len + 1u >= b->cap) {
            return;
        }
        b->data[b->len++] = tmp[n - 1 - i];
    }
    b->data[b->len] = 0;
}

int main(int argc, char **argv) {
    int small = (argc > 1 && strcmp(argv[1], "small") == 0);
    uint64_t target = small ? (8u * 1024u) : (64u * 1024u);
    uint64_t reps = small ? 4u : 760u;
    Builder b;
    b.cap = (size_t)target * 2u + 1024u;
    b.len = 0;
    b.data = (char *)malloc(b.cap);
    if (!b.data) {
        return 1;
    }
    b_append(&b, "{\"meta\":{\"version\":3,\"tags\":[\"alpha\",\"beta\",\"gamma\"]},\"items\":[");
    uint64_t seed = 0xA5A5A5A55A5A5A5AULL;
    uint64_t idx = 0;
    while (b.len + 256u < target) {
        seed = seed * 6364136223846793005ULL + 1442695040888963407ULL;
        uint64_t r = seed >> 11;
        if (idx > 0) {
            b_append(&b, ",");
        }
        b_append(&b, "{\"id\":");
        b_int(&b, idx);
        b_append(&b, ",\"name\":\"item-");
        b_int(&b, r % 100000u);
        b_append(&b, "\",\"ok\":");
        b_append(&b, ((r & 1u) != 0u) ? "true" : "false");
        b_append(&b, ",\"score\":");
        b_int(&b, r % 1000u);
        b_append(&b, ".");
        b_int(&b, (r >> 10) % 1000u);
        b_append(&b, ",\"vals\":[");
        for (int k = 0; k < 4; k++) {
            seed = seed * 6364136223846793005ULL + 1442695040888963407ULL;
            if (k > 0) {
                b_append(&b, ",");
            }
            uint64_t v = (seed >> 17) % 997u;
            if (k == 2) {
                b_append(&b, "-");
                b_int(&b, v);
            } else if (k == 3) {
                b_append(&b, "null");
            } else {
                b_int(&b, v);
            }
        }
        b_append(&b, "]}");
        idx++;
    }
    b_append(&b, "]}");

    uint64_t hash = 14695981039346656037ULL;
    for (uint64_t rep = 0; rep < reps; rep++) {
        Parser ps = { (const uint8_t *)b.data, (const uint8_t *)b.data + b.len,
                      0, 0, 0, 0, 0 };
        int ok = parse_value(&ps, 1);
        skip_ws(&ps);
        if (!ok || ps.p != ps.end) {
            hash ^= 0xDEADBEEFULL;
        }
        hash ^= ps.nodes;
        hash *= 1099511628211ULL;
        hash ^= ps.strings;
        hash *= 1099511628211ULL;
        hash ^= ps.numbers;
        hash *= 1099511628211ULL;
        hash ^= ps.max_depth;
        hash *= 1099511628211ULL;
        hash ^= ps.str_bytes;
        hash *= 1099511628211ULL;
    }
    free(b.data);
    printf("%016llx\n", (unsigned long long)hash);
    return 0;
}
