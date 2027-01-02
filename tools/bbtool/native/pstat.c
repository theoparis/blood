/*
 * pstat: steal-proof Linux perf_event_open wrapper (user-space only, exclude_kernel|exclude_hv).
 * Usage: pstat [--json] [--runs N] [--warmup W] [--quiet-child] -- <cmd> [args...]
 * Counts instructions:u, cycles:u, branches:u, branch-misses:u (with inherit=1 for child trees),
 * plus wall_ns, user_us, sys_us, maxrss_kb, and host /proc/stat steal_ticks delta.
 */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <linux/perf_event.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/resource.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

static int open_hw(pid_t pid, uint64_t cfg, int group_fd) {
    struct perf_event_attr pe;
    memset(&pe, 0, sizeof(pe));
    pe.type = PERF_TYPE_HARDWARE;
    pe.size = sizeof(pe);
    pe.config = cfg;
    pe.disabled = (group_fd < 0) ? 1 : 0;
    pe.exclude_kernel = 1;
    pe.exclude_hv = 1;
    pe.inherit = 1;
    pe.enable_on_exec = (group_fd < 0) ? 1 : 0;
    pe.read_format = PERF_FORMAT_TOTAL_TIME_ENABLED | PERF_FORMAT_TOTAL_TIME_RUNNING;
    return (int)syscall(SYS_perf_event_open, &pe, pid, -1, group_fd, 0);
}

struct pval { uint64_t val, enabled, running; };

static int read_pval(int fd, uint64_t *out, int *muxed) {
    if (fd < 0) return 0;
    struct pval p = {0, 0, 0};
    if (read(fd, &p, sizeof(p)) != (ssize_t)sizeof(p)) return 0;
    if (p.running == 0) return 0;
    if (p.enabled != p.running) {
        *muxed = 1;
        __uint128_t scaled = (__uint128_t)p.val * p.enabled / p.running;
        *out = (uint64_t)scaled;
    } else {
        *out = p.val;
    }
    return 1;
}

static uint64_t read_steal(void) {
    FILE *f = fopen("/proc/stat", "r");
    if (!f) return 0;
    char buf[512];
    uint64_t st = 0;
    if (fgets(buf, sizeof(buf), f)) {
        unsigned long long u, n, s, id, io, irq, sirq, steal = 0;
        if (sscanf(buf, "cpu %llu %llu %llu %llu %llu %llu %llu %llu",
                   &u, &n, &s, &id, &io, &irq, &sirq, &steal) >= 8) {
            st = (uint64_t)steal;
        }
    }
    fclose(f);
    return st;
}

static uint64_t now_ns(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ULL + (uint64_t)ts.tv_nsec;
}

static int cmp_u64(const void *a, const void *b) {
    uint64_t x = *(const uint64_t *)a, y = *(const uint64_t *)b;
    return (x > y) - (x < y);
}

static int parse_count(const char *s, int min_val, int *out) {
    if (!s || s[0] < '0' || s[0] > '9') return 0;
    errno = 0;
    char *end = NULL;
    long v = strtol(s, &end, 10);
    if (errno != 0 || !end || *end != '\0' || v < min_val || v > INT_MAX) return 0;
    *out = (int)v;
    return 1;
}

