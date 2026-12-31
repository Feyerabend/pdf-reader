/* Content stream interpreter, compositing and the public interface. */
#include "pdf.h"
#include "internal.h"
#include "pdffont.h"
#include "color.h"
#include "image.h"
#include <math.h>

int doc_load(Doc *d);

/* ---- types ----------------------------------------------------------- */

typedef struct { IRect r; uint8_t *px; } Layer;              /* premultiplied RGBA */
typedef struct { int ref; Mask *m; int outside; } RMask;
typedef struct { CSpace *cs; double c[32]; uint8_t rgb[3]; Obj *pat; } Color;

typedef struct {
    Mat ctm;
    IRect box;                 /* clip bounds */
    RMask *clip, *soft;
    Color fill, stroke;
    double fa, sa;
    int blend;
    Stroke st; double dash[32];
    Font *font; double size, charsp, wordsp, hscale, leading, rise; int mode;
} GS;

enum { SRC_SOLID, SRC_SHADE, SRC_TILE, SRC_NONE };
typedef struct Src Src;
struct Src {
    int kind; uint8_t rgb[3];
    Obj *key; Mat base; uint8_t keyrgb[3]; Src *next;        /* cache */
    Mat inv;                                                 /* device -> pattern */
    /* shading */
    int type, ext0, ext1, ncomp; double co[6], t0, t1; Func *fn; CSpace *cs;
    uint8_t lut[257][3]; int haslut;
    int hasbg; uint8_t bg[3]; int hasbox; double bx[4]; Mat fninv;
    /* tile, or mesh drawn in device space */
    Layer cell; double xs, ys, sx, sy, ox, oy;
};

typedef struct { uint32_t code; double x, y, x1, y1, h; float b[4]; } TChar;

typedef struct {
    Doc *d;
    Arena ar;
    Layer *layer;              /* NULL when only collecting text */
    GS gs, *stack; int nstack, cap;
    Mat base;
    Src *srcs;
    struct { Obj *key; Image *im; int kind, fx, fy; } img[64]; int nimg; size_t imgbytes;
    struct { Obj *key; CSpace *cs; } csc[64]; int ncsc;
    TChar *tc; int ntc, captc; int collect;
    int depth, nocolor;
} Interp;

typedef struct { Path p; double x, y, sx, sy; int pendclip; Mat tm, tlm; Path textclip; int clipping; } Run;

static void run(Interp *I, const uint8_t *p, size_t n, Obj *res);

/* ---- small helpers --------------------------------------------------- */

static IRect isect(IRect a, IRect b) {
    IRect r = { a.x0 > b.x0 ? a.x0 : b.x0, a.y0 > b.y0 ? a.y0 : b.y0, a.x1 < b.x1 ? a.x1 : b.x1, a.y1 < b.y1 ? a.y1 : b.y1 };
    if (r.x1 < r.x0) r.x1 = r.x0;
    if (r.y1 < r.y0) r.y1 = r.y0;
    return r;
}
static int empty(IRect r) { return r.x1 <= r.x0 || r.y1 <= r.y0; }
static int clampi(double v) { return v != v ? 0 : v < -1e8 ? -100000000 : v > 1e8 ? 100000000 : (int)v; }
static IRect bounds(Mat m, double x0, double y0, double x1, double y1) {
    double px[4] = { x0, x1, x1, x0 }, py[4] = { y0, y0, y1, y1 }, a = 1e30, b = 1e30, c = -1e30, d = -1e30;
    for (int i = 0; i < 4; i++) {
        double x, y; mat_pt(m, px[i], py[i], &x, &y);
        if (x < a) a = x;
        if (x > c) c = x;
        if (y < b) b = y;
        if (y > d) d = y;
    }
    return (IRect){ clampi(floor(a + 0.01)), clampi(floor(b + 0.01)), clampi(ceil(c - 0.01)), clampi(ceil(d - 0.01)) };
}
static RMask *rm_new(Mask *m, int outside) { RMask *r = xmalloc(sizeof *r); *r = (RMask){ 1, m, outside }; return r; }
static RMask *rm_ref(RMask *r) { if (r) r->ref++; return r; }
static void rm_drop(RMask *r) { if (r && !--r->ref) { mask_free(r->m); free(r); } }
static int rm_at(const RMask *r, int x, int y) {
    const Mask *m = r->m;
    if (!m || x < m->r.x0 || y < m->r.y0 || x >= m->r.x1 || y >= m->r.y1) return r->outside;
    return m->px[(size_t)(y - m->r.y0) * (size_t)(m->r.x1 - m->r.x0) + (size_t)(x - m->r.x0)];
}
static Mat to_mat(Doc *d, Obj *o) {
    if (o->t != T_ARR || o->n < 6) return mat_id;
    double v[6];
    for (int i = 0; i < 6; i++) v[i] = num(arr_get(d, o, i), 0);
    return (Mat){ v[0], v[1], v[2], v[3], v[4], v[5] };
}
static int to_rect(Doc *d, Obj *o, double r[4]) {
    if (o->t != T_ARR || o->n < 4) return 0;
    double v[4];
    for (int i = 0; i < 4; i++) v[i] = num(arr_get(d, o, i), 0);
    r[0] = v[0] < v[2] ? v[0] : v[2]; r[2] = v[0] < v[2] ? v[2] : v[0];
    r[1] = v[1] < v[3] ? v[1] : v[3]; r[3] = v[1] < v[3] ? v[3] : v[1];
    return 1;
}

/* ---- compositing ----------------------------------------------------- */

enum { B_NORMAL, B_MULTIPLY, B_SCREEN, B_OVERLAY, B_DARKEN, B_LIGHTEN, B_DODGE, B_BURN, B_HARD, B_SOFT, B_DIFF, B_EXCL,
       B_HUE, B_SAT, B_COLOR, B_LUM };
static const char *const blendnames[] = { "Normal","Multiply","Screen","Overlay","Darken","Lighten","ColorDodge","ColorBurn",
    "HardLight","SoftLight","Difference","Exclusion","Hue","Saturation","Color","Luminosity" };

static double blend1(int m, double b, double s) {
    switch (m) {
    case B_MULTIPLY: return b * s;
    case B_SCREEN: return b + s - b * s;
    case B_OVERLAY: return b <= 0.5 ? 2 * b * s : 1 - 2 * (1 - b) * (1 - s);
    case B_DARKEN: return b < s ? b : s;
    case B_LIGHTEN: return b > s ? b : s;
    case B_DODGE: return b <= 0 ? 0 : b >= 1 - s ? 1 : b / (1 - s);
    case B_BURN: return b >= 1 ? 1 : 1 - b >= s ? 0 : 1 - (1 - b) / s;
    case B_HARD: return s <= 0.5 ? 2 * b * s : 1 - 2 * (1 - b) * (1 - s);
    case B_SOFT: {
        if (s <= 0.5) return b - (1 - 2 * s) * b * (1 - b);
        double q = b <= 0.25 ? ((16 * b - 12) * b + 4) * b : sqrt(b);
        return b + (2 * s - 1) * (q - b);
    }
    case B_DIFF: return fabs(b - s);
    case B_EXCL: return b + s - 2 * b * s;
    }
    return s;
}
static double lum(const double *c) { return 0.3 * c[0] + 0.59 * c[1] + 0.11 * c[2]; }
static void set_lum(double *c, double l) {
    double k = l - lum(c), n = 1e9, x = -1e9;
    for (int i = 0; i < 3; i++) { c[i] += k; if (c[i] < n) n = c[i]; if (c[i] > x) x = c[i]; }
    double q = lum(c);
    if (n < 0) for (int i = 0; i < 3; i++) c[i] = q + (c[i] - q) * q / (q - n);
    if (x > 1) for (int i = 0; i < 3; i++) c[i] = q + (c[i] - q) * (1 - q) / (x - q);
}
static double satu(const double *c) {
    double n = fmin(c[0], fmin(c[1], c[2])), x = fmax(c[0], fmax(c[1], c[2]));
    return x - n;
}
static void set_sat(double *c, double s) {
    double n = fmin(c[0], fmin(c[1], c[2])), k = satu(c);
    for (int i = 0; i < 3; i++) c[i] = k > 0 ? (c[i] - n) * s / k : 0;
}
static uint8_t u8(double v) { return !(v > 0) ? 0 : v >= 255 ? 255 : (uint8_t)(v + 0.5); }

/* Source colour s (not premultiplied) with alpha a (0-255) over dst. */
static void comp(uint8_t *dst, const uint8_t *s, int a, int mode) {
    if (!a) return;
    if (mode == B_NORMAL) {
        if (a == 255) { dst[0] = s[0]; dst[1] = s[1]; dst[2] = s[2]; dst[3] = 255; return; }
        int k = 255 - a;
        for (int i = 0; i < 3; i++) { int t = s[i] * a + dst[i] * k + 128; dst[i] = (uint8_t)((t + (t >> 8)) >> 8); }
        int t = 255 * a + dst[3] * k + 128; dst[3] = (uint8_t)((t + (t >> 8)) >> 8);
        return;
    }
    double as = a / 255.0, ab = dst[3] / 255.0, cb[3], cs[3], r[3];
    for (int i = 0; i < 3; i++) { cb[i] = ab > 0 ? fmin(1, dst[i] / 255.0 / ab) : 0; cs[i] = s[i] / 255.0; }
    if (mode < B_HUE) for (int i = 0; i < 3; i++) r[i] = blend1(mode, cb[i], cs[i]);
    else if (mode == B_HUE) { memcpy(r, cs, sizeof r); set_sat(r, satu(cb)); set_lum(r, lum(cb)); }
    else if (mode == B_SAT) { memcpy(r, cb, sizeof r); set_sat(r, satu(cs)); set_lum(r, lum(cb)); }
    else if (mode == B_COLOR) { memcpy(r, cs, sizeof r); set_lum(r, lum(cb)); }
    else { memcpy(r, cb, sizeof r); set_lum(r, lum(cs)); }
    for (int i = 0; i < 3; i++) dst[i] = u8((1 - as) * dst[i] + as * 255 * ((1 - ab) * cs[i] + ab * r[i]));
    dst[3] = u8(255 * (as + ab - as * ab));
}
static uint8_t *pixel(const Layer *l, int x, int y) {
    return l->px + 4 * ((size_t)(y - l->r.y0) * (size_t)(l->r.x1 - l->r.x0) + (size_t)(x - l->r.x0));
}
static Layer *layer_new(IRect r) {
    Layer *l = xmalloc(sizeof *l);
    l->r = r; l->px = xcalloc((size_t)(r.x1 - r.x0) * (size_t)(r.y1 - r.y0) + 1, 4);
    return l;
}
static void layer_free(Layer *l) { free(l->px); free(l); }

