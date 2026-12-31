/* Font programs: TrueType, CFF (bare or in OpenType) and Type 1. */
#include "internal.h"
#include <math.h>
#include <stdio.h>

typedef struct { const uint8_t *p; size_t n; } Span;
typedef struct { const uint8_t *off, *data, *end; int count, osz; } Idx;
typedef struct { Idx subrs; double defw, nomw; Mat m; int has_m; } Priv;

enum { K_TT, K_CFF, K_T1 };

struct FontFile {
    int kind, nglyphs;
    const uint8_t *p; size_t n;
    /* sfnt */
    Span glyf, loca, hmtx, cmap, post;
    int upem, longloca, nhm;
    /* CFF */
    Idx cs, gsubr, str;
    Priv *priv; int npriv;
    Span fdsel;
    uint16_t *charset; int cid;
    int enc[256];                  /* code -> gid, -1 none */
    Mat m;
    /* Type 1 */
    uint8_t *own, *clear;
    char **name; Span *chars;
    Span *t1sub; int nt1sub;
    char *encname[256];
};

static unsigned u8(Span s, size_t o) { return o < s.n ? s.p[o] : 0; }
static unsigned u16(Span s, size_t o) { return u8(s, o) << 8 | u8(s, o + 1); }
static int s16(Span s, size_t o) { return (int16_t)u16(s, o); }
static uint32_t u32(Span s, size_t o) { return (uint32_t)u16(s, o) << 16 | u16(s, o + 2); }

/* ---- TrueType -------------------------------------------------------- */