int main(int argc, char **argv) {
    int runs = 1, warmup = 0, quiet = 0, json = 1, want_br = 0, bad_arg = 0;
    int i = 1;
    while (i < argc) {
        if (strcmp(argv[i], "--") == 0) { i++; break; }
        else if (strcmp(argv[i], "--json") == 0) { json = 1; i++; }
        else if (strcmp(argv[i], "--text") == 0) { json = 0; i++; }
        else if (strcmp(argv[i], "--quiet-child") == 0) { quiet = 1; i++; }
        else if (strcmp(argv[i], "--branches") == 0) { want_br = 1; i++; }
        else if (strcmp(argv[i], "--runs") == 0) {
            if (i + 1 >= argc || !parse_count(argv[i+1], 1, &runs)) { bad_arg = 1; break; }
            i += 2;
        }
        else if (strcmp(argv[i], "--warmup") == 0) {
            if (i + 1 >= argc || !parse_count(argv[i+1], 0, &warmup)) { bad_arg = 1; break; }
            i += 2;
        }
        else if (argv[i][0] == '-') { bad_arg = 1; break; }
        else break;
    }
    if (bad_arg || i >= argc || runs < 1 || warmup < 0) {
        fprintf(stderr, "usage: pstat [--runs N] [--warmup W] [--quiet-child] -- cmd [args...]\n");
        return 2;
    }
    char **cmd = &argv[i];
    uint64_t *ins = calloc((size_t)runs, sizeof(uint64_t));
    uint64_t *cyc = calloc((size_t)runs, sizeof(uint64_t));
    uint64_t *br  = calloc((size_t)runs, sizeof(uint64_t));
    uint64_t *brm = calloc((size_t)runs, sizeof(uint64_t));
    uint64_t *wal = calloc((size_t)runs, sizeof(uint64_t));
    uint64_t *rss = calloc((size_t)runs, sizeof(uint64_t));
    if (!ins || !cyc || !br || !brm || !wal || !rss) {
        fprintf(stderr, "pstat: out of memory\n");
        free(ins); free(cyc); free(br); free(brm); free(wal); free(rss);
        return 2;
    }
    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = SIG_DFL;
    sigemptyset(&sa.sa_mask);
    if (sigaction(SIGCHLD, &sa, NULL) != 0) {
        perror("sigaction");
        return 2;
    }
    int ok_ins = 1, ok_cyc = 1, ok_br = 1, ok_brm = 1, any_mux = 0, last_rc = 0;
    int n_done = 0;
    uint64_t total_steal = 0;

    for (int r = -warmup; r < runs; r++) {
        int pfd[2];
        if (pipe2(pfd, O_CLOEXEC) != 0) { perror("pipe2"); return 2; }
        uint64_t st0 = read_steal();
        pid_t pid = fork();
        if (pid < 0) { perror("fork"); return 2; }
        if (pid == 0) {
            close(pfd[1]);
            char ch;
            if (read(pfd[0], &ch, 1) != 1) _exit(126);
            close(pfd[0]);
            if (quiet) {
                int dn = open("/dev/null", O_WRONLY);
                if (dn >= 0) { dup2(dn, 1); dup2(dn, 2); close(dn); }
            }
            execvp(cmd[0], cmd);
            _exit(127);
        }
        close(pfd[0]);
        int fd_i = open_hw(pid, PERF_COUNT_HW_INSTRUCTIONS, -1);
        int fd_c = open_hw(pid, PERF_COUNT_HW_CPU_CYCLES, -1);
        int fd_b = want_br ? open_hw(pid, PERF_COUNT_HW_BRANCH_INSTRUCTIONS, -1) : -1;
        int fd_m = want_br ? open_hw(pid, PERF_COUNT_HW_BRANCH_MISSES, -1) : -1;
        uint64_t t0 = now_ns();
        char go = 1;
        if (write(pfd[1], &go, 1) != 1) { perror("write"); return 2; }
        close(pfd[1]);
        int status = 0;
        struct rusage ru;
        memset(&ru, 0, sizeof(ru));
        pid_t w;
        do {
            w = wait4(pid, &status, 0, &ru);
        } while (w < 0 && errno == EINTR);
        if (w != pid) {
            if (w < 0) perror("wait4");
            else fprintf(stderr, "pstat: wait4 returned %ld for pid %ld\n", (long)w, (long)pid);
            return 2;
        }
        uint64_t t1 = now_ns();
        uint64_t st1 = read_steal();
        int rc;
        if (WIFEXITED(status)) rc = WEXITSTATUS(status);
        else if (WIFSIGNALED(status)) rc = 128 + WTERMSIG(status);
        else {
            fprintf(stderr, "pstat: unexpected wait status %d\n", status);
            return 2;
        }
        if (r >= 0) {
            last_rc = rc;
            int r_mux = 0;
            uint64_t ri = 0, rc_v = 0, rb = 0, rbm = 0;
            int ri_ok = read_pval(fd_i, &ri, &r_mux);
            int rc_ok = read_pval(fd_c, &rc_v, &r_mux);
            int rb_ok = read_pval(fd_b, &rb, &r_mux);
            int rbm_ok = read_pval(fd_m, &rbm, &r_mux);
            if (rc == 0 || n_done == 0) {
                total_steal += (st1 >= st0) ? (st1 - st0) : 0;
                wal[n_done] = t1 - t0;
                rss[n_done] = (uint64_t)ru.ru_maxrss;
                ins[n_done] = ri;
                cyc[n_done] = rc_v;
                br[n_done]  = rb;
                brm[n_done] = rbm;
                if (r_mux) any_mux = 1;
                if (!ri_ok)  ok_ins = 0;
                if (!rc_ok)  ok_cyc = 0;
                if (!rb_ok)  ok_br = 0;
                if (!rbm_ok) ok_brm = 0;
                if (rc == 0) n_done++;
            }
        }
        if (fd_i >= 0) close(fd_i);
        if (fd_c >= 0) close(fd_c);
        if (fd_b >= 0) close(fd_b);
        if (fd_m >= 0) close(fd_m);
        if (rc != 0 && r >= 0) break;
    }

    int n_stat = (n_done > 0) ? n_done : 1;
    qsort(ins, (size_t)n_stat, sizeof(uint64_t), cmp_u64);
    qsort(cyc, (size_t)n_stat, sizeof(uint64_t), cmp_u64);
    qsort(br,  (size_t)n_stat, sizeof(uint64_t), cmp_u64);
    qsort(brm, (size_t)n_stat, sizeof(uint64_t), cmp_u64);
    qsort(wal, (size_t)n_stat, sizeof(uint64_t), cmp_u64);
    qsort(rss, (size_t)n_stat, sizeof(uint64_t), cmp_u64);
    int mid = n_stat / 2;
    if (json) {
        printf("{\"rc\":%d,\"runs\":%d,\"muxed\":%s", last_rc, n_done, any_mux ? "true" : "false");
        if (ok_ins) printf(",\"insns\":%llu,\"insns_min\":%llu,\"insns_max\":%llu",
            (unsigned long long)ins[mid], (unsigned long long)ins[0], (unsigned long long)ins[n_stat-1]);
        else printf(",\"insns\":null");
        if (ok_cyc) printf(",\"cycles\":%llu,\"cycles_min\":%llu,\"cycles_max\":%llu",
            (unsigned long long)cyc[mid], (unsigned long long)cyc[0], (unsigned long long)cyc[n_stat-1]);
        else printf(",\"cycles\":null");
        if (ok_br)  printf(",\"branches\":%llu", (unsigned long long)br[mid]);
        else printf(",\"branches\":null");
        if (ok_brm) printf(",\"branch_misses\":%llu", (unsigned long long)brm[mid]);
        else printf(",\"branch_misses\":null");
        printf(",\"wall_ns\":%llu,\"maxrss_kb\":%llu,\"steal_ticks\":%llu}\n",
            (unsigned long long)wal[mid], (unsigned long long)rss[mid], (unsigned long long)total_steal);
    } else {
        printf("rc=%d insns=%llu cycles=%llu wall_ms=%.3f rss_kb=%llu steal=%llu\n",
            last_rc, (unsigned long long)ins[mid], (unsigned long long)cyc[mid],
            (double)wal[mid] / 1e6, (unsigned long long)rss[mid], (unsigned long long)total_steal);
    }
    return last_rc;
}