static int src_at(const Src *s, int x, int y, uint8_t *c);

static int cover(const GS *g, int x, int y, int a) {
    if (g->clip) a = a * rm_at(g->clip, x, y) / 255;
    if (g->soft && a) a = a * rm_at(g->soft, x, y) / 255;
    return a;
}
static void paint_mask(Interp *I, const Mask *m, const Src *s, double alpha) {
    GS *g = &I->gs;
    if (!m || !I->layer || s->kind == SRC_NONE) return;
    IRect r = isect(m->r, isect(g->box, I->layer->r));
    int al = (int)(alpha * 256 + 0.5);
    for (int y = r.y0; y < r.y1; y++) {
        const uint8_t *c = m->px + (size_t)(y - m->r.y0) * (size_t)(m->r.x1 - m->r.x0) + (size_t)(r.x0 - m->r.x0);
        uint8_t *d = pixel(I->layer, r.x0, y), q[4];
        for (int x = r.x0; x < r.x1; x++, c++, d += 4) {
            if (!*c) continue;
            int a = cover(g, x, y, *c * al >> 8);
            if (!a) continue;
            if (s->kind == SRC_SOLID) comp(d, s->rgb, a, g->blend);
            else { int sa = src_at(s, x, y, q); if (sa) comp(d, q, a * sa / 255, g->blend); }
        }
    }
}
static void paint_layer(Interp *I, const Layer *l, double alpha) {
    GS *g = &I->gs;
    IRect r = isect(l->r, isect(g->box, I->layer->r));
    int al = (int)(alpha * 256 + 0.5);
    for (int y = r.y0; y < r.y1; y++) {
        const uint8_t *s = pixel(l, r.x0, y);
        uint8_t *d = pixel(I->layer, r.x0, y), q[3];
        for (int x = r.x0; x < r.x1; x++, s += 4, d += 4) {
            if (!s[3]) continue;
            int a = cover(g, x, y, s[3] * al >> 8);
            for (int i = 0; i < 3; i++) { int v = (s[i] * 255 + s[3] / 2) / s[3]; q[i] = (uint8_t)(v > 255 ? 255 : v); }
            comp(d, q, a, g->blend);
        }
    }
}

/* ---- graphics state -------------------------------------------------- */

static void gs_push(Interp *I) {
    if (I->nstack == I->cap) { I->cap = I->cap ? I->cap * 2 : 32; I->stack = xrealloc(I->stack, I->cap * sizeof *I->stack); }
    I->stack[I->nstack++] = I->gs;
    rm_ref(I->gs.clip); rm_ref(I->gs.soft);
}
static void gs_pop(Interp *I) {
    rm_drop(I->gs.clip); rm_drop(I->gs.soft);
    I->gs = I->stack[--I->nstack];
}
static int is_box(const Path *p, Mat m, IRect *r) {
    int n = p->n;
    if (n && p->p[n - 1].op == 'Z') n--;
    if (n == 5 && p->p[4].x == p->p[0].x && p->p[4].y == p->p[0].y) n--;
    if (n != 4 || p->p[0].op != 'M' || !((m.b == 0 && m.c == 0) || (m.a == 0 && m.d == 0))) return 0;
    for (int i = 1; i < 4; i++) if (p->p[i].op != 'L') return 0;
    const PathPt *q = p->p;
    int a = q[0].x == q[1].x && q[1].y == q[2].y && q[2].x == q[3].x && q[3].y == q[0].y;
    int b = q[0].y == q[1].y && q[1].x == q[2].x && q[2].y == q[3].y && q[3].x == q[0].x;
    if (!a && !b) return 0;
    *r = bounds(m, q[0].x, q[0].y, q[2].x, q[2].y);
    return 1;
}
static void clip_mask(GS *g, Mask *m) {
    if (!m) { g->box.x1 = g->box.x0; return; }
    g->box = isect(g->box, m->r);
    if (g->clip) {
        size_t i = 0;
        for (int y = m->r.y0; y < m->r.y1; y++) for (int x = m->r.x0; x < m->r.x1; x++, i++)
            if (m->px[i]) m->px[i] = (uint8_t)(m->px[i] * rm_at(g->clip, x, y) / 255);
        rm_drop(g->clip);
    }
    g->clip = rm_new(m, 0);
}
static void clip_path(Interp *I, const Path *p, Mat m, int eo) {
    IRect r;
    if (!I->layer) return;
    if (!p->n) { I->gs.box.x1 = I->gs.box.x0; return; }
    if (is_box(p, m, &r)) { I->gs.box = isect(I->gs.box, r); return; }
    if (empty(I->gs.box)) return;
    clip_mask(&I->gs, mask_fill(p, m, eo, I->gs.box));
}
static void rect_path(Path *p, const double r[4]) {
    path_add(p, 'M', r[0], r[1]); path_add(p, 'L', r[2], r[1]); path_add(p, 'L', r[2], r[3]); path_add(p, 'L', r[0], r[3]); path_add(p, 'Z', 0, 0);
}
static void clip_rect(Interp *I, const double r[4]) {
    Path p = {0};
    rect_path(&p, r);
    clip_path(I, &p, I->gs.ctm, 0);
    path_free(&p);
}

/* ---- shadings -------------------------------------------------------- */

