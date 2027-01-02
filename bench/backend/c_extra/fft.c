#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    double re;
    double im;
} Complex;

static uint64_t splitmix64(uint64_t *state) {
    uint64_t z = (*state += 0x9E3779B97F4A7C15ULL);
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
    return z ^ (z >> 31);
}

/* Deterministic sine/cosine for small angle theta in [0, 0.1] using Taylor series. */
static void sincos_small(double theta, double *s_out, double *c_out) {
    double t2 = theta * theta;
    double s = theta;
    double c = 1.0;
    double term_s = theta;
    double term_c = 1.0;
    for (int k = 1; k <= 10; k++) {
        term_c = -term_c * t2 / (double)((2 * k - 1) * (2 * k));
        c += term_c;
        term_s = -term_s * t2 / (double)((2 * k) * (2 * k + 1));
        s += term_s;
    }
    *s_out = s;
    *c_out = c;
}

static void make_twiddles(Complex *tw, uint64_t n) {
    double theta = 6.283185307179586476925286766559 / (double)n;
    double s0, c0;
    sincos_small(theta, &s0, &c0);
    Complex w = { c0, s0 };
    tw[0].re = 1.0;
    tw[0].im = 0.0;
    for (uint64_t k = 1; k < n / 2u; k++) {
        double pr = tw[k - 1u].re;
        double pi = tw[k - 1u].im;
        tw[k].re = pr * w.re - pi * w.im;
        tw[k].im = pr * w.im + pi * w.re;
    }
}

static void fft(Complex *a, const Complex *tw, uint64_t n, int inverse) {
    uint64_t j = 0;
    for (uint64_t i = 1; i < n; i++) {
        uint64_t bit = n >> 1;
        while (j & bit) {
            j ^= bit;
            bit >>= 1;
        }
        j ^= bit;
        if (i < j) {
            Complex t = a[i];
            a[i] = a[j];
            a[j] = t;
        }
    }
    for (uint64_t len = 2; len <= n; len <<= 1) {
        uint64_t half = len >> 1;
        uint64_t step = n / len;
        for (uint64_t i = 0; i < n; i += len) {
            for (uint64_t k = 0; k < half; k++) {
                Complex w = tw[k * step];
                if (inverse) {
                    w.im = -w.im;
                }
                Complex u = a[i + k];
                Complex t = a[i + k + half];
                double vr = t.re * w.re - t.im * w.im;
                double vi = t.re * w.im + t.im * w.re;
                a[i + k].re = u.re + vr;
                a[i + k].im = u.im + vi;
                a[i + k + half].re = u.re - vr;
                a[i + k + half].im = u.im - vi;
            }
        }
    }
    if (inverse) {
        double inv_n = 1.0 / (double)n;
        for (uint64_t i = 0; i < n; i++) {
            a[i].re *= inv_n;
            a[i].im *= inv_n;
        }
    }
}

int main(int argc, char **argv) {
    int small = (argc > 1 && strcmp(argv[1], "small") == 0);
    const uint64_t n = 1024u;
    uint64_t iters = small ? 80u : 6400u;
    Complex *a = (Complex *)malloc((size_t)n * sizeof(Complex));
    Complex *tw = (Complex *)malloc((size_t)(n / 2u) * sizeof(Complex));
    if (!a || !tw) {
        free(a);
        free(tw);
        return 1;
    }
    make_twiddles(tw, n);
    uint64_t seed = 0x123456789ABCDEF0ULL;
    for (uint64_t i = 0; i < n; i++) {
        uint64_t r = splitmix64(&seed);
        a[i].re = ((double)(r & 0xFFFFu) - 32768.0) / 4096.0;
        a[i].im = 0.0;
    }
    for (uint64_t it = 0; it < iters; it++) {
        fft(a, tw, n, 0);
        fft(a, tw, n, 1);
    }
    uint64_t hash = 14695981039346656037ULL;
    for (uint64_t i = 0; i < n; i++) {
        uint64_t rb = 0, ib = 0;
        memcpy(&rb, &a[i].re, sizeof(rb));
        memcpy(&ib, &a[i].im, sizeof(ib));
        hash ^= rb;
        hash *= 1099511628211ULL;
        hash ^= ib;
        hash *= 1099511628211ULL;
    }
    free(a);
    free(tw);
    printf("%016llx\n", (unsigned long long)hash);
    return 0;
}
