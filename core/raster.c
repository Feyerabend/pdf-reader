/* Paths, matrices and an anti-aliased scanline rasteriser.
 *
 * Filling accumulates coverage on SUB sub-scanlines per pixel row, with exact
 * horizontal coverage at span ends. Strokes are filled as a union of convex
 * pieces using the non-zero rule. */
#include "internal.h"
#include <math.h>

#define SUB 5
#define PI 3.14159265358979323846

const Mat mat_id = { 1, 0, 0, 1, 0, 0 };

Mat mat_mul(Mat m, Mat n) {
    Mat r = { m.a * n.a + m.b * n.c, m.a * n.b + m.b * n.d,
              m.c * n.a + m.d * n.c, m.c * n.b + m.d * n.d,
              m.e * n.a + m.f * n.c + n.e, m.e * n.b + m.f * n.d + n.f };
    return r;
}
int mat_inv(Mat m, Mat *o) {
    double det = m.a * m.d - m.b * m.c;
    if (!(fabs(det) > 1e-14)) return 0;
    Mat r = { m.d / det, -m.b / det, -m.c / det, m.a / det,
              (m.c * m.f - m.d * m.e) / det, (m.b * m.e - m.a * m.f) / det };
    *o = r;
    return 1;
}
void mat_pt(Mat m, double x, double y, double *ox, double *oy) {
    *ox = m.a * x + m.c * y + m.e;
    *oy = m.b * x + m.d * y + m.f;
}

/* ---- paths ----------------------------------------------------------- */

void path_add(Path *p, int op, double x, double y) {
    if (p->n == p->cap) { p->cap = p->cap ? p->cap * 2 : 32; p->p = xrealloc(p->p, p->cap * sizeof *p->p); }
    PathPt q = { (uint8_t)op, (float)x, (float)y };
    p->p[p->n++] = q;
}
void path_curve(Path *p, double x1, double y1, double x2, double y2, double x3, double y3) {
    path_add(p, 'C', x1, y1); path_add(p, 'C', x2, y2); path_add(p, 'C', x3, y3);
}
void path_quad(Path *p, double x0, double y0, double x1, double y1, double x2, double y2) {
    path_curve(p, x0 + 2 * (x1 - x0) / 3, y0 + 2 * (y1 - y0) / 3,
                  x2 + 2 * (x1 - x2) / 3, y2 + 2 * (y1 - y2) / 3, x2, y2);
}
void path_append(Path *dst, const Path *src, Mat m) {
    for (int i = 0; i < src->n; i++) {
        double x, y;
        mat_pt(m, src->p[i].x, src->p[i].y, &x, &y);
        path_add(dst, src->p[i].op, x, y);
    }
}
void path_free(Path *p) { free(p->p); memset(p, 0, sizeof *p); }

/* ---- edges ----------------------------------------------------------- */

typedef struct { double x0, y0, x1, y1; int dir; } Edge;
typedef struct { Edge *e; int n, cap; double minx, miny, maxx, maxy; } Edges;

static double clampd(double v) { return v != v ? 0 : v < -1e7 ? -1e7 : v > 1e7 ? 1e7 : v; }

static void edge(Edges *s, double x0, double y0, double x1, double y1) {
    x0 = clampd(x0); y0 = clampd(y0); x1 = clampd(x1); y1 = clampd(y1);
    double lx = x0 < x1 ? x0 : x1, hx = x0 < x1 ? x1 : x0, ly = y0 < y1 ? y0 : y1, hy = y0 < y1 ? y1 : y0;
    if (lx < s->minx) s->minx = lx;
    if (hx > s->maxx) s->maxx = hx;
    if (ly < s->miny) s->miny = ly;
    if (hy > s->maxy) s->maxy = hy;
    if (y0 == y1) return;
    if (s->n == s->cap) { s->cap = s->cap ? s->cap * 2 : 128; s->e = xrealloc(s->e, s->cap * sizeof *s->e); }
    Edge e = y0 < y1 ? (Edge){ x0, y0, x1, y1, 1 } : (Edge){ x1, y1, x0, y0, -1 };
    s->e[s->n++] = e;
}

typedef struct { double x, y; } Pt;
typedef struct { Pt *p; int n, cap; int closed; } Poly;
typedef void (*PolyFn)(void *ctx, Poly *poly);