static void shade_color(const Src *s, double t, uint8_t *rgb) {
    if (s->haslut) {
        double u = s->t1 != s->t0 ? (t - s->t0) / (s->t1 - s->t0) : 0;
        int i = u != u ? 0 : (int)(u * 256 + 0.5);
        memcpy(rgb, s->lut[i < 0 ? 0 : i > 256 ? 256 : i], 3);
    } else { double c[32] = { t }; cspace_rgb(s->cs, c, rgb); }
}
static void mesh_tri(Src *s, const double *a, const double *b, const double *c) {   /* x y comps */
    Layer *l = &s->cell;
    double det = (b[0] - a[0]) * (c[1] - a[1]) - (c[0] - a[0]) * (b[1] - a[1]);
    if (!(fabs(det) > 1e-9)) return;
    double x0 = fmin(a[0], fmin(b[0], c[0])), x1 = fmax(a[0], fmax(b[0], c[0])), y0 = fmin(a[1], fmin(b[1], c[1])), y1 = fmax(a[1], fmax(b[1], c[1]));
    IRect r = isect(l->r, (IRect){ clampi(floor(x0)), clampi(floor(y0)), clampi(ceil(x1)), clampi(ceil(y1)) });
    for (int y = r.y0; y < r.y1; y++) for (int x = r.x0; x < r.x1; x++) {
        double px = x + 0.5 - a[0], py = y + 0.5 - a[1], t[32];
        double u = (px * (c[1] - a[1]) - (c[0] - a[0]) * py) / det, v = ((b[0] - a[0]) * py - px * (b[1] - a[1])) / det;
        const double e = -1e-3;
        if (u < e || v < e || u + v > 1 - e) continue;
        for (int i = 0; i < s->ncomp; i++) t[i] = a[2 + i] + u * (b[2 + i] - a[2 + i]) + v * (c[2 + i] - a[2 + i]);
        uint8_t *q = pixel(l, x, y);
        if (s->fn) shade_color(s, t[0], q); else cspace_rgb(s->cs, t, q);
        q[3] = 255;
    }
}
typedef struct { const uint8_t *p; size_t bits, pos; } Bits;
static double bits(Bits *b, int n) {
    double v = 0;
    while (n-- > 0) { int k = b->pos < b->bits ? b->p[b->pos >> 3] >> (7 - (b->pos & 7)) & 1 : 0; v = v * 2 + k; b->pos++; }
    return v;
}
static void patch(Src *s, double px[4][4], double py[4][4], double col[4][32]) {
    enum { N = 12 };
    static const int nx = N + 1;
    int stride = 2 + s->ncomp;
    double *g = xmalloc((size_t)(nx * nx * stride) * sizeof *g);
    for (int i = 0; i <= N; i++) for (int j = 0; j <= N; j++) {
        double u = (double)i / N, v = (double)j / N, bu[4], bv[4], x = 0, y = 0;
        bu[0] = (1-u)*(1-u)*(1-u); bu[1] = 3*u*(1-u)*(1-u); bu[2] = 3*u*u*(1-u); bu[3] = u*u*u;
        bv[0] = (1-v)*(1-v)*(1-v); bv[1] = 3*v*(1-v)*(1-v); bv[2] = 3*v*v*(1-v); bv[3] = v*v*v;
        for (int a = 0; a < 4; a++) for (int b = 0; b < 4; b++) { x += bu[a] * bv[b] * px[a][b]; y += bu[a] * bv[b] * py[a][b]; }
        double *q = g + (i * nx + j) * stride;
        q[0] = x; q[1] = y;       /* corners: c0 (0,0), c1 (0,1), c2 (1,1), c3 (1,0) */
        for (int k = 0; k < s->ncomp; k++) q[2 + k] = (1-u)*((1-v)*col[0][k] + v*col[1][k]) + u*((1-v)*col[3][k] + v*col[2][k]);
    }
    for (int i = 0; i < N; i++) for (int j = 0; j < N; j++) {
        double *q = g + (i * nx + j) * stride, *r = q + stride, *t = q + nx * stride, *w = t + stride;
        mesh_tri(s, q, r, t); mesh_tri(s, r, w, t);
    }
    free(g);
}
static void load_mesh(Interp *I, Src *s, Obj *sh, Mat m) {
    Doc *d = I->d;
    Obj *dec = dict_get(d, sh, "Decode");
    int bc = inum(dict_get(d, sh, "BitsPerCoordinate"), 0), bk = inum(dict_get(d, sh, "BitsPerComponent"), 0), bf = inum(dict_get(d, sh, "BitsPerFlag"), 0);
    int nc = s->ncomp;
    s->cell.r = I->layer->r;
    s->cell.px = xcalloc((size_t)(s->cell.r.x1 - s->cell.r.x0) * (size_t)(s->cell.r.y1 - s->cell.r.y0) + 1, 4);
    if (sh->t != T_STREAM || bc < 1 || bc > 32 || bk < 1 || bk > 16 || bf < 0 || bf > 32 || dec->t != T_ARR || dec->n < 4 + 2 * nc) return;
    double dv[68];
    for (int i = 0; i < 4 + 2 * nc; i++) dv[i] = num(arr_get(d, dec, i), 0);
    Buf buf = stream_decode(d, sh, NULL);
    Bits b = { buf.p, buf.n * 8, 0 };
    double cm = pow(2, bc) - 1, km = pow(2, bk) - 1;
#define COORD(X, Y) do { double x_ = dv[0] + bits(&b, bc) * (dv[1] - dv[0]) / cm, y_ = dv[2] + bits(&b, bc) * (dv[3] - dv[2]) / cm; mat_pt(m, x_, y_, &(X), &(Y)); } while (0)
#define COLOR(C) do { for (int k_ = 0; k_ < nc; k_++) (C)[k_] = dv[4 + 2 * k_] + bits(&b, bk) * (dv[5 + 2 * k_] - dv[4 + 2 * k_]) / km; } while (0)
    if (s->type == 4) {
        double v[3][34]; int have = 0;
        while (b.pos + (size_t)(bf + 2 * bc + nc * bk) <= b.bits) {
            double q[34]; int f = (int)bits(&b, bf);
            COORD(q[0], q[1]); COLOR(q + 2);
            b.pos = (b.pos + 7) & ~(size_t)7;
            if (have < 3) { memcpy(v[have++], q, sizeof q); if (have == 3) mesh_tri(s, v[0], v[1], v[2]); }
            else if ((f & 3) == 0) { memcpy(v[0], q, sizeof q); have = 1; }
            else { if ((f & 3) == 1) memcpy(v[0], v[1], sizeof q); memcpy(v[1], v[2], sizeof q); memcpy(v[2], q, sizeof q); mesh_tri(s, v[0], v[1], v[2]); }
        }
    } else if (s->type == 5) {
        int w = inum(dict_get(d, sh, "VerticesPerRow"), 0);
        if (w >= 2 && w < 100000) {
            double (*a)[34] = xcalloc((size_t)w, sizeof *a), (*c)[34] = xcalloc((size_t)w, sizeof *c);
            for (int row = 0; b.pos + (size_t)w * (size_t)(2 * bc + nc * bk) <= b.bits; row++) {
                for (int i = 0; i < w; i++) { COORD(c[i][0], c[i][1]); COLOR(c[i] + 2); b.pos = (b.pos + 7) & ~(size_t)7; }
                if (row) for (int i = 0; i + 1 < w; i++) { mesh_tri(s, a[i], a[i + 1], c[i]); mesh_tri(s, a[i + 1], c[i + 1], c[i]); }
                double (*t)[34] = a; a = c; c = t;
            }
            free(a); free(c);
        }
    } else {
        /* boundary order of the control points as [row][column] */
        static const int R[16] = { 0,0,0,0,1,2,3,3,3,3,2,1, 1,1,2,2 }, C[16] = { 0,1,2,3,3,3,3,2,1,0,0,0, 1,2,2,1 };
        double px[4][4] = {{0}}, py[4][4] = {{0}}, col[4][32] = {{0}};
        int np = s->type == 6 ? 12 : 16, first = 1;
        while (b.pos + (size_t)bf < b.bits) {
            int f = (int)bits(&b, bf) & 3, from = 0, cf = 0;
            if (first) f = 0;
            if (b.pos + (size_t)((np - (f ? 4 : 0)) * 2 * bc) > b.bits) break;
            first = 0;
            if (f) {
                double ox[4], oy[4], oc[2][32];
                for (int i = 0; i < 4; i++) { int k = (f * 3 + i) % 12; ox[i] = px[R[k]][C[k]]; oy[i] = py[R[k]][C[k]]; }
                memcpy(oc[0], col[f], sizeof oc[0]); memcpy(oc[1], col[(f + 1) & 3], sizeof oc[1]);
                for (int i = 0; i < 4; i++) { px[0][i] = ox[i]; py[0][i] = oy[i]; }
                memcpy(col[0], oc[0], sizeof oc[0]); memcpy(col[1], oc[1], sizeof oc[1]);
                from = 4; cf = 2;
            }
            for (int i = from; i < np; i++) COORD(px[R[i]][C[i]], py[R[i]][C[i]]);
            for (int i = cf; i < 4; i++) COLOR(col[i]);
            b.pos = (b.pos + 7) & ~(size_t)7;
            if (np == 12) for (int k = 0; k < 2; k++) {
                double (*p)[4] = k ? py : px;
                p[1][1] = (-4*p[0][0] + 6*(p[0][1] + p[1][0]) - 2*(p[0][3] + p[3][0]) + 3*(p[3][1] + p[1][3]) - p[3][3]) / 9;
                p[1][2] = (-4*p[0][3] + 6*(p[0][2] + p[1][3]) - 2*(p[0][0] + p[3][3]) + 3*(p[3][2] + p[1][0]) - p[3][0]) / 9;
                p[2][1] = (-4*p[3][0] + 6*(p[3][1] + p[2][0]) - 2*(p[3][3] + p[0][0]) + 3*(p[0][1] + p[2][3]) - p[0][3]) / 9;
                p[2][2] = (-4*p[3][3] + 6*(p[3][2] + p[2][3]) - 2*(p[3][0] + p[0][3]) + 3*(p[0][2] + p[2][0]) - p[0][0]) / 9;
            }
            patch(s, px, py, col);
        }
    }
    free(buf.p);
}
static void load_shading(Interp *I, Src *s, Obj *res, Obj *sh, Mat m) {
    Doc *d = I->d;
    Obj *o = dict_get(d, sh, "Coords"), *f = dict_get(d, sh, "Function"), *e = dict_get(d, sh, "Extend"), *dom = dict_get(d, sh, "Domain");
    s->kind = SRC_NONE;
    s->type = inum(dict_get(d, sh, "ShadingType"), 0);
    if (s->type < 1 || s->type > 7 || !mat_inv(m, &s->inv)) return;
    s->cs = cspace_load(d, &I->ar, res, dict_get(d, sh, "ColorSpace"), 0);
    if (f->t != T_NULL && !(s->fn = func_load(d, &I->ar, f, 0))) return;
    s->hasbox = to_rect(d, dict_get(d, sh, "BBox"), s->bx);
    Obj *bg = dict_get(d, sh, "Background");
    if (bg->t == T_ARR) {
        double c[32] = {0};
        for (int i = 0; i < bg->n && i < 32; i++) c[i] = num(arr_get(d, bg, i), 0);
        cspace_rgb(s->cs, c, s->bg); s->hasbg = 1;
    }
    s->ncomp = s->fn ? 1 : s->cs->n;
    s->ext0 = arr_get(d, e, 0)->t == T_BOOL && arr_get(d, e, 0)->u.i; s->ext1 = arr_get(d, e, 1)->t == T_BOOL && arr_get(d, e, 1)->u.i;
    s->t0 = 0; s->t1 = 1;
    if (s->type == 2 || s->type == 3) {
        if (!s->fn || o->t != T_ARR || o->n < (s->type == 2 ? 4 : 6)) return;
        for (int i = 0; i < 6 && i < o->n; i++) s->co[i] = num(arr_get(d, o, i), 0);
        if (dom->t == T_ARR) { s->t0 = num(arr_get(d, dom, 0), 0); s->t1 = num(arr_get(d, dom, 1), 1); }
    } else if (s->type == 1) {
        if (!s->fn || !mat_inv(to_mat(d, dict_get(d, sh, "Matrix")), &s->fninv)) return;
        s->co[0] = 0; s->co[1] = 1; s->co[2] = 0; s->co[3] = 1;
        for (int i = 0; i < 4 && dom->t == T_ARR; i++) s->co[i] = num(arr_get(d, dom, i), s->co[i]);
    } else if (s->fn) {
        Obj *dec = dict_get(d, sh, "Decode");
        s->t0 = num(arr_get(d, dec, 4), 0); s->t1 = num(arr_get(d, dec, 5), 1);
    }
    if (s->fn && s->type != 1) {
        for (int i = 0; i <= 256; i++) {
            double t = s->t0 + (s->t1 - s->t0) * i / 256, c[32] = {0};
            func_eval(s->fn, &t, 1, c); cspace_rgb(s->cs, c, s->lut[i]);
        }
        s->haslut = 1;
    }
    s->kind = SRC_SHADE;
    if (s->type >= 4 && I->layer) load_mesh(I, s, sh, m);
}
/* Colour of a source at a device pixel; returns its alpha. */
static int src_at(const Src *s, int px, int py, uint8_t *c) {
    double x, y;
    if (s->kind == SRC_SOLID) { memcpy(c, s->rgb, 3); return 255; }
    if (s->kind == SRC_NONE) return 0;
    mat_pt(s->inv, px + 0.5, py + 0.5, &x, &y);
    if (s->kind == SRC_TILE) {
        double u = (x - s->ox) / s->xs, v = (y - s->oy) / s->ys;
        u -= floor(u); v -= floor(v);
        int w = s->cell.r.x1, h = s->cell.r.y1, ix = (int)(u * w), iy = (int)(v * h);
        const uint8_t *q = pixel(&s->cell, ix < w ? ix : w - 1, iy < h ? iy : h - 1);
        if (!q[3]) return 0;
        for (int i = 0; i < 3; i++) { int k = q[i] * 255 / q[3]; c[i] = (uint8_t)(k > 255 ? 255 : k); }
        return q[3];
    }
    if (s->hasbox && (x < s->bx[0] || x > s->bx[2] || y < s->bx[1] || y > s->bx[3])) return 0;
    if (s->type >= 4) {
        const Layer *l = &s->cell;
        if (l->px && px >= l->r.x0 && px < l->r.x1 && py >= l->r.y0 && py < l->r.y1) {
            const uint8_t *q = pixel(l, px, py);
            if (q[3]) { memcpy(c, q, 3); return 255; }
        }
        goto none;
    }
    if (s->type == 1) {
        double in[2], out[32] = {0};
        mat_pt(s->fninv, x, y, &in[0], &in[1]);
        if (in[0] < s->co[0] || in[0] > s->co[1] || in[1] < s->co[2] || in[1] > s->co[3]) goto none;
        func_eval(s->fn, in, 2, out); cspace_rgb(s->cs, out, c);
        return 255;
    }
    double t;
    if (s->type == 2) {
        double dx = s->co[2] - s->co[0], dy = s->co[3] - s->co[1], l = dx * dx + dy * dy;
        if (l == 0) goto none;
        t = ((x - s->co[0]) * dx + (y - s->co[1]) * dy) / l;
        if ((t < 0 && !s->ext0) || (t > 1 && !s->ext1)) goto none;
    } else {
        double x0 = s->co[0], y0 = s->co[1], r0 = s->co[2], cx = s->co[3] - x0, cy = s->co[4] - y0, dr = s->co[5] - r0;
        double a = cx * cx + cy * cy - dr * dr, b = (x - x0) * cx + (y - y0) * cy + r0 * dr, k = (x - x0) * (x - x0) + (y - y0) * (y - y0) - r0 * r0, r[2];
        int n = 0;
        if (fabs(a) < 1e-9) { if (b == 0) goto none; r[n++] = k / (2 * b); }
        else {
            double q = b * b - a * k;
            if (q < 0) goto none;
            q = sqrt(q);
            double u = (b + q) / a, v = (b - q) / a;
            r[n++] = u > v ? u : v; r[n++] = u > v ? v : u;
        }
        int ok = 0;
        for (int i = 0; i < n && !ok; i++) {
            t = r[i];
            ok = r0 + t * dr >= 0 && (t >= 0 || s->ext0) && (t <= 1 || s->ext1);
        }
        if (!ok) goto none;
    }
    t = t < 0 ? 0 : t > 1 ? 1 : t;
    shade_color(s, s->t0 + t * (s->t1 - s->t0), c);
    return 255;
none:
    if (!s->hasbg) return 0;
    memcpy(c, s->bg, 3);
    return 255;
}