static Span table(const FontFile *f, size_t base, const char *tag) {
    Span all = { f->p, f->n }, r = { NULL, 0 };
    int n = (int)u16(all, base + 4);
    for (int i = 0; i < n; i++) {
        size_t e = base + 12 + 16 * (size_t)i;
        if (e + 16 > f->n) break;
        if (memcmp(f->p + e, tag, 4)) continue;
        size_t o = u32(all, e + 8), len = u32(all, e + 12);
        if (o >= f->n) break;
        r.p = f->p + o; r.n = len > f->n - o ? f->n - o : len;
        break;
    }
    return r;
}
static int tt_loc(const FontFile *f, int g, size_t *a, size_t *b) {
    if (g < 0 || g >= f->nglyphs) return 0;
    if (f->longloca) { *a = u32(f->loca, 4 * (size_t)g); *b = u32(f->loca, 4 * (size_t)g + 4); }
    else { *a = 2 * (size_t)u16(f->loca, 2 * (size_t)g); *b = 2 * (size_t)u16(f->loca, 2 * (size_t)g + 2); }
    return *b > *a && *a < f->glyf.n;
}
static void tt_glyph(const FontFile *f, int g, Mat m, Path *out, int depth) {
    size_t a, b;
    if (depth > 6 || !tt_loc(f, g, &a, &b)) return;
    Span s = { f->glyf.p + a, (b > f->glyf.n ? f->glyf.n : b) - a };
    int nc = s16(s, 0);
    size_t o = 10;
    if (nc < 0) {
        for (int guard = 0; guard < 64; guard++) {
            unsigned fl = u16(s, o), gi = u16(s, o + 2);
            Mat t = mat_id;
            o += 4;
            if (o >= s.n) return;
            if (fl & 1) { t.e = s16(s, o); t.f = s16(s, o + 2); o += 4; }
            else { t.e = (int8_t)u8(s, o); t.f = (int8_t)u8(s, o + 1); o += 2; }
            if (!(fl & 2)) t.e = t.f = 0;
            if (fl & 8) { t.a = t.d = s16(s, o) / 16384.0; o += 2; }
            else if (fl & 0x40) { t.a = s16(s, o) / 16384.0; t.d = s16(s, o + 2) / 16384.0; o += 4; }
            else if (fl & 0x80) {
                t.a = s16(s, o) / 16384.0; t.b = s16(s, o + 2) / 16384.0;
                t.c = s16(s, o + 4) / 16384.0; t.d = s16(s, o + 6) / 16384.0; o += 8;
            }
            tt_glyph(f, (int)gi, mat_mul(t, m), out, depth + 1);
            if (!(fl & 0x20)) return;
        }
        return;
    }
    if (!nc) return;
    int np = (int)u16(s, o + 2 * (size_t)(nc - 1)) + 1;
    size_t ends = o;
    o += 2 * (size_t)nc;
    o += 2 + u16(s, o);
    if (o >= s.n || (size_t)np > s.n * 260) return;
    uint8_t *fl = xmalloc((size_t)np);
    double *xy = xmalloc(2 * (size_t)np * sizeof *xy);
    for (int i = 0; i < np; ) {
        uint8_t v = (uint8_t)u8(s, o++);
        int rep = v & 8 ? (int)u8(s, o++) : 0;
        do fl[i++] = v; while (rep-- && i < np);
    }
    for (int ax = 0; ax < 2; ax++) {
        int sh = ax ? 4 : 2, same = ax ? 32 : 16, v = 0;
        for (int i = 0; i < np; i++) {
            if (fl[i] & sh) { int d = (int)u8(s, o++); v += fl[i] & same ? d : -d; }
            else if (!(fl[i] & same)) { v += s16(s, o); o += 2; }
            xy[2 * i + ax] = v;
        }
    }
    for (int i = 0; i < np; i++) mat_pt(m, xy[2 * i], xy[2 * i + 1], &xy[2 * i], &xy[2 * i + 1]);
    int st = 0;
    for (int c = 0; c < nc; c++) {
        int e = (int)u16(s, ends + 2 * (size_t)c);
        if (e >= np || e < st) break;
        int n = e - st + 1;
#define PX(i) xy[2 * (st + (i) % n)]
#define PY(i) xy[2 * (st + (i) % n) + 1]
#define ON(i) (fl[st + (i) % n] & 1)
        int first = 0;
        while (first < n && !ON(first)) first++;
        double sx, sy, cx, cy;
        if (first == n) { first = 0; sx = (PX(0) + PX(n - 1)) / 2; sy = (PY(0) + PY(n - 1)) / 2; first = -1; }
        else { sx = PX(first); sy = PY(first); }
        path_add(out, 'M', sx, sy);
        cx = sx; cy = sy;
        int total = first < 0 ? n : n - 1;
        for (int k = 1; k <= total; k++) {
            int i = first + k;
            if (ON(i)) { cx = PX(i); cy = PY(i); path_add(out, 'L', cx, cy); continue; }
            double qx = PX(i), qy = PY(i), ex, ey;
            if (k == total) { ex = sx; ey = sy; }
            else if (ON(i + 1)) { ex = PX(i + 1); ey = PY(i + 1); k++; }
            else { ex = (qx + PX(i + 1)) / 2; ey = (qy + PY(i + 1)) / 2; }
            path_quad(out, cx, cy, qx, qy, ex, ey);
            cx = ex; cy = ey;
        }
        path_add(out, 'Z', 0, 0);
        st = e + 1;
    }
    free(fl); free(xy);
}
static int cmap_lookup(Span t, uint32_t c) {
    unsigned fmt = u16(t, 0);
    if (fmt == 0) return c < 256 ? (int)u8(t, 6 + c) : 0;
    if (fmt == 6) { unsigned f = u16(t, 6), n = u16(t, 8); return c >= f && c < f + n ? (int)u16(t, 10 + 2 * (size_t)(c - f)) : 0; }
    if (fmt == 4) {
        size_t n = u16(t, 6) / 2;
        if (c > 0xffff) return 0;
        for (size_t i = 0; i < n; i++) {
            if (c > u16(t, 14 + 2 * i)) continue;
            unsigned st = u16(t, 16 + 2 * n + 2 * i);
            if (c < st) return 0;
            unsigned delta = u16(t, 16 + 4 * n + 2 * i), ro = u16(t, 16 + 6 * n + 2 * i);
            if (!ro) return (int)((c + delta) & 0xffff);
            unsigned g = u16(t, 16 + 6 * n + 2 * i + ro + 2 * (size_t)(c - st));
            return g ? (int)((g + delta) & 0xffff) : 0;
        }
        return 0;
    }
    if (fmt == 12) {
        uint32_t n = u32(t, 12);
        for (uint32_t i = 0; i < n && 16 + 12 * (size_t)i < t.n; i++) {
            size_t o = 16 + 12 * (size_t)i;
            uint32_t a = u32(t, o), b = u32(t, o + 4);
            if (c >= a && c <= b) return (int)(u32(t, o + 8) + c - a);
        }
    }
    return 0;
}
int ff_gid_cmap(const FontFile *f, int plat, int enc, uint32_t c) {
    int n = (int)u16(f->cmap, 2);
    for (int i = 0; i < n; i++) {
        size_t e = 4 + 8 * (size_t)i;
        if ((int)u16(f->cmap, e) != plat || (enc >= 0 && (int)u16(f->cmap, e + 2) != enc)) continue;
        size_t o = u32(f->cmap, e + 4);
        if (o >= f->cmap.n) continue;
        Span t = { f->cmap.p + o, f->cmap.n - o };
        return cmap_lookup(t, c);
    }
    return -1;
}
int ff_gid_unicode(const FontFile *f, uint32_t c) {
    static const int t[][2] = { {3,10},{3,1},{0,-1} };
    for (int i = 0; i < 3; i++) { int g = ff_gid_cmap(f, t[i][0], t[i][1], c); if (g > 0) return g; }
    return 0;
}
static int post_gid(const FontFile *f, const char *name) {
    if (u32(f->post, 0) != 0x20000) return -1;
    int n = (int)u16(f->post, 32);
    size_t ln = strlen(name), base = 34 + 2 * (size_t)n, o = base;
    int idx = 258, want = -1;
    for (; o < f->post.n; idx++) {
        size_t l = u8(f->post, o);
        if (l == ln && o + 1 + l <= f->post.n && !memcmp(f->post.p + o + 1, name, l)) { want = idx; break; }
        o += l + 1;
    }
    if (want < 0) return -1;
    for (int i = 0; i < n; i++) if ((int)u16(f->post, 34 + 2 * (size_t)i) == want) return i;
    return -1;
}

/* ---- CFF ------------------------------------------------------------- */