static void poly_add(Poly *q, double x, double y) {
    if (q->n == q->cap) { q->cap = q->cap ? q->cap * 2 : 64; q->p = xrealloc(q->p, q->cap * sizeof *q->p); }
    q->p[q->n].x = x; q->p[q->n++].y = y;
}
/* Flattens in device space and hands each subpath to fn. */
static void flatten(const Path *p, Mat m, PolyFn fn, void *ctx) {
    Poly q = {0};
    double sx = 0, sy = 0;
    for (int i = 0; i < p->n; i++) {
        double x, y;
        mat_pt(m, p->p[i].x, p->p[i].y, &x, &y);
        switch (p->p[i].op) {
        case 'M':
            if (q.n) fn(ctx, &q);
            q.n = 0; q.closed = 0; sx = x; sy = y;
            poly_add(&q, x, y);
            break;
        case 'L':
            if (!q.n) poly_add(&q, sx, sy);
            poly_add(&q, x, y);
            break;
        case 'C': {
            if (i + 2 >= p->n) break;
            if (!q.n) poly_add(&q, sx, sy);
            double x0 = q.p[q.n - 1].x, y0 = q.p[q.n - 1].y, x2, y2, x3, y3;
            mat_pt(m, p->p[i + 1].x, p->p[i + 1].y, &x2, &y2);
            mat_pt(m, p->p[i + 2].x, p->p[i + 2].y, &x3, &y3);
            i += 2;
            double d1 = hypot(x0 - 2 * x + x2, y0 - 2 * y + y2), d2 = hypot(x - 2 * x2 + x3, y - 2 * y2 + y3);
            double dd = d1 > d2 ? d1 : d2, k = ceil(sqrt(dd * 0.75 / 0.1));
            int n = !(k > 1) ? 1 : k > 200 ? 200 : (int)k;
            for (int j = 1; j <= n; j++) {
                double t = (double)j / n, u = 1 - t;
                double a = u * u * u, b = 3 * u * u * t, c = 3 * u * t * t, d = t * t * t;
                poly_add(&q, a * x0 + b * x + c * x2 + d * x3, a * y0 + b * y + c * y2 + d * y3);
            }
            break;
        }
        case 'Z':
            if (q.n) { q.closed = 1; fn(ctx, &q); }
            q.n = 0; q.closed = 0;
            break;
        }
    }
    if (q.n) fn(ctx, &q);
    free(q.p);
}
static void fill_poly(void *ctx, Poly *q) {
    for (int i = 0; i < q->n; i++) {
        Pt a = q->p[i], b = q->p[(i + 1) % q->n];
        edge(ctx, a.x, a.y, b.x, b.y);
    }
}

/* ---- scan conversion ------------------------------------------------- */

static int edge_cmp(const void *a, const void *b) {
    double p = ((const Edge *)a)->y0, q = ((const Edge *)b)->y0;
    return p < q ? -1 : p > q;
}
typedef struct { double x; int dir; } Cross;

static void span(float *acc, int w, double x0, double x1) {
    if (x0 < 0) x0 = 0;
    if (x1 > w) x1 = w;
    if (x1 <= x0) return;
    int a = (int)x0, b = (int)x1;
    /* acc is a difference array: coverage is its running sum. */
    if (a == b) { acc[a] += (float)(x1 - x0); acc[a + 1] -= (float)(x1 - x0); return; }
    float l = (float)(a + 1 - x0), r = (float)(x1 - b);
    acc[a] += l; acc[a + 1] += 1 - l;
    acc[b] -= 1 - r; acc[b + 1] -= r;
}
static Mask *scan(Edges *s, int evenodd, IRect clip) {
    if (!s->n || !(s->maxx >= s->minx)) return NULL;
    IRect r = { (int)floor(s->minx), (int)floor(s->miny), (int)ceil(s->maxx) + 1, (int)ceil(s->maxy) + 1 };
    if (r.x0 < clip.x0) r.x0 = clip.x0;
    if (r.y0 < clip.y0) r.y0 = clip.y0;
    if (r.x1 > clip.x1) r.x1 = clip.x1;
    if (r.y1 > clip.y1) r.y1 = clip.y1;
    if (r.x0 >= r.x1 || r.y0 >= r.y1) return NULL;
    int w = r.x1 - r.x0, h = r.y1 - r.y0;
    Mask *m = xmalloc(sizeof *m);
    m->r = r;
    m->px = xcalloc((size_t)w * h, 1);
    float *acc = xcalloc(w + 2, sizeof *acc);
    int *active = xmalloc(s->n * sizeof *active), na = 0, next = 0;
    Cross *cr = xmalloc(s->n * sizeof *cr);
    qsort(s->e, s->n, sizeof *s->e, edge_cmp);
    for (int y = 0; y < h; y++) {
        int any = 0;
        for (int k = 0; k < SUB; k++) {
            double sy = r.y0 + y + (k + 0.5) / SUB;
            while (next < s->n && s->e[next].y0 <= sy) active[na++] = next++;
            int nc = 0, keep = 0;
            for (int i = 0; i < na; i++) {
                Edge *e = &s->e[active[i]];
                if (e->y1 <= sy) continue;
                active[keep++] = active[i];
                Cross c = { e->x0 + (sy - e->y0) * (e->x1 - e->x0) / (e->y1 - e->y0) - r.x0, e->dir };
                int j = nc++;
                while (j && cr[j - 1].x > c.x) { cr[j] = cr[j - 1]; j--; }
                cr[j] = c;
            }
            na = keep;
            int wind = 0;
            for (int i = 0; i + 1 < nc; i++) {
                wind += evenodd ? 1 : cr[i].dir;
                if (evenodd ? wind & 1 : wind) { span(acc, w, cr[i].x, cr[i + 1].x); any = 1; }
            }
        }
        if (!any) continue;
        float sum = 0;
        uint8_t *row = m->px + (size_t)y * w;
        for (int x = 0; x < w; x++) {
            sum += acc[x];
            float v = sum * (255.0f / SUB) + 0.5f;
            row[x] = v <= 0 ? 0 : v >= 255 ? 255 : (uint8_t)v;
        }
        memset(acc, 0, (w + 2) * sizeof *acc);
    }
    free(acc); free(active); free(cr);
    return m;
}
static Edges edges_new(void) { Edges s = { NULL, 0, 0, 1e30, 1e30, -1e30, -1e30 }; return s; }