/* ---- patterns -------------------------------------------------------- */

static void gs_init(GS *g, Mat ctm, IRect box) {
    memset(g, 0, sizeof *g);
    g->ctm = ctm; g->box = box; g->fa = g->sa = 1; g->hscale = 1;
    g->fill.cs = g->stroke.cs = cspace_device(1);
    g->st = (Stroke){ 1, 0, 0, 10, NULL, 0, 0 };
}
/* Runs a stream with a fresh graphics state on another layer. */
static void run_isolated(Interp *I, Layer *l, Mat base, Mat ctm, const double *bbox, Obj *st, Obj *res, const Color *col) {
    GS save = I->gs; Layer *ol = I->layer; Mat ob = I->base; int on = I->nstack, onc = I->nocolor;
    gs_init(&I->gs, ctm, l->r);
    I->layer = l; I->base = base;
    if (col) { I->gs.fill = I->gs.stroke = *col; I->nocolor = 1; } else I->nocolor = 0;
    if (bbox) clip_rect(I, bbox);
    Buf b = stream_decode(I->d, st, NULL);
    run(I, b.p, b.n, res);
    free(b.p);
    while (I->nstack > on) gs_pop(I);
    rm_drop(I->gs.clip); rm_drop(I->gs.soft);
    I->gs = save; I->layer = ol; I->base = ob; I->nocolor = onc;
}
static void load_tiling(Interp *I, Src *s, Obj *pat, Mat m, const Color *c) {
    Doc *d = I->d;
    double bb[4];
    s->kind = SRC_NONE;
    if (!to_rect(d, dict_get(d, pat, "BBox"), bb) || I->depth > 12) return;
    double xs = fabs(num(dict_get(d, pat, "XStep"), 0)), ys = fabs(num(dict_get(d, pat, "YStep"), 0));
    if (xs == 0) xs = bb[2] - bb[0];
    if (ys == 0) ys = bb[3] - bb[1];
    if (!(xs > 0) || !(ys > 0) || !mat_inv(m, &s->inv)) return;
    double sx = hypot(m.a, m.b), sy = hypot(m.c, m.d);
    double w = ceil(xs * sx - 0.01), h = ceil(ys * sy - 0.01);
    w = w < 1 ? 1 : w > 4096 ? 4096 : w; h = h < 1 ? 1 : h > 4096 ? 4096 : h;
    s->xs = xs; s->ys = ys; s->ox = bb[0]; s->oy = bb[1];
    Layer *l = layer_new((IRect){ 0, 0, (int)w, (int)h });
    int nx = clampi(ceil((bb[2] - bb[0]) / xs - 1e-3)), ny = clampi(ceil((bb[3] - bb[1]) / ys - 1e-3));
    if (nx > 8) nx = 8;
    if (ny > 8) ny = 8;
    Color col;
    int unc = inum(dict_get(d, pat, "PaintType"), 1) == 2;
    if (unc) { col = *c; col.cs = cspace_device(3); col.pat = NULL; for (int i = 0; i < 3; i++) col.c[i] = c->rgb[i] / 255.0; }
    for (int j = 0; j < ny; j++) for (int i = 0; i < nx; i++) {
        Mat q = { w / xs, 0, 0, h / ys, (-bb[0] - i * xs) * w / xs, (-bb[1] - j * ys) * h / ys };
        run_isolated(I, l, q, q, bb, pat, dict_get(d, pat, "Resources"), unc ? &col : NULL);
    }
    s->cell = *l; free(l);
    s->kind = SRC_TILE;
}
static const Src *source(Interp *I, const Color *c, Src *tmp) {
    if (c->cs->kind != CS_PATTERN) { tmp->kind = SRC_SOLID; memcpy(tmp->rgb, c->rgb, 3); return tmp; }
    if (!c->pat || !I->layer) { tmp->kind = SRC_NONE; return tmp; }
    for (Src *s = I->srcs; s; s = s->next)
        if (s->key == c->pat && !memcmp(&s->base, &I->base, sizeof(Mat)) && !memcmp(s->keyrgb, c->rgb, 3) &&
            (s->kind != SRC_SHADE || s->type < 4 || !memcmp(&s->cell.r, &I->layer->r, sizeof(IRect)))) return s;
    Src *s = arena_alloc(&I->ar, sizeof *s);
    s->key = c->pat; s->base = I->base; memcpy(s->keyrgb, c->rgb, 3);
    Mat m = mat_mul(to_mat(I->d, dict_get(I->d, c->pat, "Matrix")), I->base);
    if (inum(dict_get(I->d, c->pat, "PatternType"), 0) == 2) load_shading(I, s, &obj_null, dict_get(I->d, c->pat, "Shading"), m);
    else load_tiling(I, s, c->pat, m, c);
    s->next = I->srcs; I->srcs = s;
    return s;
}

/* ---- painting -------------------------------------------------------- */