static const uint8_t *idx_read(Idx *x, const uint8_t *p, const uint8_t *end) {
    memset(x, 0, sizeof *x);
    if (!p || end - p < 2) return NULL;
    x->count = p[0] << 8 | p[1];
    if (!x->count) return p + 2;
    if (end - p < 3) return NULL;
    x->osz = p[2];
    if (x->osz < 1 || x->osz > 4 || end - p - 3 < (ptrdiff_t)(x->count + 1) * x->osz) { x->count = 0; return NULL; }
    x->off = p + 3;
    x->data = x->off + (size_t)(x->count + 1) * x->osz - 1;
    x->end = end;
    size_t last = 0;
    for (int i = 0; i < x->osz; i++) last = last << 8 | x->off[(size_t)x->count * x->osz + i];
    if (last > (size_t)(end - x->data)) return NULL;
    return x->data + last;
}
static Span idx_get(const Idx *x, int i) {
    Span r = { NULL, 0 };
    if (i < 0 || i >= x->count) return r;
    size_t a = 0, b = 0;
    for (int k = 0; k < x->osz; k++) { a = a << 8 | x->off[(size_t)i * x->osz + k]; b = b << 8 | x->off[(size_t)(i + 1) * x->osz + k]; }
    if (a < 1 || b < a || b > (size_t)(x->end - x->data)) return r;
    r.p = x->data + a; r.n = b - a;
    return r;
}
/* Finds an operator in a DICT; returns the operand count, or -1. */
static int dict_find(Span d, int op, double *v, int max) {
    double st[48]; int n = 0;
    for (size_t i = 0; i < d.n; ) {
        int b = d.p[i++];
        if (b <= 21) {
            if (b == 12) b = 1200 + (int)u8(d, i++);
            if (b == op) { for (int k = 0; k < n && k < max; k++) v[k] = st[k]; return n; }
            n = 0; continue;
        }
        double x = 0;
        if (b == 28) { x = s16(d, i); i += 2; }
        else if (b == 29) { x = (int32_t)u32(d, i); i += 4; }
        else if (b == 30) {
            char t[64]; int k = 0, done = 0;
            while (!done && i < d.n) {
                int q = d.p[i++];
                for (int h = 4; h >= 0 && !done; h -= 4) {
                    int c = q >> h & 15;
                    if (c == 15) done = 1;
                    else if (k < 60) {
                        if (c == 12) { t[k++] = 'E'; t[k++] = '-'; }
                        else t[k++] = "0123456789.E\0 -"[c];
                    }
                }
            }
            t[k] = 0; x = strtod(t, NULL);
        }
        else if (b >= 32 && b <= 246) x = b - 139;
        else if (b >= 247 && b <= 250) x = (b - 247) * 256 + (int)u8(d, i++) + 108;
        else if (b >= 251 && b <= 254) x = -(b - 251) * 256 - (int)u8(d, i++) - 108;
        if (n < 48) st[n++] = x;
    }
    return -1;
}
static const char *cff_string(const FontFile *f, int sid, char *tmp, size_t cap) {
    if (sid < 391) return cff_std_string(sid);
    Span s = idx_get(&f->str, sid - 391);
    if (!s.p || s.n >= cap) return NULL;
    memcpy(tmp, s.p, s.n); tmp[s.n] = 0;
    return tmp;
}
static void read_priv(Span all, Span dict, Priv *pr) {
    double v[6];
    memset(pr, 0, sizeof *pr);
    if (dict_find(dict, 1207, v, 6) == 6) { Mat m = { v[0], v[1], v[2], v[3], v[4], v[5] }; pr->m = m; pr->has_m = 1; }
    if (dict_find(dict, 18, v, 2) != 2) return;
    double size = v[0], off = v[1];
    if (size < 0 || off < 0 || off + size > (double)all.n) return;
    Span p = { all.p + (size_t)off, (size_t)size };
    if (dict_find(p, 20, v, 1) == 1) pr->defw = v[0];
    if (dict_find(p, 21, v, 1) == 1) pr->nomw = v[0];
    if (dict_find(p, 19, v, 1) == 1 && v[0] > 0 && off + v[0] < (double)all.n)
        idx_read(&pr->subrs, p.p + (size_t)v[0], all.p + all.n);
}
static int cff_open(FontFile *f, Span c) {
    if (c.n < 4) return 0;
    const uint8_t *end = c.p + c.n, *p;
    Idx names, tops;
    p = idx_read(&names, c.p + c.p[2], end);
    p = idx_read(&tops, p, end);
    p = idx_read(&f->str, p, end);
    idx_read(&f->gsubr, p, end);
    Span top = idx_get(&tops, 0);
    double v[6];
    if (!top.p || dict_find(top, 17, v, 1) != 1 || v[0] <= 0 || v[0] >= (double)c.n) return 0;
    idx_read(&f->cs, c.p + (size_t)v[0], end);
    f->nglyphs = f->cs.count;
    if (!f->nglyphs) return 0;
    int hasm = dict_find(top, 1207, v, 6) == 6;
    Mat m = { 0.001, 0, 0, 0.001, 0, 0 }, tm = { v[0], v[1], v[2], v[3], v[4], v[5] };
    f->m = hasm ? tm : m;
    f->cid = dict_find(top, 1230, v, 3) >= 0;
    if (f->cid) {
        Idx fda;
        if (dict_find(top, 1236, v, 1) == 1 && v[0] > 0 && v[0] < (double)c.n) {
            idx_read(&fda, c.p + (size_t)v[0], end);
            f->npriv = fda.count;
            f->priv = xcalloc(fda.count, sizeof *f->priv);
            for (int i = 0; i < fda.count; i++) read_priv(c, idx_get(&fda, i), &f->priv[i]);
        }
        if (dict_find(top, 1237, v, 1) == 1 && v[0] > 0 && v[0] < (double)c.n) {
            f->fdsel.p = c.p + (size_t)v[0]; f->fdsel.n = c.n - (size_t)v[0];
        }
        /* With a font matrix in the FDs, the top one defaults to identity. */
        if (!hasm && f->npriv && f->priv[0].has_m) f->m = mat_id;
    }
    if (!f->npriv) { f->npriv = 1; f->priv = xcalloc(1, sizeof *f->priv); if (!f->cid) read_priv(c, top, f->priv); f->priv[0].has_m = 0; }
    f->charset = xcalloc(f->nglyphs, sizeof *f->charset);
    int cso = dict_find(top, 15, v, 1) == 1 ? (int)v[0] : 0;
    if (cso <= 2) for (int i = 0; i < f->nglyphs; i++) f->charset[i] = (uint16_t)i;
    else {
        size_t o = (size_t)cso;
        unsigned fmt = u8(c, o++);
        for (int g = 1; g < f->nglyphs && o < c.n; ) {
            unsigned sid = u16(c, o), left = 0;
            o += 2;
            if (fmt == 1) left = u8(c, o++);
            else if (fmt == 2) { left = u16(c, o); o += 2; }
            for (unsigned k = 0; k <= left && g < f->nglyphs; k++) f->charset[g++] = (uint16_t)(sid + k);
        }
    }
    for (int i = 0; i < 256; i++) f->enc[i] = -1;
    int eo = dict_find(top, 16, v, 1) == 1 ? (int)v[0] : 0;
    if (f->cid) return 1;
    if (eo <= 1) {
        for (int i = 0; i < 256; i++) { const char *nm = encoding_name("StandardEncoding", i); if (nm) f->enc[i] = ff_gid_by_name(f, nm); }
    } else {
        size_t o = (size_t)eo;
        unsigned fmt = u8(c, o++), n = u8(c, o++);
        int g = 1;
        for (unsigned i = 0; i < n; i++) {
            unsigned code = u8(c, o++), left = (fmt & 127) ? u8(c, o++) : 0;
            for (unsigned k = 0; k <= left; k++, g++) if (code + k < 256 && g < f->nglyphs) f->enc[code + k] = g;
        }
        if (fmt & 128) {
            n = u8(c, o++);
            for (unsigned i = 0; i < n; i++, o += 3) {
                unsigned sid = u16(c, o + 1);
                for (g = 0; g < f->nglyphs; g++) if (f->charset[g] == sid) { f->enc[u8(c, o)] = g; break; }
            }
        }
    }
    return 1;
}