Mask *mask_fill(const Path *p, Mat m, int evenodd, IRect clip) {
    Edges s = edges_new();
    flatten(p, m, fill_poly, &s);
    /* Give degenerate (zero-area) shapes a visible hairline. */
    if (s.maxx >= s.minx && (s.maxx - s.minx < 0.01 || s.maxy - s.miny < 0.01)) {
        double x0 = s.minx, x1 = s.maxx, y0 = s.miny, y1 = s.maxy;
        if (x1 - x0 < 1) x1 = x0 + 1;
        if (y1 - y0 < 1) y1 = y0 + 1;
        s.n = 0;
        edge(&s, x1, y0, x1, y1); edge(&s, x0, y1, x0, y0);
        evenodd = 0;
    }
    Mask *r = scan(&s, evenodd, clip);
    free(s.e);
    return r;
}
void mask_free(Mask *m) { if (m) { free(m->px); free(m); } }

/* ---- stroking -------------------------------------------------------- */

typedef struct {
    Edges *s; const Stroke *st;
    double hw;          /* half width in user space */
    Mat fwd, inv;       /* linear part: user -> device and back */
    int steps;          /* segments in a full round join */
} Pen;

/* Adds a convex polygon, given in device space, always wound the same way. */
static void convex(Pen *p, const Pt *q, int n) {
    double area = 0;
    for (int i = 0; i < n; i++) { Pt a = q[i], b = q[(i + 1) % n]; area += a.x * b.y - b.x * a.y; }
    for (int i = 0; i < n; i++) {
        Pt a = q[i], b = q[(i + 1) % n];
        if (area >= 0) edge(p->s, a.x, a.y, b.x, b.y); else edge(p->s, b.x, b.y, a.x, a.y);
    }
}
static Pt lin(Mat m, double x, double y) { Pt r = { m.a * x + m.c * y, m.b * x + m.d * y }; return r; }
static Pt off(Pt o, Mat m, double x, double y) { Pt d = lin(m, x, y); d.x += o.x; d.y += o.y; return d; }