static void do_fill(Interp *I, const Path *p, Mat m, int eo) {
    if (!I->layer || empty(I->gs.box) || !p->n) return;
    Src tmp; const Src *s = source(I, &I->gs.fill, &tmp);
    Mask *k = mask_fill(p, m, eo, I->gs.box);
    int any = 0;
    if (k) for (size_t i = 0, n = (size_t)(k->r.x1 - k->r.x0) * (size_t)(k->r.y1 - k->r.y0); i < n && !any; i++) any = k->px[i];
    if (!any) {                                      /* degenerate shapes still show as a hairline */
        double x0 = 1e30, y0 = 1e30, x1 = -1e30, y1 = -1e30;
        for (int i = 0; i < p->n; i++) if (p->p[i].op != 'Z') {
            double x, y; mat_pt(m, p->p[i].x, p->p[i].y, &x, &y);
            x0 = fmin(x0, x); x1 = fmax(x1, x); y0 = fmin(y0, y); y1 = fmax(y1, y);
        }
        if ((x1 - x0 < 0.05) != (y1 - y0 < 0.05)) {
            Stroke st = { 0, 0, 0, 10, NULL, 0, 0 };
            mask_free(k); k = mask_stroke(p, m, &st, I->gs.box);
        }
    }
    paint_mask(I, k, s, I->gs.fa);
    mask_free(k);
}
static void do_stroke(Interp *I, const Path *p, Mat m) {
    if (!I->layer || empty(I->gs.box) || !p->n) return;
    Src tmp; const Src *s = source(I, &I->gs.stroke, &tmp);
    Stroke st = I->gs.st; st.dash = I->gs.dash;
    Mask *k = mask_stroke(p, m, &st, I->gs.box);
    paint_mask(I, k, s, I->gs.sa);
    mask_free(k);
}
static Image *get_image(Interp *I, Obj *res, Obj *st, int kind, int fx, int fy, int *owned) {
    *owned = 0;
    for (int i = 0; i < I->nimg; i++)
        if (I->img[i].key == st && I->img[i].kind == kind && I->img[i].fx == fx && I->img[i].fy == fy) return I->img[i].im;
    Image *im = image_load(I->d, &I->ar, res, st, kind, fx, fy);
    size_t sz = im ? (size_t)im->w * (size_t)im->h * (size_t)im->n : 0;
    if (I->nimg < 64 && I->imgbytes + sz < 64u << 20) {
        I->img[I->nimg].key = st; I->img[I->nimg].im = im; I->img[I->nimg].kind = kind; I->img[I->nimg].fx = fx; I->img[I->nimg++].fy = fy;
        I->imgbytes += sz;
    } else *owned = 1;
    return im;
}
static Image *sized_image(Interp *I, Obj *res, Obj *st, int kind, double dw, double dh, int *owned, int *smooth) {
    int w = inum(dict_get2(I->d, st, "Width", "W"), 1), h = inum(dict_get2(I->d, st, "Height", "H"), 1);
    double fx = dw > 0.01 ? w / dw : w, fy = dh > 0.01 ? h / dh : h;
    Obj *ip = dict_get2(I->d, st, "Interpolate", "I");
    *smooth = (ip->t == T_BOOL && ip->u.i) || (fx > 0.25 && fy > 0.25) || (w > 64 && h > 64);
    return get_image(I, res, st, kind, fx >= 1.5 ? clampi(fx + 0.5) : 1, fy >= 1.5 ? clampi(fy + 0.5) : 1, owned);
}
static void do_image(Interp *I, Obj *res, Obj *st, int inl) {
    GS *g = &I->gs;
    Doc *d = I->d;
    if (!I->layer) return;
    Mat m = g->ctm, inv;
    IRect full = bounds(m, 0, 0, 1, 1);
    if (full.x1 == full.x0) full.x1++;
    if (full.y1 == full.y0) full.y1++;
    IRect r = isect(isect(full, g->box), I->layer->r);
    if (empty(r) || !mat_inv(m, &inv)) return;
    double dw = hypot(m.a, m.b), dh = hypot(m.c, m.d);
    Obj *im = dict_get2(d, st, "ImageMask", "IM"), *sm = dict_get(d, st, "SMask"), *mk = dict_get(d, st, "Mask");
    int stencil = im->t == T_BOOL && im->u.i, own1 = 0, own2 = 0, sm1, sm2 = 1;
    Image *a = sized_image(I, res, st, stencil ? IMGKIND_STENCIL : IMGKIND_COLOR, dw, dh, &own1, &sm1), *b = NULL;
    if (!a) return;
    if (inl && !own1) { own1 = 1; I->nimg--; }
    if (!stencil && sm->t == T_STREAM) b = sized_image(I, res, sm, IMGKIND_ALPHA, dw, dh, &own2, &sm2);
    else if (!stencil && mk->t == T_STREAM) b = sized_image(I, res, mk, IMGKIND_MASK, dw, dh, &own2, &sm2);
    int upright = (fabs(m.b) < 1e-6 && fabs(m.c) < 1e-6) || (fabs(m.a) < 1e-6 && fabs(m.d) < 1e-6);
    Mask *edge = NULL;
    if (!upright) { double u[4] = { 0, 0, 1, 1 }; Path p = {0}; rect_path(&p, u); edge = mask_fill(&p, m, 0, r); path_free(&p); }
    Src tmp; const Src *src = stencil ? source(I, &g->fill, &tmp) : NULL;
    int al = (int)(g->fa * 256 + 0.5);
    for (int y = r.y0; y < r.y1; y++) {
        uint8_t *dst = pixel(I->layer, r.x0, y), px[4], c[4];
        for (int x = r.x0; x < r.x1; x++, dst += 4) {
            int cv = al * 255 >> 8;
            if (edge) {
                if (y < edge->r.y0 || y >= edge->r.y1 || x < edge->r.x0 || x >= edge->r.x1) continue;
                cv = cv * edge->px[(size_t)(y - edge->r.y0) * (size_t)(edge->r.x1 - edge->r.x0) + (size_t)(x - edge->r.x0)] / 255;
            }
            if (!cv || !(cv = cover(g, x, y, cv))) continue;
            double u, v;
            mat_pt(inv, x + 0.5, y + 0.5, &u, &v);
            v = 1 - v;
            image_sample(a, u, v, sm1, px);
            if (stencil) {
                int k = cv * px[0] / 255;
                if (k && (k = k * src_at(src, x, y, c) / 255)) comp(dst, c, k, g->blend);
                continue;
            }
            if (!px[3]) continue;
            if (px[3] < 255) for (int i = 0; i < 3; i++) { int k = px[i] * 255 / px[3]; px[i] = (uint8_t)(k > 255 ? 255 : k); }
            int k = cv * px[3] / 255;
            if (b) { uint8_t q; image_sample(b, u, v, sm2, &q); k = k * q / 255; }
            comp(dst, px, k, g->blend);
        }
    }
    mask_free(edge);
    if (own1) image_free(a);
    if (own2) image_free(b);
}

/* ---- forms and soft masks -------------------------------------------- */

static int oc_hidden(Doc *d, Obj *oc) {
    if (oc->t != T_DICT) return 0;
    if (is_name(dict_get(d, oc, "Type"), "OCMD")) {
        Obj *l = dict_get(d, oc, "OCGs");
        if (l->t == T_DICT) return oc_hidden(d, l);
        if (l->t != T_ARR || !l->n) return 0;
        for (int i = 0; i < l->n; i++) if (!oc_hidden(d, arr_get(d, l, i))) return 0;
        return 1;
    }
    Obj *cfg = dict_get(d, dict_get(d, dict_get(d, d->trailer, "Root"), "OCProperties"), "D");
    int off = is_name(dict_get(d, cfg, "BaseState"), "OFF");
    Obj *l = dict_get(d, cfg, off ? "ON" : "OFF");
    for (int i = 0; l->t == T_ARR && i < l->n; i++) if (arr_get(d, l, i) == oc) return !off;
    return off;
}
static void do_form(Interp *I, Obj *res, Obj *st) {
    Doc *d = I->d;
    if (I->depth > 24) return;
    Obj *grp = dict_get(d, st, "Group"), *r = dict_get(d, st, "Resources");
    double bb[4]; int hasbb = to_rect(d, dict_get(d, st, "BBox"), bb);
    GS *g = &I->gs;
    int n0 = I->nstack;
    gs_push(I);
    g->ctm = mat_mul(to_mat(d, dict_get(d, st, "Matrix")), g->ctm);
    if (hasbb) clip_rect(I, bb);
    if (I->layer && empty(g->box)) { gs_pop(I); return; }
    Mat ob = I->base; I->base = g->ctm;
    Obj *iso = dict_get(d, grp, "I");
    int need = I->layer && grp->t == T_DICT && (g->fa < 1 || g->blend || g->soft || (iso->t == T_BOOL && iso->u.i));
    Layer *old = I->layer, *l = NULL;
    double alpha = g->fa;
    if (need) {
        l = layer_new(isect(g->box, old->r));
        gs_push(I);
        rm_drop(g->clip); rm_drop(g->soft); g->clip = g->soft = NULL;
        g->fa = g->sa = 1; g->blend = B_NORMAL;
        I->layer = l;
    }
    Buf b = stream_decode(d, st, NULL);
    run(I, b.p, b.n, r->t == T_DICT ? r : res);
    free(b.p);
    if (need) {
        while (I->nstack > n0 + 1) gs_pop(I);
        I->layer = old;
        paint_layer(I, l, alpha);
        layer_free(l);
    }
    while (I->nstack > n0) gs_pop(I);
    I->base = ob;
}
static void set_softmask(Interp *I, Obj *sm) {
    Doc *d = I->d;
    GS *g = &I->gs;
    rm_drop(g->soft); g->soft = NULL;
    Obj *form = dict_get(d, sm, "G");
    if (!I->layer || form->t != T_STREAM || I->depth > 12) return;
    int lumi = !is_name(dict_get(d, sm, "S"), "Alpha");
    double bb[4]; int hasbb = to_rect(d, dict_get(d, form, "BBox"), bb);
    IRect r = isect(g->box, I->layer->r);
    if (empty(r)) return;
    uint8_t bc[3] = { 0, 0, 0 };
    Obj *b = dict_get(d, sm, "BC");
    if (lumi && b->t == T_ARR) {
        double c[32] = {0};
        CSpace *cs = cspace_load(d, &I->ar, &obj_null, dict_get(d, dict_get(d, form, "Group"), "CS"), 0);
        for (int i = 0; i < b->n && i < 32; i++) c[i] = num(arr_get(d, b, i), 0);
        cspace_rgb(b->n == cs->n ? cs : cspace_device(b->n), c, bc);
    }
    Obj *tr = dict_get(d, sm, "TR");
    Func *fn = tr->t == T_DICT || tr->t == T_STREAM ? func_load(d, &I->ar, tr, 0) : NULL;
    Layer *l = layer_new(r);
    Mat m = mat_mul(to_mat(d, dict_get(d, form, "Matrix")), g->ctm);
    run_isolated(I, l, m, m, hasbb ? bb : NULL, form, dict_get(d, form, "Resources"), NULL);
    Mask *k = xmalloc(sizeof *k);
    size_t n = (size_t)(r.x1 - r.x0) * (size_t)(r.y1 - r.y0);
    k->r = r; k->px = xmalloc(n);
    uint8_t lut[256];
    for (int i = 0; i < 256; i++) { double x = i / 255.0, y[32] = { x }; if (fn) func_eval(fn, &x, 1, y); lut[i] = u8(y[0] * 255); }
    for (size_t i = 0; i < n; i++) {
        const uint8_t *p = l->px + 4 * i;
        int v = p[3];
        if (lumi) { int q = 255 - p[3]; v = (77 * (p[0] + bc[0] * q / 255) + 151 * (p[1] + bc[1] * q / 255) + 28 * (p[2] + bc[2] * q / 255)) >> 8; }
        k->px[i] = lut[v > 255 ? 255 : v];
    }
    layer_free(l);
    g->soft = rm_new(k, 0);
}

/* ---- colours --------------------------------------------------------- */

