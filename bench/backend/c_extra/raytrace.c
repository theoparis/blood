#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

typedef struct {
    double x, y, z;
} Vec3;

typedef struct {
    Vec3 c;
    double r;
    Vec3 col;
} Sphere;

typedef struct {
    Vec3 origin;
} Scene;

static Vec3 v_add(Vec3 a, Vec3 b) {
    Vec3 r = { a.x + b.x, a.y + b.y, a.z + b.z };
    return r;
}

static Vec3 v_sub(Vec3 a, Vec3 b) {
    Vec3 r = { a.x - b.x, a.y - b.y, a.z - b.z };
    return r;
}

static Vec3 v_mul(Vec3 a, double s) {
    Vec3 r = { a.x * s, a.y * s, a.z * s };
    return r;
}

static double v_dot(Vec3 a, Vec3 b) {
    return a.x * b.x + a.y * b.y + a.z * b.z;
}

static Vec3 v_norm(Vec3 a) {
    double d = sqrt(v_dot(a, a));
    if (d > 0.0) {
        return v_mul(a, 1.0 / d);
    }
    Vec3 z = { 0.0, 0.0, 0.0 };
    return z;
}

static const Sphere spheres[6] = {
    { { -1.25, 0.0, 4.2 }, 0.9, { 0.90, 0.22, 0.20 } },
    { { 1.30, -0.10, 4.9 }, 0.8, { 0.20, 0.78, 0.30 } },
    { { 0.15, 0.35, 3.4 }, 0.48, { 0.20, 0.32, 0.90 } },
    { { 1.85, 0.55, 6.7 }, 1.0, { 0.90, 0.80, 0.22 } },
    { { -1.70, 0.20, 7.2 }, 1.0, { 0.72, 0.20, 0.82 } },
    { { 0.00, -0.25, 5.9 }, 0.65, { 0.20, 0.80, 0.80 } }
};

static double hit_sphere(Vec3 ro, Vec3 rd, const Sphere *s) {
    Vec3 oc = v_sub(ro, s->c);
    double b = v_dot(oc, rd);
    double c = v_dot(oc, oc) - s->r * s->r;
    double disc = b * b - c;
    if (disc < 0.0) {
        return -1.0;
    }
    double sq = sqrt(disc);
    double t = -b - sq;
    if (t <= 1e-6) {
        t = -b + sq;
    }
    if (t <= 1e-6) {
        return -1.0;
    }
    return t;
}

static int hit_scene(Vec3 ro, Vec3 rd, double *t_out, Vec3 *n_out, Vec3 *c_out) {
    double best_t = 1e30;
    int hit = 0;
    Vec3 best_n = { 0.0, 0.0, 0.0 };
    Vec3 best_c = { 0.0, 0.0, 0.0 };
    for (int i = 0; i < 6; i++) {
        double t = hit_sphere(ro, rd, &spheres[i]);
        if (t > 0.0 && t < best_t) {
            best_t = t;
            Vec3 p = v_add(ro, v_mul(rd, t));
            best_n = v_norm(v_sub(p, spheres[i].c));
            best_c = spheres[i].col;
            hit = 1;
        }
    }
    if (rd.y > -1e-12 && rd.y < 1e-12) {
        /* parallel to plane */
    } else {
        double t = (-1.0 - ro.y) / rd.y;
        if (t > 1e-6 && t < best_t) {
            best_t = t;
            Vec3 p = v_add(ro, v_mul(rd, t));
            int ix = (int)(p.x * 2.0 + 1000.0) & 1;
            int iz = (int)(p.z * 2.0 + 1000.0) & 1;
            if ((ix ^ iz) == 0) {
                best_c.x = 0.78; best_c.y = 0.78; best_c.z = 0.80;
            } else {
                best_c.x = 0.14; best_c.y = 0.15; best_c.z = 0.19;
            }
            best_n.x = 0.0; best_n.y = 1.0; best_n.z = 0.0;
            hit = 1;
        }
    }
    if (!hit) {
        return 0;
    }
    *t_out = best_t;
    *n_out = best_n;
    *c_out = best_c;
    return 1;
}

static int occluded(Vec3 ro, Vec3 rd, double tmax) {
    for (int i = 0; i < 6; i++) {
        double t = hit_sphere(ro, rd, &spheres[i]);
        if (t > 0.0 && t < tmax) {
            return 1;
        }
    }
    return 0;
}

static Vec3 trace(Vec3 ro, Vec3 rd, Vec3 light, int depth) {
    double t = 0.0;
    Vec3 n = { 0.0, 0.0, 0.0 };
    Vec3 base = { 0.0, 0.0, 0.0 };
    if (!hit_scene(ro, rd, &t, &n, &base)) {
        Vec3 bg = { 0.05, 0.06, 0.09 };
        return bg;
    }
    Vec3 p = v_add(ro, v_mul(rd, t));
    Vec3 ldir = v_sub(light, p);
    double ldist = sqrt(v_dot(ldir, ldir));
    Vec3 ln = v_norm(ldir);
    double ndl = v_dot(n, ln);
    if (ndl < 0.0) {
        ndl = 0.0;
    }
    Vec3 shadow_origin = v_add(p, v_mul(n, 1e-4));
    int shadowed = occluded(shadow_origin, ln, ldist - 1e-4);
    double shade = shadowed ? 0.12 : (0.12 + 0.88 * ndl);
    Vec3 col = v_mul(base, shade);
    if (depth > 0) {
        double dn = v_dot(rd, n);
        Vec3 rdir = v_sub(rd, v_mul(n, 2.0 * dn));
        Vec3 rcol = trace(shadow_origin, v_norm(rdir), light, depth - 1);
        col.x = col.x * 0.78 + rcol.x * 0.22;
        col.y = col.y * 0.78 + rcol.y * 0.22;
        col.z = col.z * 0.78 + rcol.z * 0.22;
    }
    return col;
}

static uint8_t quantize(double v) {
    if (v <= 0.0) {
        return 0;
    }
    if (v >= 1.0) {
        return 255;
    }
    int iv = (int)(v * 255.0 + 0.5);
    if (iv < 0) {
        iv = 0;
    }
    if (iv > 255) {
        iv = 255;
    }
    return (uint8_t)iv;
}

int main(int argc, char **argv) {
    int small = (argc > 1 && strcmp(argv[1], "small") == 0);
    int w = small ? 64 : 256;
    int h = small ? 64 : 256;
    int frames = small ? 1 : 24;
    Scene scene;
    scene.origin.x = 0.0;
    scene.origin.y = 1.1;
    scene.origin.z = -1.5;
    uint64_t hash = 14695981039346656037ULL;
    for (int f = 0; f < frames; f++) {
        Vec3 light = { -3.0 + 0.55 * (double)f, 5.0 - 0.35 * (double)f, 1.5 };
        for (int y = 0; y < h; y++) {
            for (int x = 0; x < w; x++) {
                double sx = (2.0 * ((double)x + 0.5) / (double)w - 1.0) * 0.62;
                double sy = (1.0 - 2.0 * ((double)y + 0.5) / (double)h) * 0.62;
                Vec3 rd = { sx, sy, 1.0 };
                Vec3 col = trace(scene.origin, v_norm(rd), light, 2);
                uint8_t r = quantize(col.x);
                uint8_t g = quantize(col.y);
                uint8_t b = quantize(col.z);
                hash ^= r;
                hash *= 1099511628211ULL;
                hash ^= g;
                hash *= 1099511628211ULL;
                hash ^= b;
                hash *= 1099511628211ULL;
            }
        }
    }
    printf("%016llx\n", (unsigned long long)hash);
    return 0;
}