static void round_at(Pen *p, Pt o) {
    Pt q[64];
    for (int i = 0; i < p->steps; i++) {
        double t = 2 * PI * i / p->steps;
        q[i] = off(o, p->fwd, p->hw * cos(t), p->hw * sin(t));
    }
    convex(p, q, p->steps);
}
/* Unit direction in user space of a device-space segment. */
static int direction(Pen *p, Pt a, Pt b, Pt *u) {
    Pt d = lin(p->inv, b.x - a.x, b.y - a.y);
    double l = hypot(d.x, d.y);
    if (l < 1e-9) return 0;
    u->x = d.x / l; u->y = d.y / l;
    return 1;
}
static void join(Pen *p, Pt o, Pt u, Pt v) {
    double cross = u.x * v.y - u.y * v.x, dot = u.x * v.x + u.y * v.y, w = p->hw;
    if (fabs(cross) < 1e-6 && dot > 0) return;
    if (p->st->join == 1) { round_at(p, o); return; }
    double s = cross > 0 ? 1 : -1;            /* the outer side is opposite the turn */
    Pt a = { s * u.y * w, -s * u.x * w }, b = { s * v.y * w, -s * v.x * w };
    Pt q[4] = { o, off(o, p->fwd, a.x, a.y), off(o, p->fwd, b.x, b.y) };
    double half = sqrt((1 + dot) / 2);        /* cos of half the turn = sin(phi/2) */
    if (p->st->join == 0 && half > 1e-6 && 1 / half <= p->st->miter) {
        double mx = a.x + b.x, my = a.y + b.y, l = hypot(mx, my);
        q[3] = q[2];
        q[2] = off(o, p->fwd, mx / l * w / half, my / l * w / half);
        convex(p, q, 4);
    } else convex(p, q, 3);
}
static void segment(Pen *p, Pt a, Pt b, Pt u, int cap0, int cap1) {
    double w = p->hw, nx = -u.y * w, ny = u.x * w;
    double e0 = cap0 == 2 ? w : 0, e1 = cap1 == 2 ? w : 0;
    Pt q[4] = { off(a, p->fwd, nx - u.x * e0, ny - u.y * e0), off(b, p->fwd, nx + u.x * e1, ny + u.y * e1),
                off(b, p->fwd, -nx + u.x * e1, -ny + u.y * e1), off(a, p->fwd, -nx - u.x * e0, -ny - u.y * e0) };
    convex(p, q, 4);
    if (cap0 == 1) round_at(p, a);
    if (cap1 == 1) round_at(p, b);
}
static void stroke_run(Pen *p, const Pt *in, int n, int closed) {
    Pt *q = xmalloc((n + 1) * sizeof *q), *u = xmalloc((n + 1) * sizeof *u);
    int k = 0, cap = p->st->cap;
    for (int i = 0; i < n; i++) {
        Pt d;
        if (k && !direction(p, q[k - 1], in[i], &d)) continue;
        q[k++] = in[i];
    }
    if (closed && k > 1) { Pt d; if (!direction(p, q[k - 1], q[0], &d)) k--; }
    if (k == 1) {
        Pt ux = { 1, 0 };
        if (cap == 1) round_at(p, q[0]);
        else if (cap == 2) segment(p, q[0], q[0], ux, 2, 2);
    } else if (k > 1) {
        int segs = closed && k > 2 ? k : k - 1, ring = segs == k;
        for (int i = 0; i < segs; i++) if (!direction(p, q[i], q[(i + 1) % k], &u[i])) u[i] = (Pt){ 1, 0 };
        for (int i = 0; i < segs; i++) {
            segment(p, q[i], q[(i + 1) % k], u[i], !ring && i == 0 ? cap : 0, !ring && i == segs - 1 ? cap : 0);
            if (i) join(p, q[i], u[i - 1], u[i]);
        }
        if (ring) join(p, q[0], u[segs - 1], u[0]);
    }
    free(q); free(u);
}
static void stroke_poly(void *ctx, Poly *q) {
    Pen *p = ctx;
    const Stroke *s = p->st;
    double total = 0;
    for (int i = 0; i < s->ndash; i++) total += s->dash[i];
    if (!s->ndash || !(total > 1e-6)) { stroke_run(p, q->p, q->n, q->closed); return; }
    int idx = 0, on = 1;
    double ph = fmod(s->phase < 0 ? 0 : s->phase, total * 2);
    while (ph >= s->dash[idx] ) { ph -= s->dash[idx]; idx = (idx + 1) % s->ndash; on = !on; }
    double left = s->dash[idx] - ph;
    Poly run = {0};
    int n = q->n + (q->closed ? 1 : 0), budget = 100000;
    if (on) poly_add(&run, q->p[0].x, q->p[0].y);
    for (int i = 1; i < n; i++) {
        Pt a = q->p[i - 1], b = q->p[i % q->n], d = lin(p->inv, b.x - a.x, b.y - a.y);
        double len = hypot(d.x, d.y), pos = 0;
        while (len - pos > left && --budget > 0) {
            pos += left;
            double t = pos / len, x = a.x + (b.x - a.x) * t, y = a.y + (b.y - a.y) * t;
            if (on) { poly_add(&run, x, y); stroke_run(p, run.p, run.n, 0); run.n = 0; }
            else { run.n = 0; poly_add(&run, x, y); }
            on = !on;
            idx = (idx + 1) % s->ndash;
            left = s->dash[idx];
        }
        left -= len - pos;
        if (on) poly_add(&run, b.x, b.y);
    }
    if (on && run.n > 1) stroke_run(p, run.p, run.n, 0);
    free(run.p);
}
Mask *mask_stroke(const Path *path, Mat m, const Stroke *st, IRect clip) {
    Edges s = edges_new();
    Pen p = { &s, st, st->width / 2, m, mat_id, 0 };
    p.fwd.e = p.fwd.f = 0;
    double scale = sqrt(fabs(m.a * m.d - m.b * m.c));
    if (!mat_inv(p.fwd, &p.inv)) return NULL;
    if (p.hw * scale < 0.5) p.hw = 0.5 / scale;           /* never thinner than a pixel */
    double k = PI / acos(1 - 0.1 / (p.hw * scale + 0.1));
    p.steps = k < 8 ? 8 : k > 64 ? 64 : (int)k;
    flatten(path, m, stroke_poly, &p);
    Mask *r = scan(&s, 0, clip);
    free(s.e);
    return r;
}