static void set_space(Interp *I, Color *c, Obj *res, Obj *o) {
    if (I->nocolor) return;
    Obj *key = NULL;
    c->cs = NULL;
    if (o->t == T_NAME) key = dict_get(I->d, dict_get(I->d, res, "ColorSpace"), o->u.s);
    if (key && key->t != T_NULL) for (int i = 0; i < I->ncsc; i++) if (I->csc[i].key == key) c->cs = I->csc[i].cs;
    if (!c->cs) {
        c->cs = cspace_load(I->d, &I->ar, res, o, 0);
        if (key && key->t != T_NULL && I->ncsc < 64) { I->csc[I->ncsc].key = key; I->csc[I->ncsc++].cs = c->cs; }
    }
    c->pat = NULL;
    cspace_initial(c->cs, c->c); cspace_rgb(c->cs, c->c, c->rgb);
}
static void set_device(Interp *I, Color *c, Obj **a, int na, int n) {
    if (I->nocolor || na < n) return;
    c->cs = cspace_device(n); c->pat = NULL;
    for (int i = 0; i < n; i++) c->c[i] = num(a[na - n + i], 0);
    cspace_rgb(c->cs, c->c, c->rgb);
}
static void set_color(Interp *I, Color *c, Obj *res, Obj **a, int na) {
    if (I->nocolor) return;
    if (na && a[na - 1]->t == T_NAME) {
        Obj *p = dict_get(I->d, dict_get(I->d, res, "Pattern"), a[--na]->u.s);
        c->pat = p->t == T_DICT || p->t == T_STREAM ? p : NULL;
        if (c->cs->kind != CS_PATTERN) c->cs = cspace_device(0);
        if (c->cs->base) { for (int i = 0; i < na && i < 32; i++) c->c[i] = num(a[i], 0); cspace_rgb(c->cs->base, c->c, c->rgb); }
        return;
    }
    for (int i = 0; i < na && i < 32; i++) c->c[i] = num(a[i], 0);
    cspace_rgb(c->cs, c->c, c->rgb);
}
static void ext_gstate(Interp *I, Obj *e) {
    GS *g = &I->gs;
    Doc *d = I->d;
    if (e->t != T_DICT) return;
    for (int i = 0; i < e->n; i++) {
        const char *k = e->u.d.k[i];
        Obj *v = resolve(d, e->u.d.v[i]);
        if (!strcmp(k, "ca")) g->fa = fmax(0, fmin(1, num(v, 1)));
        else if (!strcmp(k, "CA")) g->sa = fmax(0, fmin(1, num(v, 1)));
        else if (!strcmp(k, "LW")) g->st.width = num(v, 1);
        else if (!strcmp(k, "LC")) g->st.cap = inum(v, 0);
        else if (!strcmp(k, "LJ")) g->st.join = inum(v, 0);
        else if (!strcmp(k, "ML")) g->st.miter = num(v, 10);
        else if (!strcmp(k, "D") && v->t == T_ARR) {
            Obj *a = arr_get(d, v, 0);
            g->st.ndash = a->t == T_ARR ? (a->n > 32 ? 32 : a->n) : 0;
            for (int j = 0; j < g->st.ndash; j++) g->dash[j] = num(arr_get(d, a, j), 0);
            g->st.phase = num(arr_get(d, v, 1), 0);
        } else if (!strcmp(k, "Font") && v->t == T_ARR) { g->font = font_get(d, arr_get(d, v, 0)); g->size = num(arr_get(d, v, 1), 1); }
        else if (!strcmp(k, "BM")) {
            g->blend = 0;
            for (int j = 0; j < (v->t == T_ARR ? v->n : 1); j++) {
                Obj *o = v->t == T_ARR ? arr_get(d, v, j) : v;
                int q = -1;
                for (int b = 0; b < 16; b++) if (is_name(o, blendnames[b])) q = b;
                if (is_name(o, "Compatible")) q = 0;
                if (q >= 0) { g->blend = q; break; }
            }
        } else if (!strcmp(k, "SMask")) set_softmask(I, v);
    }
}

/* ---- text ------------------------------------------------------------ */

static void add_char(Interp *I, uint32_t code, Mat m, double adv, double size) {
    if (I->ntc == I->captc) { I->captc = I->captc ? I->captc * 2 : 1024; I->tc = xrealloc(I->tc, I->captc * sizeof *I->tc); }
    TChar *t = &I->tc[I->ntc++];
    t->code = code;
    mat_pt(m, 0, 0, &t->x, &t->y); mat_pt(m, adv, 0, &t->x1, &t->y1);
    t->h = hypot(m.c, m.d) * fabs(size);
    double q[4][2], lo = -0.22 * size, hi = 0.78 * size;
    mat_pt(m, 0, lo, &q[0][0], &q[0][1]); mat_pt(m, adv, lo, &q[1][0], &q[1][1]);
    mat_pt(m, 0, hi, &q[2][0], &q[2][1]); mat_pt(m, adv, hi, &q[3][0], &q[3][1]);
    t->b[0] = t->b[1] = 1e9f; t->b[2] = t->b[3] = -1e9f;
    for (int i = 0; i < 4; i++) for (int j = 0; j < 2; j++) {
        if (q[i][j] < t->b[j]) t->b[j] = (float)q[i][j];
        if (q[i][j] > t->b[2 + j]) t->b[2 + j] = (float)q[i][j];
    }
}
static void show(Interp *I, Run *R, const uint8_t *s, int n) {
    GS *g = &I->gs;
    Font *f = g->font;
    if (!f) return;
    while (n > 0) {
        uint32_t code;
        int k = font_next(f, s, n, &code);
        double w = font_width(f, code), adv, down = 0;
        double sp = g->charsp + (k == 1 && code == 32 ? g->wordsp : 0);
        Mat tm = mat_mul((Mat){ g->hscale, 0, 0, 1, 0, g->rise }, mat_mul(R->tm, g->ctm));
        adv = w * g->size + sp;
        if (f->vertical) { down = -g->size + sp; if (down > 0) down = -down; adv = 0; tm = mat_mul((Mat){ 1, 0, 0, 1, -w * g->size / 2, -0.88 * g->size }, tm); }
        if (I->collect) {
            uint32_t u[4]; int nu = font_unicode(f, code, u);
            for (int i = 0; i < nu; i++) if (u[i])
                add_char(I, u[i], mat_mul((Mat){ 1, 0, 0, 1, w * g->size * i / nu, 0 }, tm), w * g->size / nu, g->size);
        }
        if (I->layer && f->type3) {
            Obj *pr = f->procs[code & 255];
            if (pr && pr->t == T_STREAM && I->depth < 12 && g->mode != 3) {
                int n0 = I->nstack, nc = I->nocolor;
                gs_push(I);
                g->ctm = mat_mul(mat_mul(f->fm, (Mat){ g->size, 0, 0, g->size, 0, 0 }), tm);
                Mat ob = I->base;
                Buf b = stream_decode(I->d, pr, NULL);
                run(I, b.p, b.n, f->res);
                free(b.p);
                I->base = ob; I->nocolor = nc;
                while (I->nstack > n0) gs_pop(I);
            }
        } else if (I->layer) {
            int gid = font_gid(f, code);
            const Path *p = gid > 0 || (!gid && !f->type0) ? font_glyph(f, gid) : NULL;
            if (p && p->n) {
                double sx = 1;
                if (!f->embedded) { double a = ff_advance(f->ff, gid); if (a > 0 && w > 0 && fabs(a - w) > 0.01) sx = fmax(0.5, fmin(1.6, w / a)); }
                Mat m = mat_mul((Mat){ g->size * sx, 0, 0, g->size, 0, 0 }, tm);
                int md = g->mode & 3;
                if (md == 0 || md == 2) do_fill(I, p, m, 0);
                if (md == 1 || md == 2) {
                    Path dp = {0}; Mat inv;
                    if (mat_inv(g->ctm, &inv)) { path_append(&dp, p, mat_mul(m, inv)); do_stroke(I, &dp, g->ctm); }
                    path_free(&dp);
                }
                if (g->mode >= 4) path_append(&R->textclip, p, m);
            }
        }
        if (g->mode >= 4) R->clipping = 1;
        R->tm = mat_mul((Mat){ 1, 0, 0, 1, adv * g->hscale, down }, R->tm);
        s += k; n -= k;
    }
}

/* ---- operators ------------------------------------------------------- */