/* Shared state of the Type 1 and Type 2 charstring interpreters. */
typedef struct {
    FontFile *f; Path *out; Priv *pr;
    double st[256]; int n;
    double x, y, dx, dy;
    int hints, open, first, done, steps;
    double ps[32]; int nps, flex; double fx[16]; int nfx;   /* Type 1 only */
    double sbx, w;
} CS;

static void cs_move(CS *c, double dx, double dy) {
    if (c->open) path_add(c->out, 'Z', 0, 0);
    c->open = 1;
    c->x += dx; c->y += dy;
    path_add(c->out, 'M', c->x + c->dx, c->y + c->dy);
}
static void cs_line(CS *c, double dx, double dy) {
    c->x += dx; c->y += dy;
    path_add(c->out, 'L', c->x + c->dx, c->y + c->dy);
}
static void cs_curve(CS *c, double a, double b, double d, double e, double g, double h) {
    double x1 = c->x + a, y1 = c->y + b, x2 = x1 + d, y2 = y1 + e;
    c->x = x2 + g; c->y = y2 + h;
    path_curve(c->out, x1 + c->dx, y1 + c->dy, x2 + c->dx, y2 + c->dy, c->x + c->dx, c->y + c->dy);
}
static void t2_run(CS *c, Span s, int depth);

