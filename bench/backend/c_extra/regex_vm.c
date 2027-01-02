#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef enum {
    OP_CHAR = 0,
    OP_NCHAR = 1,
    OP_RANGE = 2,
    OP_SPLIT = 3,
    OP_JMP = 4,
    OP_MATCH = 5
} Op;

typedef struct {
    uint8_t op;
    uint8_t lo;
    uint8_t hi;
    uint8_t aux;
} Inst;

static const Inst pat1[] = {
    { OP_CHAR, 'a', 0, 0 },
    { OP_SPLIT, 2, 7, 0 },
    { OP_SPLIT, 3, 5, 0 },
    { OP_CHAR, 'b', 0, 0 },
    { OP_JMP, 1, 0, 0 },
    { OP_CHAR, 'c', 0, 0 },
    { OP_JMP, 1, 0, 0 },
    { OP_CHAR, 'd', 0, 0 },
    { OP_MATCH, 0, 0, 0 }
};

static const Inst pat2[] = {
    { OP_RANGE, 'a', 'c', 0 },
    { OP_SPLIT, 0, 2, 0 },
    { OP_SPLIT, 3, 5, 0 },
    { OP_RANGE, '0', '9', 0 },
    { OP_JMP, 2, 0, 0 },
    { OP_CHAR, 'z', 0, 0 },
    { OP_MATCH, 0, 0, 0 }
};

static const Inst pat3[] = {
    { OP_SPLIT, 1, 8, 0 },
    { OP_SPLIT, 2, 5, 0 },
    { OP_CHAR, 'a', 0, 0 },
    { OP_CHAR, 'b', 0, 0 },
    { OP_JMP, 0, 0, 0 },
    { OP_CHAR, 'c', 0, 0 },
    { OP_CHAR, 'd', 0, 0 },
    { OP_JMP, 0, 0, 0 },
    { OP_CHAR, 'e', 0, 0 },
    { OP_CHAR, 'f', 0, 0 },
    { OP_MATCH, 0, 0, 0 }
};

static const Inst pat4[] = {
    { OP_CHAR, 'x', 0, 0 },
    { OP_SPLIT, 2, 4, 0 },
    { OP_NCHAR, 'x', 0, 0 },
    { OP_JMP, 1, 0, 0 },
    { OP_CHAR, 'y', 0, 0 },
    { OP_MATCH, 0, 0, 0 }
};

typedef struct {
    const Inst *prog;
    uint16_t nstates;
} Program;

static void add_closure(const Inst *prog, uint8_t *visited, uint32_t stamp,
                        uint8_t *list, uint16_t *count, uint16_t pc) {
    uint8_t stack[64];
    uint16_t sp = 0;
    stack[sp++] = (uint8_t)pc;
    while (sp > 0) {
        uint16_t p = stack[--sp];
        if (visited[p] == stamp) {
            continue;
        }
        visited[p] = (uint8_t)stamp;
        const Inst *in = &prog[p];
        if (in->op == OP_SPLIT) {
            stack[sp++] = in->hi;
            stack[sp++] = in->lo;
        } else if (in->op == OP_JMP) {
            stack[sp++] = in->lo;
        } else {
            list[(*count)++] = (uint8_t)p;
        }
    }
}

static uint64_t run_program(const Program *pg, uint8_t *visited, const uint8_t *text, size_t len) {
    memset(visited, 0, pg->nstates);
    uint8_t buf0[64];
    uint8_t buf1[64];
    uint8_t *cur = buf0;
    uint8_t *nxt = buf1;
    uint16_t ncur = 0;
    uint16_t nnxt = 0;
    uint32_t stamp = 1;
    add_closure(pg->prog, visited, stamp, cur, &ncur, 0);
    uint64_t matches = 0;
    for (size_t i = 0; i <= len; i++) {
        int matched = 0;
        for (uint16_t k = 0; k < ncur; k++) {
            if (pg->prog[cur[k]].op == OP_MATCH) {
                matched = 1;
                break;
            }
        }
        if (matched) {
            matches++;
        }
        if (i == len) {
            break;
        }
        uint8_t c = text[i];
        stamp++;
        nnxt = 0;
        for (uint16_t k = 0; k < ncur; k++) {
            uint16_t p = cur[k];
            const Inst *in = &pg->prog[p];
            int take = 0;
            if (in->op == OP_CHAR) {
                take = (c == in->lo);
            } else if (in->op == OP_RANGE) {
                take = (c >= in->lo && c <= in->hi);
            } else if (in->op == OP_NCHAR) {
                take = (c != in->lo);
            }
            if (take) {
                add_closure(pg->prog, visited, stamp, nxt, &nnxt, (uint16_t)(p + 1u));
            }
        }
        uint8_t *tmp = cur;
        cur = nxt;
        nxt = tmp;
        ncur = nnxt;
        if (ncur == 0) {
            stamp++;
            add_closure(pg->prog, visited, stamp, cur, &ncur, 0);
        }
    }
    return matches;
}

int main(int argc, char **argv) {
    int small = (argc > 1 && strcmp(argv[1], "small") == 0);
    size_t len = small ? 4096u : 32768u;
    uint64_t reps = small ? 4u : 72u;
    uint8_t *text = (uint8_t *)malloc(len);
    if (!text) {
        return 1;
    }
    const char *alpha = "aabbccddeeffaabbccddxyz0123aabbccddeeffxy";
    size_t alen = strlen(alpha);
    uint64_t seed = 0x13579BDF2468ACE0ULL;
    for (size_t i = 0; i < len; i++) {
        seed = seed * 6364136223846793005ULL + 1442695040888963407ULL;
        text[i] = (uint8_t)alpha[(seed >> 33) % alen];
    }
    Program progs[4] = {
        { pat1, (uint16_t)(sizeof(pat1) / sizeof(pat1[0])) },
        { pat2, (uint16_t)(sizeof(pat2) / sizeof(pat2[0])) },
        { pat3, (uint16_t)(sizeof(pat3) / sizeof(pat3[0])) },
        { pat4, (uint16_t)(sizeof(pat4) / sizeof(pat4[0])) }
    };
    uint8_t visited[64];
    uint64_t hash = 14695981039346656037ULL;
    for (uint64_t rep = 0; rep < reps; rep++) {
        for (int pi = 0; pi < 4; pi++) {
            uint64_t m = run_program(&progs[pi], visited, text, len);
            hash ^= m + (uint64_t)pi * 131u;
            hash *= 1099511628211ULL;
        }
        text[(size_t)rep % len] ^= 1u;
    }
    free(text);
    printf("%016llx\n", (unsigned long long)hash);
    return 0;
}