static Obj *inline_image(Interp *I, Lex *l, Arena *ar) {
    Obj *dict = arena_alloc(ar, sizeof *dict), *st = arena_alloc(ar, sizeof *st);
    dict->t = T_DICT;
    dict->u.d.k = arena_alloc(ar, 64 * sizeof(char *)); dict->u.d.v = arena_alloc(ar, 64 * sizeof(Obj *));
    for (;;) {
        Obj *k = lex_obj(l, 0);
        if (!k) return NULL;
        if (k->t == T_OP) { if (!strcmp(k->u.s, "ID")) break; return NULL; }
        Obj *v = lex_obj(l, 0);
        if (!v) return NULL;
        if (k->t == T_NAME && dict->n < 64) { dict->u.d.k[dict->n] = k->u.s; dict->u.d.v[dict->n++] = v; }
    }
    if (l->pos < l->len && is_space(l->p[l->pos])) l->pos++;
    size_t s = l->pos, e = s;
    Obj *f = dict_get2(I->d, dict, "Filter", "F");
    if (f->t == T_NULL || (f->t == T_ARR && !f->n)) {
        Obj *im = dict_get2(I->d, dict, "ImageMask", "IM");
        int bpc = im->t == T_BOOL && im->u.i ? 1 : inum(dict_get2(I->d, dict, "BitsPerComponent", "BPC"), 8);
        int w = inum(dict_get2(I->d, dict, "Width", "W"), 0), h = inum(dict_get2(I->d, dict, "Height", "H"), 0);
        int nc = bpc == 1 && im->t == T_BOOL ? 1 : cspace_load(I->d, &I->ar, &obj_null, dict_get2(I->d, dict, "ColorSpace", "CS"), 0)->n;
        if (w > 0 && h > 0) e = s + ((size_t)w * (size_t)nc * (size_t)bpc + 7) / 8 * (size_t)h;
        if (e > l->len) e = s;
    }
    for (;; e++) {
        if (e + 2 > l->len) { e = l->len; l->pos = e; break; }
        if (l->p[e] != 'E' || l->p[e + 1] != 'I' || (e + 2 < l->len && !is_space(l->p[e + 2]) && !is_delim(l->p[e + 2])) || (e > s && !is_space(l->p[e - 1]) && f->t != T_NULL)) continue;
        int bin = 0;                                 /* what follows must look like content */
        for (size_t q = e + 2; q < l->len && q < e + 12; q++) if (l->p[q] > 126 || (l->p[q] < 32 && !is_space(l->p[q]))) bin = 1;
        if (bin) continue;
        l->pos = e + 2; break;
    }
    st->t = T_STREAM; st->u.st.dict = dict; st->u.st.p = l->p + s; st->u.st.len = e - s;
    return st;
}
#define OPC2(a, b) ((a) | (b) << 8)
#define OPC3(a, b, c) ((a) | (b) << 8 | (c) << 16)
static void run(Interp *I, const uint8_t *p, size_t n, Obj *res) {
    Arena ar = {0};
    Lex l = { p, 0, n, &ar, 0 };
    Obj *a[64], *o; int na = 0, ops = 0, hidden = 0, mc = 0, n0 = I->nstack;
    uint8_t mchide[64] = {0};
    Run R = {0};
    GS *g = &I->gs;
    Doc *d = I->d;
    R.tm = R.tlm = mat_id;
    I->depth++;
#define N(i) (na > (i) ? num(a[i], 0) : 0)
    while (p && (o = lex_obj(&l, 0))) {
        if (o->t != T_OP) { if (na == 64) { memmove(a, a + 1, 63 * sizeof *a); na--; } a[na++] = o; continue; }
        const char *s = o->u.s;
        int c = o->n > 3 ? 0 : (uint8_t)s[0] | (o->n > 1 ? (uint8_t)s[1] << 8 : 0) | (o->n > 2 ? (uint8_t)s[2] << 16 : 0);
        Layer *keep = I->layer;
        int kc = I->collect;
        if (hidden) { I->layer = NULL; I->collect = 0; }
        int eo = 0, st = 0, fl = 0;
        switch (c) {
        /* state */
        case 'q': if (I->nstack < 4096) gs_push(I); break;
        case 'Q': if (I->nstack > n0) gs_pop(I); break;
        case OPC2('c','m'): if (na >= 6) g->ctm = mat_mul((Mat){ N(0), N(1), N(2), N(3), N(4), N(5) }, g->ctm); break;
        case 'w': g->st.width = fabs(N(0)); break;
        case 'J': g->st.cap = (int)N(0); break;
        case 'j': g->st.join = (int)N(0); break;
        case 'M': g->st.miter = N(0); break;
        case 'd':
            if (na >= 1 && a[0]->t == T_ARR) {
                g->st.ndash = a[0]->n > 32 ? 32 : a[0]->n;
                for (int i = 0; i < g->st.ndash; i++) g->dash[i] = num(a[0]->u.a[i], 0);
                g->st.phase = N(1);
            }
            break;
        case OPC2('g','s'): if (na) ext_gstate(I, dict_get(d, dict_get(d, res, "ExtGState"), a[0]->t == T_NAME ? a[0]->u.s : "")); break;
        /* path */
        case 'm': R.x = R.sx = N(0); R.y = R.sy = N(1); path_add(&R.p, 'M', R.x, R.y); break;
        case 'l': R.x = N(0); R.y = N(1); path_add(&R.p, R.p.n ? 'L' : 'M', R.x, R.y); break;
        case 'c': path_curve(&R.p, N(0), N(1), N(2), N(3), N(4), N(5)); R.x = N(4); R.y = N(5); break;
        case 'v': path_curve(&R.p, R.x, R.y, N(0), N(1), N(2), N(3)); R.x = N(2); R.y = N(3); break;
        case 'y': path_curve(&R.p, N(0), N(1), N(2), N(3), N(2), N(3)); R.x = N(2); R.y = N(3); break;
        case 'h': path_add(&R.p, 'Z', 0, 0); R.x = R.sx; R.y = R.sy; break;
        case OPC2('r','e'): {
            double x = N(0), y = N(1), w = N(2), h = N(3), q[4] = { x, y, x + w, y + h };
            rect_path(&R.p, q); R.x = R.sx = x; R.y = R.sy = y;
            break;
        }
        case 's': path_add(&R.p, 'Z', 0, 0); /* fall through */
        case 'S': st = 1; goto paint;
        case 'f': case 'F': fl = 1; goto paint;
        case OPC2('f','*'): fl = eo = 1; goto paint;
        case 'b': path_add(&R.p, 'Z', 0, 0); /* fall through */
        case 'B': fl = st = 1; goto paint;
        case OPC2('b','*'): path_add(&R.p, 'Z', 0, 0); /* fall through */
        case OPC2('B','*'): fl = st = eo = 1; goto paint;
        case 'n':
        paint:
            if (fl) do_fill(I, &R.p, g->ctm, eo);
            if (st) do_stroke(I, &R.p, g->ctm);
            if (R.pendclip) { Layer *t = I->layer; I->layer = keep; clip_path(I, &R.p, g->ctm, R.pendclip == 2); I->layer = t; }
            R.pendclip = 0; R.p.n = 0;
            break;
        case 'W': R.pendclip = 1; break;
        case OPC2('W','*'): R.pendclip = 2; break;
        /* colour */
        case 'g': set_device(I, &g->fill, a, na, 1); break;
        case 'G': set_device(I, &g->stroke, a, na, 1); break;
        case OPC2('r','g'): set_device(I, &g->fill, a, na, 3); break;
        case OPC2('R','G'): set_device(I, &g->stroke, a, na, 3); break;
        case 'k': set_device(I, &g->fill, a, na, 4); break;
        case 'K': set_device(I, &g->stroke, a, na, 4); break;
        case OPC2('c','s'): if (na) set_space(I, &g->fill, res, a[0]); break;
        case OPC2('C','S'): if (na) set_space(I, &g->stroke, res, a[0]); break;
        case OPC2('s','c'): case OPC3('s','c','n'): set_color(I, &g->fill, res, a, na); break;
        case OPC2('S','C'): case OPC3('S','C','N'): set_color(I, &g->stroke, res, a, na); break;
        case OPC2('s','h'):
            if (na && a[0]->t == T_NAME && I->layer && !empty(g->box)) {
                Src *src = arena_alloc(&I->ar, sizeof *src);
                load_shading(I, src, res, dict_get(d, dict_get(d, res, "Shading"), a[0]->u.s), g->ctm);
                src->hasbg = 0;
                IRect r = isect(g->box, I->layer->r);
                size_t sz = (size_t)(r.x1 - r.x0) * (size_t)(r.y1 - r.y0);
                Mask m = { r, xmalloc(sz + 1) };
                memset(m.px, 255, sz);
                paint_mask(I, &m, src, g->fa);
                free(m.px); free(src->cell.px); src->cell.px = NULL;
            }
            break;
        /* objects */
        case OPC2('D','o'): {
            if (!na || a[0]->t != T_NAME) break;
            Obj *x = dict_get(d, dict_get(d, res, "XObject"), a[0]->u.s);
            if (x->t != T_STREAM || oc_hidden(d, dict_get(d, x, "OC"))) break;
            if (is_name(dict_get(d, x, "Subtype"), "Image")) do_image(I, res, x, 0);
            else if (is_name(dict_get(d, x, "Subtype"), "Form")) do_form(I, res, x);
            break;
        }
        case OPC2('B','I'): { Obj *x = inline_image(I, &l, &ar); if (x) do_image(I, res, x, 1); break; }
        /* text */
        case OPC2('B','T'): R.tm = R.tlm = mat_id; break;
        case OPC2('E','T'):
            if (R.clipping) { clip_path(I, &R.textclip, mat_id, 0); R.textclip.n = 0; R.clipping = 0; }
            break;
        case OPC2('T','c'): g->charsp = N(0); break;
        case OPC2('T','w'): g->wordsp = N(0); break;
        case OPC2('T','z'): g->hscale = N(0) / 100; break;
        case OPC2('T','L'): g->leading = N(0); break;
        case OPC2('T','r'): g->mode = (int)N(0) & 7; break;
        case OPC2('T','s'): g->rise = N(0); break;
        case OPC2('T','f'):
            if (na >= 2 && a[0]->t == T_NAME) {
                Obj *f = dict_get(d, dict_get(d, res, "Font"), a[0]->u.s);
                g->font = f->t == T_DICT ? font_get(d, f) : NULL; g->size = N(1);
            }
            break;
        case OPC2('T','D'): g->leading = -N(1); /* fall through */
        case OPC2('T','d'): R.tm = R.tlm = mat_mul((Mat){ 1, 0, 0, 1, N(0), N(1) }, R.tlm); break;
        case OPC2('T','m'): R.tm = R.tlm = (Mat){ N(0), N(1), N(2), N(3), N(4), N(5) }; break;
        case OPC2('T','*'): R.tm = R.tlm = mat_mul((Mat){ 1, 0, 0, 1, 0, -g->leading }, R.tlm); break;
        case '"': g->wordsp = N(0); g->charsp = N(1); /* fall through */
        case '\'': R.tm = R.tlm = mat_mul((Mat){ 1, 0, 0, 1, 0, -g->leading }, R.tlm); /* fall through */
        case OPC2('T','j'): if (na && a[na - 1]->t == T_STR) show(I, &R, (const uint8_t *)a[na - 1]->u.s, a[na - 1]->n); break;
        case OPC2('T','J'):
            if (!na || a[0]->t != T_ARR) break;
            for (int i = 0; i < a[0]->n; i++) {
                Obj *x = a[0]->u.a[i];
                if (x->t == T_STR) show(I, &R, (const uint8_t *)x->u.s, x->n);
                else if (is_num(x)) {
                    double q = -num(x, 0) / 1000 * g->size;
                    int v = g->font && g->font->vertical;
                    R.tm = mat_mul((Mat){ 1, 0, 0, 1, v ? 0 : q * g->hscale, v ? q : 0 }, R.tm);
                }
            }
            break;
        case OPC2('d','1'): I->nocolor = 1; break;
        /* marked content */
        case OPC3('B','M','C'): case OPC3('B','D','C'): {
            int hide = 0;
            if (c == OPC3('B','D','C') && na >= 2 && is_name(a[0], "OC") && a[1]->t == T_NAME)
                hide = oc_hidden(d, dict_get(d, dict_get(d, res, "Properties"), a[1]->u.s));
            if (mc < 64) { mchide[mc] = (uint8_t)hide; hidden += hide; }
            mc++;
            break;
        }
        case OPC3('E','M','C'): if (mc > 0 && --mc < 64) hidden -= mchide[mc]; break;
        }
        I->layer = keep; I->collect = kc;
        na = 0;
        if (++ops % 1024 == 0) arena_free(&ar);
    }
#undef N
    while (I->nstack > n0) gs_pop(I);
    path_free(&R.p); path_free(&R.textclip);
    arena_free(&ar);
    I->depth--;
}