static int fd_of(const FontFile *f, int g) {
    if (!f->fdsel.p) return 0;
    if (u8(f->fdsel, 0) == 0) return (int)u8(f->fdsel, 1 + (size_t)g);
    int n = (int)u16(f->fdsel, 1);
    for (int i = 0; i < n; i++) {
        size_t o = 3 + 3 * (size_t)i;
        if (g >= (int)u16(f->fdsel, o) && g < (int)u16(f->fdsel, o + 3)) return (int)u8(f->fdsel, o + 2);
    }
    return 0;
}
static double t2_glyph(FontFile *f, int g, double dx, double dy, Path *out, int depth) {
    CS *c = xcalloc(1, sizeof *c);
    int fd = fd_of(f, g);
    c->f = f; c->out = out; c->dx = dx; c->dy = dy; c->first = 1;
    c->pr = &f->priv[fd < f->npriv ? fd : 0];
    c->w = c->pr->defw;
    t2_run(c, idx_get(&f->cs, g), depth);
    if (c->open) path_add(out, 'Z', 0, 0);
    double w = c->w;
    free(c);
    return w;
}
static Span subr(const Idx *x, double n) {
    int bias = x->count < 1240 ? 107 : x->count < 33900 ? 1131 : 32768;
    return idx_get(x, (int)n + bias);
}
/* The first operator may carry the advance width as an extra operand. */
static void t2_width(CS *c, int has) { if (c->first && has) c->w = c->pr->nomw + c->st[0]; }
static void t2_run(CS *c, Span s, int depth) {
    double *st = c->st;
    if (depth > 12) return;
    for (size_t i = 0; i < s.n && !c->done; ) {
        int b = s.p[i++];
        if (++c->steps > 200000) { c->done = 1; return; }
        if (b >= 32 || b == 28) {
            double v;
            if (b == 28) { v = s16(s, i); i += 2; }
            else if (b <= 246) v = b - 139;
            else if (b <= 250) v = (b - 247) * 256 + (int)u8(s, i++) + 108;
            else if (b <= 254) v = -(b - 251) * 256 - (int)u8(s, i++) - 108;
            else { v = (int32_t)u32(s, i) / 65536.0; i += 4; }
            if (c->n < 200) st[c->n++] = v;
            continue;
        }
        int n = c->n, k = 0;
        /* st is zeroed above n before use so short operand lists are harmless. */
        for (int z = n; z < n + 8; z++) st[z] = 0;
        switch (b) {
        case 1: case 3: case 18: case 23: t2_width(c, n & 1); c->hints += n / 2; c->first = 0; c->n = 0; break;
        case 19: case 20: t2_width(c, n & 1); c->hints += n / 2; c->first = 0; c->n = 0; i += (size_t)(c->hints + 7) / 8; break;
        case 21: t2_width(c, n > 2); k = n > 2 ? n - 2 : 0; cs_move(c, st[k], st[k + 1]); c->first = 0; c->n = 0; break;
        case 22: t2_width(c, n > 1); k = n > 1 ? n - 1 : 0; cs_move(c, st[k], 0); c->first = 0; c->n = 0; break;
        case 4: t2_width(c, n > 1); k = n > 1 ? n - 1 : 0; cs_move(c, 0, st[k]); c->first = 0; c->n = 0; break;
        case 5: for (; k + 1 < n; k += 2) cs_line(c, st[k], st[k + 1]); c->n = 0; break;
        case 6: case 7: {
            int h = b == 6;
            for (; k < n; k++, h = !h) cs_line(c, h ? st[k] : 0, h ? 0 : st[k]);
            c->n = 0; break;
        }
        case 8: case 24:
            for (; k + 5 < n; k += 6) cs_curve(c, st[k], st[k+1], st[k+2], st[k+3], st[k+4], st[k+5]);
            if (b == 24 && k + 1 < n) cs_line(c, st[k], st[k + 1]);
            c->n = 0; break;
        case 25:
            for (; k + 7 < n; k += 2) cs_line(c, st[k], st[k + 1]);
            if (k + 5 < n) cs_curve(c, st[k], st[k+1], st[k+2], st[k+3], st[k+4], st[k+5]);
            c->n = 0; break;
        case 26: {
            double d = 0;
            if (n & 1) d = st[k++];
            for (; k + 3 < n; k += 4) { cs_curve(c, d, st[k], st[k+1], st[k+2], 0, st[k+3]); d = 0; }
            c->n = 0; break;
        }
        case 27: {
            double d = 0;
            if (n & 1) d = st[k++];
            for (; k + 3 < n; k += 4) { cs_curve(c, st[k], d, st[k+1], st[k+2], st[k+3], 0); d = 0; }
            c->n = 0; break;
        }
        case 30: case 31: {
            int h = b == 31;
            for (; k + 3 < n; k += 4, h = !h) {
                double last = n - k == 5 ? st[k + 4] : 0;
                if (h) cs_curve(c, st[k], 0, st[k+1], st[k+2], last, st[k+3]);
                else cs_curve(c, 0, st[k], st[k+1], st[k+2], st[k+3], last);
            }
            c->n = 0; break;
        }
        case 10: if (n) { c->n--; t2_run(c, subr(&c->pr->subrs, st[n - 1]), depth + 1); } break;
        case 29: if (n) { c->n--; t2_run(c, subr(&c->f->gsubr, st[n - 1]), depth + 1); } break;
        case 11: return;
        case 14:
            t2_width(c, n == 1 || n == 5);
            if (n >= 4 && depth < 8) {          /* accented character */
                const char *bn = encoding_name("StandardEncoding", (int)st[n - 2]);
                const char *an = encoding_name("StandardEncoding", (int)st[n - 1]);
                int bg = bn ? ff_gid_by_name(c->f, bn) : -1, ag = an ? ff_gid_by_name(c->f, an) : -1;
                if (bg >= 0) t2_glyph(c->f, bg, 0, 0, c->out, depth + 6);
                if (ag >= 0) t2_glyph(c->f, ag, st[n - 4], st[n - 3], c->out, depth + 6);
            }
            c->done = 1; return;
        case 12: {
            int e = (int)u8(s, i++);
            if (e == 35 && n >= 12) {
                cs_curve(c, st[0], st[1], st[2], st[3], st[4], st[5]);
                cs_curve(c, st[6], st[7], st[8], st[9], st[10], st[11]);
            } else if (e == 34 && n >= 7) {
                cs_curve(c, st[0], 0, st[1], st[2], st[3], 0);
                cs_curve(c, st[4], 0, st[5], -st[2], st[6], 0);
            } else if (e == 36 && n >= 9) {
                cs_curve(c, st[0], st[1], st[2], st[3], st[4], 0);
                cs_curve(c, st[5], 0, st[6], st[7], st[8], -(st[1] + st[3] + st[7]));
            } else if (e == 37 && n >= 11) {
                double dx = st[0] + st[2] + st[4] + st[6] + st[8], dy = st[1] + st[3] + st[5] + st[7] + st[9];
                int h = fabs(dx) > fabs(dy);
                cs_curve(c, st[0], st[1], st[2], st[3], st[4], st[5]);
                cs_curve(c, st[6], st[7], st[8], st[9], h ? st[10] : -dx, h ? -dy : st[10]);
            }
            c->n = 0; break;
        }
        default: c->n = 0;
        }
    }
}

/* ---- Type 1 ---------------------------------------------------------- */

static void t1_decrypt(uint8_t *p, size_t n, unsigned r) {
    for (size_t i = 0; i < n; i++) { uint8_t c = p[i]; p[i] = (uint8_t)(c ^ (r >> 8)); r = ((c + r) * 52845 + 22719) & 0xffff; }
}
static const char *t1_find(const char *p, const char *end, const char *s) {
    size_t n = strlen(s);
    for (; p + n <= end; p++) if (*p == *s && !memcmp(p, s, n)) return p;
    return NULL;
}
static int ishex(int c) { return (c >= '0' && c <= '9') || ((c | 32) >= 'a' && (c | 32) <= 'f'); }