/* ---- pages ----------------------------------------------------------- */

static Obj *inherited(Doc *d, Obj *pg, const char *key) {
    for (int i = 0; i < 64 && pg->t == T_DICT; i++) {
        Obj *v = dict_get(d, pg, key);
        if (v->t != T_NULL) return v;
        pg = dict_get(d, pg, "Parent");
    }
    return &obj_null;
}
static void page_geom(Doc *d, int page, double r[4], int *rot) {
    double m[4], c[4];
    Obj *pg = d->pages[page];
    if (!to_rect(d, inherited(d, pg, "MediaBox"), m) || m[2] - m[0] < 1 || m[3] - m[1] < 1) { m[0] = m[1] = 0; m[2] = 612; m[3] = 792; }
    if (to_rect(d, inherited(d, pg, "CropBox"), c)) {
        for (int i = 0; i < 2; i++) { c[i] = fmax(c[i], m[i]); c[i + 2] = fmin(c[i + 2], m[i + 2]); }
        if (c[2] - c[0] >= 1 && c[3] - c[1] >= 1) memcpy(m, c, sizeof m);
    }
    memcpy(r, m, sizeof m);
    *rot = ((inum(inherited(d, pg, "Rotate"), 0) / 90) % 4 + 4) % 4;
}
void pdf_page_size(Doc *d, int page, double *w, double *h) {
    double r[4]; int rot;
    *w = *h = 0;
    if (page < 0 || page >= d->npages) return;
    page_geom(d, page, r, &rot);
    *w = rot & 1 ? r[3] - r[1] : r[2] - r[0]; *h = rot & 1 ? r[2] - r[0] : r[3] - r[1];
}
static Mat page_mat(Doc *d, int page, double s, double ox, double oy) {
    double r[4]; int rot;
    page_geom(d, page, r, &rot);
    double w = r[2] - r[0], h = r[3] - r[1];
    Mat m = { 1, 0, 0, 1, -r[0], -r[1] };
    static const double k[4][4] = { { 1, 0, 0, -1 }, { 0, 1, 1, 0 }, { -1, 0, 0, 1 }, { 0, -1, -1, 0 } };
    const double *q = k[rot];
    m = mat_mul(m, (Mat){ q[0], q[1], q[2], q[3], rot == 2 ? w : rot == 3 ? h : 0, rot == 0 ? h : rot == 3 ? w : 0 });
    return mat_mul(m, (Mat){ s, 0, 0, s, -ox, -oy });
}
static void draw_page(Interp *I, int page) {
    Doc *d = I->d;
    Obj *pg = d->pages[page], *c = dict_get(d, pg, "Contents");
    Buf b = {0};
    for (int i = 0; i < (c->t == T_ARR ? c->n : 1); i++) {
        Obj *s = c->t == T_ARR ? arr_get(d, c, i) : c;
        if (s->t != T_STREAM) continue;
        Buf q = stream_decode(d, s, NULL);
        if (q.n) buf_put(&b, q.p, q.n);
        buf_byte(&b, '\n');
        free(q.p);
    }
    GS first = I->gs;
    run(I, b.p, b.n, inherited(d, pg, "Resources"));
    free(b.p);
    rm_drop(I->gs.clip); rm_drop(I->gs.soft);
    Obj *an = dict_get(d, pg, "Annots");
    for (int i = 0; an->t == T_ARR && i < an->n; i++) {
        Obj *x = arr_get(d, an, i), *ap = dict_get(d, dict_get(d, x, "AP"), "N"), *as = dict_get(d, x, "AS");
        double r[4], bb[4];
        if (ap->t == T_DICT && as->t == T_NAME) ap = dict_get(d, ap, as->u.s);
        if (ap->t != T_STREAM || (inum(dict_get(d, x, "F"), 0) & 34) || is_name(dict_get(d, x, "Subtype"), "Popup")) continue;
        if (!to_rect(d, dict_get(d, x, "Rect"), r) || !to_rect(d, dict_get(d, ap, "BBox"), bb) || oc_hidden(d, dict_get(d, x, "OC"))) continue;
        Mat m = to_mat(d, dict_get(d, ap, "Matrix"));
        double x0 = 1e30, y0 = 1e30, x1 = -1e30, y1 = -1e30;
        for (int k = 0; k < 4; k++) {
            double u, v; mat_pt(m, bb[k & 1 ? 2 : 0], bb[k & 2 ? 3 : 1], &u, &v);
            x0 = fmin(x0, u); x1 = fmax(x1, u); y0 = fmin(y0, v); y1 = fmax(y1, v);
        }
        double sx = x1 > x0 ? (r[2] - r[0]) / (x1 - x0) : 1, sy = y1 > y0 ? (r[3] - r[1]) / (y1 - y0) : 1;
        I->gs = first;
        I->gs.ctm = mat_mul((Mat){ sx, 0, 0, sy, r[0] - x0 * sx, r[1] - y0 * sy }, first.ctm);
        do_form(I, &obj_null, ap);
        rm_drop(I->gs.clip); rm_drop(I->gs.soft);
    }
}
static void interp_free(Interp *I) {
    for (Src *s = I->srcs; s; s = s->next) free(s->cell.px);
    for (int i = 0; i < I->nimg; i++) image_free(I->img[i].im);
    free(I->stack); free(I->tc);
    arena_free(&I->ar);
}
void pdf_render(Doc *d, int page, double scale, int x, int y, uint8_t *rgba, int w, int h) {
    if (w <= 0 || h <= 0) return;
    size_t n = (size_t)w * (size_t)h * 4;
    if (page < 0 || page >= d->npages || !(scale > 0)) { memset(rgba, 255, n); return; }
    memset(rgba, 0, n);              /* the page is an isolated group, laid on white paper last */
    Interp I = { .d = d };
    Layer l = { { 0, 0, w, h }, rgba };
    I.layer = &l;
    I.base = page_mat(d, page, scale, x, y);
    gs_init(&I.gs, I.base, l.r);
    draw_page(&I, page);
    interp_free(&I);
    for (uint8_t *p = rgba; p < rgba + n; p += 4) {
        int k = 255 - p[3];
        if (k) for (int i = 0; i < 4; i++) p[i] = (uint8_t)(p[i] + k > 255 ? 255 : p[i] + k);
    }
}
int pdf_text(Doc *d, int page, pdf_char **out) {
    *out = NULL;
    if (page < 0 || page >= d->npages) return 0;
    Interp I = { .d = d };
    I.collect = 1;
    I.base = page_mat(d, page, 1, 0, 0);
    gs_init(&I.gs, I.base, (IRect){ 0, 0, 0, 0 });
    draw_page(&I, page);
    pdf_char *r = xmalloc(((size_t)I.ntc * 2 + 1) * sizeof *r);
    int n = 0;
    for (int i = 0; i < I.ntc; i++) {
        TChar *t = &I.tc[i], *p = i ? t - 1 : NULL;
        if (p) {
            double len = hypot(p->x1 - p->x, p->y1 - p->y), ux = len > 0 ? (p->x1 - p->x) / len : 1, uy = len > 0 ? (p->y1 - p->y) / len : 0;
            double dx = t->x - p->x1, dy = t->y - p->y1, along = dx * ux + dy * uy, off = fabs(dy * ux - dx * uy), h = fmax(p->h, t->h);
            pdf_char gap = { 0, p->b[2], p->b[1], p->b[2], p->b[3] };
            if (off > 0.5 * h || along < -2 * h) gap.code = '\n';
            else if (along > 0.18 * fmin(p->h, t->h) && p->code != ' ' && t->code != ' ') { gap.code = ' '; if (t->b[0] > gap.x0) gap.x1 = t->b[0]; }
            if (gap.code) r[n++] = gap;
        }
        r[n++] = (pdf_char){ t->code, t->b[0], t->b[1], t->b[2], t->b[3] };
    }
    interp_free(&I);
    *out = r;
    return n;
}
void pdf_free(void *p) { free(p); }
const void *pdf_data(const Doc *d, size_t *len) { *len = d->len; return d->data; }
int pdf_page_count(const Doc *d) { return d->npages; }

Doc *pdf_open(const void *data, size_t len, pdf_status *status) {
    pdf_status dummy, *st = status ? status : &dummy;
    size_t lim = len < 1024 ? len : 1024, i = 0;
    const uint8_t *p = data;
    while (i + 5 <= lim && memcmp(p + i, "%PDF-", 5)) i++;
    if (i + 5 > lim) { *st = PDF_NOT_PDF; return NULL; }
    Doc *d = xcalloc(1, sizeof *d);
    d->len = len - i;                                /* offsets count from the header */
    d->data = xmalloc(d->len + 1);
    memcpy(d->data, p + i, d->len); d->data[d->len] = 0;
    int ok = doc_load(d);
    if (ok == 1) { *st = PDF_OK; return d; }
    *st = ok < 0 ? PDF_ENCRYPTED : PDF_DAMAGED;
    pdf_close(d);
    return NULL;
}
void pdf_close(Doc *d) {
    if (!d) return;
    for (int i = 0; i < d->nfonts; i++) font_free(d->fonts[i]);
    for (int i = 0; i < d->nostm; i++) if (d->ostm[i]) { free(d->ostm[i]->nums); free(d->ostm[i]->offs); free(d->ostm[i]->data.p); free(d->ostm[i]); }
    free(d->fonts); free(d->ostm); free(d->xref); free(d->pages); free(d->data);
    arena_free(&d->ar);
    free(d);
}