static char *dupn(const char *s, size_t n) { char *r = xmalloc(n + 1); memcpy(r, s, n); r[n] = 0; return r; }

static int t1_open(FontFile *f) {
    /* Strip PFB segment headers. */
    Buf b = {0};
    if (f->n > 6 && f->p[0] == 0x80) {
        size_t i = 0;
        while (i + 6 <= f->n && f->p[i] == 0x80 && f->p[i + 1] != 3) {
            size_t l = f->p[i + 2] | (size_t)f->p[i + 3] << 8 | (size_t)f->p[i + 4] << 16 | (size_t)f->p[i + 5] << 24;
            i += 6;
            if (l > f->n - i) l = f->n - i;
            buf_put(&b, f->p + i, l); i += l;
        }
    } else buf_put(&b, f->p, f->n);
    buf_byte(&b, 0);
    f->clear = b.p;
    const char *p = (char *)b.p, *end = p + b.n - 1;
    const char *ee = t1_find(p, end, "eexec");
    if (!ee) return 0;
    const char *q = ee + 5;
    while (q < end && (*q == ' ' || *q == '\r' || *q == '\n' || *q == '\t')) q++;
    Buf e = {0};
    int hex = 1;
    for (int i = 0; i < 4 && q + i < end; i++) if (!ishex((uint8_t)q[i])) hex = 0;
    if (hex) {
        int hi = -1;
        for (; q < end; q++) {
            int c = *q;
            if (!ishex(c)) continue;
            int v = c <= '9' ? c - '0' : (c | 32) - 'a' + 10;
            if (hi < 0) hi = v; else { buf_byte(&e, hi * 16 + v); hi = -1; }
        }
    } else buf_put(&e, q, (size_t)(end - q));
    t1_decrypt(e.p, e.n, 55665);
    buf_byte(&e, 0);
    f->own = e.p;
    const char *d = (char *)e.p, *dend = d + e.n - 1, *r;
    f->m = (Mat){ 0.001, 0, 0, 0.001, 0, 0 };
    if ((r = t1_find(p, ee, "/FontMatrix")) && (r = memchr(r, '[', (size_t)(ee - r)))) {
        Mat m;
        if (sscanf(r + 1, "%lf %lf %lf %lf %lf %lf", &m.a, &m.b, &m.c, &m.d, &m.e, &m.f) == 6 && m.a != 0) f->m = m;
    }
    if ((r = t1_find(p, ee, "/Encoding"))) {
        const char *def = t1_find(r, ee, "def"), *sd = t1_find(r, ee, "StandardEncoding");
        if (sd && def && sd < def) {
            for (int i = 0; i < 256; i++) { const char *nm = encoding_name("StandardEncoding", i); if (nm) f->encname[i] = dupn(nm, strlen(nm)); }
        } else while ((r = t1_find(r, ee, "dup"))) {
            char nm[80]; int code;
            r += 3;
            if (sscanf(r, " %d /%79[^ \t\r\n/]", &code, nm) == 2 && code >= 0 && code < 256) {
                free(f->encname[code]); f->encname[code] = dupn(nm, strlen(nm));
            }
            const char *nl = r;
            while (nl < ee && *nl != '\n' && *nl != '\r') nl++;
            const char *stop = t1_find(r, nl, "readonly");
            if (stop) break;
        }
    }
    int leniv = 4;
    if ((r = t1_find(d, dend, "/lenIV"))) leniv = atoi(r + 6);
    if (leniv < 0 || leniv > 16) leniv = 0;
    const char *cs = t1_find(d, dend, "/CharStrings"), *sb = t1_find(d, dend, "/Subrs");
    if (!cs) return 0;
    if (sb) {
        int n = atoi(sb + 6);
        if (n > 0 && n < 65536) {
            f->nt1sub = n; f->t1sub = xcalloc(n, sizeof *f->t1sub);
            r = sb;
            while ((r = t1_find(r, dend, "dup")) && (cs < sb || r < cs)) {
                char *z; long i = strtol(r + 3, &z, 10), l = strtol(z, &z, 10);
                while (z < dend && *z == ' ') z++;
                while (z < dend && *z != ' ') z++;               /* RD or -| */
                if (z == r + 3 || l < 0 || l > dend - z - 1) { r += 3; continue; }
                z++;
                if (i >= 0 && i < n && l >= leniv && !f->t1sub[i].p) {
                    t1_decrypt((uint8_t *)z, (size_t)l, 4330);
                    f->t1sub[i].p = (uint8_t *)z + leniv; f->t1sub[i].n = (size_t)(l - leniv);
                }
                r = z + l;
            }
            /* Binary data may contain "/CharStrings"-like text only by chance. */
        }
    }
    int cap = 0;
    r = memchr(cs + 1, '/', (size_t)(dend - cs - 1));
    while (r && r < dend) {
        const char *ne = r + 1;
        while (ne < dend && !is_space((uint8_t)*ne)) ne++;
        char *z; long l = strtol(ne, &z, 10);
        if (z == ne) break;
        while (z < dend && *z == ' ') z++;
        while (z < dend && *z != ' ') z++;
        if (l < 0 || l > dend - z - 1) break;
        z++;
        if (f->nglyphs == cap) {
            cap = cap ? cap * 2 : 128;
            f->name = xrealloc(f->name, cap * sizeof *f->name); f->chars = xrealloc(f->chars, cap * sizeof *f->chars);
        }
        t1_decrypt((uint8_t *)z, (size_t)l, 4330);
        f->name[f->nglyphs] = dupn(r + 1, (size_t)(ne - r - 1));
        f->chars[f->nglyphs].p = (uint8_t *)z + leniv;
        f->chars[f->nglyphs++].n = l > leniv ? (size_t)(l - leniv) : 0;
        r = z + l;
        while (r < dend && *r != '/' && t1_find(r, r + 4 < dend ? r + 4 : dend, "end") != r) r++;
        if (r < dend && *r != '/') break;
    }
    return f->nglyphs > 0;
}
static void t1_run(CS *c, Span s, int depth) {
    double *st = c->st;
    if (depth > 12) return;
    for (size_t i = 0; i < s.n && !c->done; ) {
        int b = s.p[i++];
        if (++c->steps > 200000) { c->done = 1; return; }
        if (b >= 32) {
            double v;
            if (b <= 246) v = b - 139;
            else if (b <= 250) v = (b - 247) * 256 + (int)u8(s, i++) + 108;
            else if (b <= 254) v = -(b - 251) * 256 - (int)u8(s, i++) - 108;
            else { v = (int32_t)u32(s, i); i += 4; }
            if (c->n < 200) st[c->n++] = v;
            continue;
        }
        int n = c->n;
        for (int z = n; z < n + 8; z++) st[z] = 0;
        double mx = 0, my = 0; int mv = 0;
        switch (b) {
        case 4: my = st[0]; mv = 1; break;
        case 5: cs_line(c, st[0], st[1]); c->n = 0; break;
        case 6: cs_line(c, st[0], 0); c->n = 0; break;
        case 7: cs_line(c, 0, st[0]); c->n = 0; break;
        case 8: cs_curve(c, st[0], st[1], st[2], st[3], st[4], st[5]); c->n = 0; break;
        case 9: if (c->open) path_add(c->out, 'Z', 0, 0); c->open = 0; c->n = 0; break;
        case 10:
            if (n) {
                int k = (int)st[n - 1];
                c->n--;
                if (k >= 0 && k < c->f->nt1sub) t1_run(c, c->f->t1sub[k], depth + 1);
            }
            break;
        case 11: return;
        case 13: c->sbx = st[0]; c->x = st[0]; c->y = 0; c->w = st[1]; c->n = 0; break;
        case 14: c->done = 1; return;
        case 21: mx = st[0]; my = st[1]; mv = 1; break;
        case 22: mx = st[0]; mv = 1; break;
        case 30: cs_curve(c, 0, st[0], st[1], st[2], st[3], 0); c->n = 0; break;
        case 31: cs_curve(c, st[0], 0, st[1], st[2], 0, st[3]); c->n = 0; break;
        case 12: {
            int e = (int)u8(s, i++);
            if (e == 6 && n >= 5) {             /* seac: asb adx ady bchar achar */
                const char *bn = encoding_name("StandardEncoding", (int)st[3]), *an = encoding_name("StandardEncoding", (int)st[4]);
                double ox = c->sbx - st[0] + st[1], oy = st[2];
                int g[2] = { bn ? ff_gid_by_name(c->f, bn) : -1, an ? ff_gid_by_name(c->f, an) : -1 };
                for (int k = 0; k < 2 && depth < 6; k++) if (g[k] >= 0) {
                    CS *q = xcalloc(1, sizeof *q);
                    q->f = c->f; q->out = c->out;
                    if (k) { q->dx = ox; q->dy = oy; }
                    t1_run(q, c->f->chars[g[k]], depth + 6);
                    if (q->open) path_add(c->out, 'Z', 0, 0);
                    free(q);
                }
                c->done = 1; return;
            } else if (e == 7) { c->sbx = c->x = st[0]; c->y = st[1]; c->w = st[2]; c->n = 0; }
            else if (e == 12) { if (n >= 2) { st[n - 2] = st[n - 1] ? st[n - 2] / st[n - 1] : 0; c->n--; } }
            else if (e == 16) {                 /* callothersubr */
                if (n < 2) { c->n = 0; break; }
                int sub = (int)st[n - 1], na = (int)st[n - 2];
                c->n -= 2;
                if (na < 0 || na > c->n) na = c->n;
                c->nps = 0;
                if (sub == 1) { c->flex = 1; c->nfx = 0; }
                else if (sub == 0 && c->flex) {
                    double *q = c->fx;
                    c->flex = 0;
                    if (c->nfx >= 14) {         /* point 0 is the reference point */
                        double d[14]; memcpy(d, q, sizeof d);
                        d[2] += d[0]; d[3] += d[1];
                        cs_curve(c, d[2], d[3], d[4], d[5], d[6], d[7]);
                        cs_curve(c, d[8], d[9], d[10], d[11], d[12], d[13]);
                    }
                    c->ps[c->nps++] = c->y; c->ps[c->nps++] = c->x;
                    c->n -= na; break;
                }
                else if (sub == 3) { c->ps[c->nps++] = 3; c->n -= na; break; }
                for (int k = 0; k < na && c->nps < 32; k++) c->ps[c->nps++] = st[c->n - 1 - k];
                c->n -= na;
            }
            else if (e == 17) { if (c->n < 200) st[c->n++] = c->nps ? c->ps[--c->nps] : 0; }
            else if (e == 33) c->n = 0;         /* setcurrentpoint: already there */
            else c->n = 0;
            break;
        }
        default: c->n = 0;
        }
        if (mv) {
            if (c->flex) { if (c->nfx <= 12) { c->fx[c->nfx++] = mx; c->fx[c->nfx++] = my; } }
            else cs_move(c, mx, my);
            c->n = 0;
        }
    }
}

/* ---- common interface ------------------------------------------------ */

FontFile *fontfile_open(const uint8_t *p, size_t n) {
    if (!p || n < 8) return NULL;
    FontFile *f = xcalloc(1, sizeof *f);
    f->p = p; f->n = n; f->upem = 1000;
    Span all = { p, n };
    size_t base = 0;
    int ok = 0;
    if (!memcmp(p, "ttcf", 4)) base = u32(all, 12);
    uint32_t tag = u32(all, base);
    if (tag == 0x00010000 || tag == 0x74727565 || tag == 0x4f54544f) {
        Span head = table(f, base, "head"), hhea = table(f, base, "hhea"), maxp = table(f, base, "maxp"), cff = table(f, base, "CFF ");
        f->hmtx = table(f, base, "hmtx"); f->cmap = table(f, base, "cmap"); f->post = table(f, base, "post");
        f->glyf = table(f, base, "glyf"); f->loca = table(f, base, "loca");
        if (head.p) { f->upem = (int)u16(head, 18); f->longloca = u16(head, 50) != 0; }
        if (f->upem < 16) f->upem = 1000;
        f->nhm = (int)u16(hhea, 34);
        if (cff.p) { f->kind = K_CFF; ok = cff_open(f, cff); }
        else {
            f->kind = K_TT;
            f->nglyphs = (int)u16(maxp, 4);
            int most = (int)(f->loca.n / (f->longloca ? 4 : 2)) - 1;
            if (!maxp.p || f->nglyphs > most) f->nglyphs = most;
            ok = f->glyf.p && f->nglyphs > 0;
        }
    } else if (p[0] == 0x80 || (p[0] == '%' && p[1] == '!')) { f->kind = K_T1; ok = t1_open(f); }
    else if (p[0] == 1) { f->kind = K_CFF; ok = cff_open(f, all); }
    if (!ok) { fontfile_free(f); return NULL; }
    return f;
}
void fontfile_free(FontFile *f) {
    if (!f) return;
    if (f->name) for (int i = 0; i < f->nglyphs; i++) free(f->name[i]);
    for (int i = 0; i < 256; i++) free(f->encname[i]);
    free(f->name); free(f->chars); free(f->t1sub); free(f->own); free(f->clear);
    free(f->priv); free(f->charset); free(f);
}
int ff_is_truetype(const FontFile *f) { return f->kind == K_TT; }
int ff_is_cid(const FontFile *f) { return f->kind == K_CFF && f->cid; }
int ff_glyphs(const FontFile *f) { return f->nglyphs; }

int ff_gid_by_name(const FontFile *f, const char *name) {
    if (f->kind == K_TT) return post_gid(f, name);
    if (f->kind == K_T1) { for (int i = 0; i < f->nglyphs; i++) if (!strcmp(f->name[i], name)) return i; return -1; }
    if (f->cid) return -1;
    char tmp[128];
    for (int i = 0; i < f->nglyphs; i++) {
        const char *s = cff_string(f, f->charset[i], tmp, sizeof tmp);
        if (s && !strcmp(s, name)) return i;
    }
    return -1;
}
int ff_gid_by_cid(const FontFile *f, int cid) {
    if (!ff_is_cid(f)) return cid;
    if (cid < f->nglyphs && f->charset[cid] == cid) return cid;
    for (int i = 0; i < f->nglyphs; i++) if (f->charset[i] == cid) return i;
    return 0;
}
int ff_gid_builtin(const FontFile *f, int code) {
    if (code < 0 || code > 255) return -1;
    if (f->kind == K_CFF) return f->enc[code];
    if (f->kind == K_T1) return f->encname[code] ? ff_gid_by_name(f, f->encname[code]) : -1;
    return -1;
}
int ff_outline(FontFile *f, int g, Path *out) {
    if (g < 0 || g >= f->nglyphs) return 0;
    if (f->kind == K_TT) { double s = 1.0 / f->upem; Mat m = { s, 0, 0, s, 0, 0 }; tt_glyph(f, g, m, out, 0); return 1; }
    Path t = {0};
    Mat m = f->m;
    if (f->kind == K_CFF) {
        int fd = fd_of(f, g);
        if (fd < f->npriv && f->priv[fd].has_m) m = mat_mul(f->priv[fd].m, f->m);
        t2_glyph(f, g, 0, 0, &t, 0);
    } else {
        CS *c = xcalloc(1, sizeof *c);
        c->f = f; c->out = &t;
        t1_run(c, f->chars[g], 0);
        if (c->open) path_add(&t, 'Z', 0, 0);
        free(c);
    }
    path_append(out, &t, m);
    path_free(&t);
    return 1;
}
/* Advance width as a fraction of the text size, or -1 when unknown. */
double ff_advance(FontFile *f, int g) {
    if (g < 0) return -1;
    if (f->hmtx.p && f->nhm) {
        if (g >= f->nhm) g = f->nhm - 1;
        return (double)u16(f->hmtx, 4 * (size_t)g) / f->upem;
    }
    if (f->kind == K_TT || g >= f->nglyphs) return -1;
    Path t = {0};
    double w, k = f->m.a;
    if (f->kind == K_CFF) {
        int fd = fd_of(f, g);
        if (fd < f->npriv && f->priv[fd].has_m) k *= f->priv[fd].m.a;
        w = t2_glyph(f, g, 0, 0, &t, 0);
    } else {
        CS *c = xcalloc(1, sizeof *c);
        c->f = f; c->out = &t;
        t1_run(c, f->chars[g], 0);
        w = c->w;
        free(c);
    }
    path_free(&t);
    w *= k;
    return w >= 0 && w < 10 ? w : -1;
}
