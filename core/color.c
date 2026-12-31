/* PDF functions and colour spaces. */
#include "color.h"
#include <math.h>

/* ---- functions ------------------------------------------------------- */

typedef struct Op { int code; double v; struct Op *a, *b; int na, nb; } Op;
struct Func {
    int type, nin, nout;
    double dom[64], range[64]; int has_range;
    int size[8]; double enc[16], dec[64]; float *samp;          /* 0 */
    double c0[32], c1[32], n;                                   /* 2 */
    Func **sub; int nsub; double *bounds, *senc;                /* 3, or array */
    Op *ops; int nops;                                          /* 4 */
};
enum { F_ARRAY = 100 };
enum { O_NUM, O_IF, O_IFELSE, O_FIRST };
static const char *const opnames[] = { "abs","add","and","atan","bitshift","ceiling","copy","cos","cvi","cvr","div","dup",
    "eq","exch","exp","false","floor","ge","gt","idiv","index","le","ln","log","lt","mod","mul","ne","neg","not","or",
    "pop","roll","round","sin","sqrt","sub","true","truncate","xor" };
enum { ABS = O_FIRST, ADD, AND, ATAN, BITSHIFT, CEILING, COPY, COS, CVI, CVR, DIV, DUP, EQ, EXCH, EXP, FALSE_, FLOOR, GE, GT,
    IDIV, INDEX, LE, LN, LOG, LT, MOD, MUL, NE, NEG, NOT, OR, POP, ROLL, ROUND, SIN, SQRT, SUB, TRUE_, TRUNCATE, XOR };

static int getarr(Doc *d, Obj *o, double *v, int max) {
    if (o->t != T_ARR) return 0;
    int n = o->n < max ? o->n : max;
    for (int i = 0; i < n; i++) v[i] = num(arr_get(d, o, i), 0);
    return n;
}
static Op *parse_ps(Lex *l, Arena *ar, int *count, int depth) {
    Op tmp[256]; int n = 0;
    for (;;) {
        Obj *o = lex_obj(l, 0);
        if (!o || depth > 16) break;
        if (n >= 255) continue;
        if (is_num(o)) { tmp[n++] = (Op){ O_NUM, num(o, 0), 0, 0, 0, 0 }; continue; }
        if (o->t == T_BOOL) { tmp[n++] = (Op){ O_NUM, (double)o->u.i, 0, 0, 0, 0 }; continue; }
        if (o->t != T_OP) continue;
        if (!strcmp(o->u.s, "}")) break;
        if (!strcmp(o->u.s, "{")) {
            Op q = { -1, 0, 0, 0, 0, 0 };
            q.a = parse_ps(l, ar, &q.na, depth + 1);
            tmp[n++] = q; continue;
        }
        if (!strcmp(o->u.s, "if") && n >= 1) { tmp[n - 1].code = O_IF; continue; }
        if (!strcmp(o->u.s, "ifelse") && n >= 2) {
            tmp[n - 2].code = O_IFELSE; tmp[n - 2].b = tmp[n - 1].a; tmp[n - 2].nb = tmp[n - 1].na; n--; continue;
        }
        for (int i = 0; i < (int)(sizeof opnames / sizeof *opnames); i++)
            if (!strcmp(o->u.s, opnames[i])) { tmp[n++] = (Op){ O_FIRST + i, 0, 0, 0, 0, 0 }; break; }
    }
    Op *r = arena_alloc(ar, (n + 1) * sizeof *r);
    memcpy(r, tmp, n * sizeof *r);
    *count = n;
    return r;
}
Func *func_load(Doc *d, Arena *ar, Obj *o, int depth) {
    o = resolve(d, o);
    if (depth > 8) return NULL;
    Func *f = arena_alloc(ar, sizeof *f);
    if (o->t == T_ARR) {
        f->type = F_ARRAY; f->nsub = o->n > 32 ? 32 : o->n;
        f->sub = arena_alloc(ar, f->nsub * sizeof *f->sub + 1);
        for (int i = 0; i < f->nsub; i++) if (!(f->sub[i] = func_load(d, ar, o->u.a[i], depth + 1))) return NULL;
        f->nout = f->nsub;
        return f;
    }
    if (o->t != T_DICT && o->t != T_STREAM) return NULL;
    f->type = inum(dict_get(d, o, "FunctionType"), -1);
    f->nin = getarr(d, dict_get(d, o, "Domain"), f->dom, 64) / 2;
    f->nout = getarr(d, dict_get(d, o, "Range"), f->range, 64) / 2;
    f->has_range = f->nout > 0;
    if (f->nin < 1) return NULL;
    if (f->type == 0) {
        int bps = inum(dict_get(d, o, "BitsPerSample"), 8);
        double sz[8]; size_t total = 1;
        if (o->t != T_STREAM || f->nin > 8 || !f->nout || bps < 1 || bps > 32 || getarr(d, dict_get(d, o, "Size"), sz, 8) < f->nin) return NULL;
        for (int i = 0; i < f->nin; i++) {
            f->size[i] = (int)sz[i];
            if (f->size[i] < 1 || total > 1 << 24) return NULL;
            total *= (size_t)f->size[i];
        }
        total *= (size_t)f->nout;
        if (total > 1 << 26) return NULL;
        if (getarr(d, dict_get(d, o, "Encode"), f->enc, 16) < 2 * f->nin)
            for (int i = 0; i < f->nin; i++) { f->enc[2 * i] = 0; f->enc[2 * i + 1] = f->size[i] - 1; }
        if (getarr(d, dict_get(d, o, "Decode"), f->dec, 64) < 2 * f->nout) memcpy(f->dec, f->range, sizeof f->dec);
        Buf b = stream_decode(d, o, NULL);
        f->samp = arena_alloc(ar, total * sizeof *f->samp);
        size_t bitpos = 0;
        double max = pow(2, bps) - 1;
        for (size_t i = 0; i < total; i++) {
            uint64_t v = 0;
            for (int k = 0; k < bps; ) {
                size_t by = bitpos >> 3; int off = (int)(bitpos & 7), take = 8 - off;
                if (take > bps - k) take = bps - k;
                uint32_t c = by < b.n ? b.p[by] : 0;
                v = v << take | (c >> (8 - off - take) & ((1u << take) - 1));
                k += take; bitpos += (size_t)take;
            }
            f->samp[i] = (float)((double)v / max);
        }
        free(b.p);
    } else if (f->type == 2) {
        int a = getarr(d, dict_get(d, o, "C0"), f->c0, 32), b = getarr(d, dict_get(d, o, "C1"), f->c1, 32);
        if (!b) { f->c1[0] = 1; b = 1; }
        if (!a) a = b;
        f->nout = a < b ? a : b;
        f->n = num(dict_get(d, o, "N"), 1);
    } else if (f->type == 3) {
        Obj *fs = dict_get(d, o, "Functions");
        if (fs->t != T_ARR || !fs->n) return NULL;
        f->nsub = fs->n;
        f->sub = arena_alloc(ar, f->nsub * sizeof *f->sub);
        f->bounds = arena_alloc(ar, (f->nsub + 1) * sizeof(double));
        f->senc = arena_alloc(ar, 2 * f->nsub * sizeof(double));
        for (int i = 0; i < f->nsub; i++) if (!(f->sub[i] = func_load(d, ar, fs->u.a[i], depth + 1))) return NULL;
        getarr(d, dict_get(d, o, "Bounds"), f->bounds, f->nsub - 1);
        if (getarr(d, dict_get(d, o, "Encode"), f->senc, 2 * f->nsub) < 2 * f->nsub)
            for (int i = 0; i < f->nsub; i++) f->senc[2 * i + 1] = 1;
        f->nout = f->sub[0]->nout;
    } else if (f->type == 4) {
        if (o->t != T_STREAM || !f->nout) return NULL;
        Buf b = stream_decode(d, o, NULL);
        Lex l = { b.p, 0, b.n, ar, 0 };
        lex_obj(&l, 0);                              /* opening brace */
        f->ops = parse_ps(&l, ar, &f->nops, 0);
        free(b.p);
    } else return NULL;
    if (f->nout > 32) f->nout = 32;
    return f;
}
typedef struct { double s[128]; int n; } PS;
static void ps_run(PS *p, const Op *ops, int n) {
    double *s = p->s;
    for (int i = 0; i < n; i++) {
        const Op *o = &ops[i];
        if (p->n > 100) return;
#define NEED(k) if (p->n < (k)) return
#define A s[p->n - 2]
#define B s[p->n - 1]
#define BIN(e) { NEED(2); double r_ = (e); p->n--; B = r_; break; }
#define UN(e) { NEED(1); B = (e); break; }
        switch (o->code) {
        case O_NUM: s[p->n++] = o->v; break;
        case O_IF: { NEED(1); if (s[--p->n] != 0) ps_run(p, o->a, o->na); break; }
        case O_IFELSE: { NEED(1); if (s[--p->n] != 0) ps_run(p, o->a, o->na); else ps_run(p, o->b, o->nb); break; }
        case ABS: UN(fabs(B)) case ADD: BIN(A + B) case SUB: BIN(A - B) case MUL: BIN(A * B)
        case DIV: BIN(B != 0 ? A / B : 0) case IDIV: BIN(trunc(B) != 0 ? trunc(trunc(A) / trunc(B)) : 0)
        case MOD: BIN(trunc(B) != 0 ? fmod(trunc(A), trunc(B)) : 0)
        case AND: BIN((double)((int)A & (int)B)) case OR: BIN((double)((int)A | (int)B)) case XOR: BIN((double)((int)A ^ (int)B))
        case NOT: UN(B == 0) case NEG: UN(-B)
        case ATAN: BIN(fmod(atan2(A, B) * 57.29577951308232 + 360, 360))
        case BITSHIFT: BIN(B >= 0 ? (double)((int)A * (1 << ((int)B & 15))) : (double)((int)A >> ((int)-B & 15)))
        case CEILING: UN(ceil(B)) case FLOOR: UN(floor(B)) case ROUND: UN(floor(B + 0.5)) case TRUNCATE: case CVI: UN(trunc(B))
        case CVR: break;
        case COS: UN(cos(B / 57.29577951308232)) case SIN: UN(sin(B / 57.29577951308232)) case SQRT: UN(B > 0 ? sqrt(B) : 0)
        case LN: UN(B > 0 ? log(B) : 0) case LOG: UN(B > 0 ? log10(B) : 0) case EXP: BIN(pow(A, B))
        case EQ: BIN(A == B) case NE: BIN(A != B) case GT: BIN(A > B) case GE: BIN(A >= B) case LT: BIN(A < B) case LE: BIN(A <= B)
        case TRUE_: s[p->n++] = 1; break;
        case FALSE_: s[p->n++] = 0; break;
        case POP: NEED(1); p->n--; break;
        case DUP: { NEED(1); double v = B; s[p->n++] = v; break; }
        case EXCH: { NEED(2); double v = A; A = B; B = v; break; }
        case INDEX: { NEED(1); int k = (int)B; if (k >= 0 && k < p->n - 1) B = s[p->n - 2 - k]; break; }
        case COPY: { NEED(1); int k = (int)s[--p->n]; if (k < 0 || k > p->n || p->n + k > 120) return;
                     for (int j = 0; j < k; j++) s[p->n + j] = s[p->n - k + j];
                     p->n += k; break; }
        case ROLL: {
            NEED(2);
            int j = (int)B, k = (int)A; p->n -= 2;
            if (k < 1 || k > p->n) break;
            double t[128];
            j = ((j % k) + k) % k;
            memcpy(t, s + p->n - k, k * sizeof *t);
            for (int q = 0; q < k; q++) s[p->n - k + (q + j) % k] = t[q];
            break;
        }
        }
    }
#undef A
#undef B
}
static double lim(double v, double a, double b) { return v != v ? a : v < a ? a : v > b ? b : v; }

int func_eval(const Func *f, const double *in, int nin, double *out) {
    double x[32];
    if (f->type == F_ARRAY) {
        double t[32];
        for (int i = 0; i < f->nsub; i++) { t[0] = 0; func_eval(f->sub[i], in, nin, t); out[i] = t[0]; }
        return f->nsub;
    }
    for (int i = 0; i < f->nin && i < 32; i++) x[i] = lim(i < nin ? in[i] : 0, f->dom[2 * i], f->dom[2 * i + 1]);
    if (f->type == 0) {
        int lo[8]; double fr[8];
        for (int i = 0; i < f->nin; i++) {
            double a = f->dom[2 * i], b = f->dom[2 * i + 1];
            double e = b > a ? f->enc[2 * i] + (x[i] - a) * (f->enc[2 * i + 1] - f->enc[2 * i]) / (b - a) : f->enc[2 * i];
            e = lim(e, 0, f->size[i] - 1);
            lo[i] = (int)e;
            if (lo[i] > f->size[i] - 2) lo[i] = f->size[i] > 1 ? f->size[i] - 2 : 0;
            fr[i] = e - lo[i];
        }
        for (int j = 0; j < f->nout; j++) out[j] = 0;
        for (int c = 0; c < 1 << f->nin; c++) {
            double w = 1; size_t at = 0, st = 1;
            for (int i = 0; i < f->nin; i++) {
                int hi = c >> i & 1;
                w *= hi ? fr[i] : 1 - fr[i];
                int q = lo[i] + hi;
                if (q >= f->size[i]) q = f->size[i] - 1;
                at += st * (size_t)q; st *= (size_t)f->size[i];
            }
            if (w > 0) for (int j = 0; j < f->nout; j++) out[j] += w * f->samp[at * (size_t)f->nout + (size_t)j];
        }
        for (int j = 0; j < f->nout; j++) out[j] = f->dec[2 * j] + out[j] * (f->dec[2 * j + 1] - f->dec[2 * j]);
    } else if (f->type == 2) {
        double p = f->n == 1 ? x[0] : pow(x[0], f->n);
        for (int j = 0; j < f->nout; j++) out[j] = f->c0[j] + p * (f->c1[j] - f->c0[j]);
    } else if (f->type == 3) {
        int k = 0;
        while (k < f->nsub - 1 && x[0] >= f->bounds[k]) k++;
        double a = k ? f->bounds[k - 1] : f->dom[0], b = k < f->nsub - 1 ? f->bounds[k] : f->dom[1];
        double e0 = f->senc[2 * k], e1 = f->senc[2 * k + 1], t = b > a ? e0 + (x[0] - a) * (e1 - e0) / (b - a) : e0;
        func_eval(f->sub[k], &t, 1, out);
    } else {
        PS p; p.n = 0;
        for (int i = 0; i < f->nin && i < 32; i++) p.s[p.n++] = x[i];
        ps_run(&p, f->ops, f->nops);
        for (int j = 0; j < f->nout; j++) { int q = p.n - f->nout + j; out[j] = q >= 0 ? p.s[q] : 0; }
    }
    if (f->has_range) for (int j = 0; j < f->nout; j++) out[j] = lim(out[j], f->range[2 * j], f->range[2 * j + 1]);
    return f->nout;
}

/* ---- colour spaces --------------------------------------------------- */

static CSpace dev[] = {
    { .kind = CS_GRAY, .n = 1 }, { .kind = CS_RGB, .n = 3 }, { .kind = CS_CMYK, .n = 4 }, { .kind = CS_PATTERN, .n = 0 } };
CSpace *cspace_device(int n) { return n == 1 ? &dev[0] : n == 4 ? &dev[2] : n == 0 ? &dev[3] : &dev[1]; }

CSpace *cspace_load(Doc *d, Arena *ar, Obj *res, Obj *o, int depth) {
    o = resolve(d, o);
    if (depth > 8) return &dev[0];
    if (o->t == T_NAME) {
        const char *s = o->u.s;
        if (!strcmp(s, "DeviceGray") || !strcmp(s, "G") || !strcmp(s, "CalGray")) return &dev[0];
        if (!strcmp(s, "DeviceRGB") || !strcmp(s, "RGB") || !strcmp(s, "CalRGB")) return &dev[1];
        if (!strcmp(s, "DeviceCMYK") || !strcmp(s, "CMYK")) return &dev[2];
        if (!strcmp(s, "Pattern")) return &dev[3];
        Obj *r = dict_get(d, dict_get(d, res, "ColorSpace"), s);
        return r->t == T_NULL ? &dev[0] : cspace_load(d, ar, res, r, depth + 1);
    }
    if (o->t != T_ARR || !o->n) return &dev[0];
    Obj *k = arr_get(d, o, 0), *p = arr_get(d, o, 1);
    const char *s = k->t == T_NAME ? k->u.s : "";
    if (o->n == 1) return cspace_load(d, ar, res, k, depth + 1);
    if (!strcmp(s, "ICCBased")) {
        int n = inum(dict_get(d, p, "N"), 0);
        Obj *alt = dict_get(d, p, "Alternate");
        if (n != 1 && n != 3 && n != 4) return alt->t != T_NULL ? cspace_load(d, ar, res, alt, depth + 1) : &dev[1];
        return cspace_device(n);
    }
    if (!strcmp(s, "CalGray")) return &dev[0];
    if (!strcmp(s, "CalRGB")) return &dev[1];
    CSpace *c = arena_alloc(ar, sizeof *c);
    if (!strcmp(s, "Lab")) {
        c->kind = CS_LAB; c->n = 3;
        c->white[0] = 0.9505; c->white[1] = 1; c->white[2] = 1.089;
        c->range[0] = c->range[2] = -100; c->range[1] = c->range[3] = 100;
        getarr(d, dict_get(d, p, "WhitePoint"), c->white, 3);
        getarr(d, dict_get(d, p, "Range"), c->range, 4);
    } else if (!strcmp(s, "Indexed") || !strcmp(s, "I")) {
        Obj *l = arr_get(d, o, 3);
        c->kind = CS_INDEXED; c->n = 1;
        c->base = cspace_load(d, ar, res, p, depth + 1);
        c->hival = inum(arr_get(d, o, 2), 255);
        if (l->t == T_STR) { c->lut = (uint8_t *)l->u.s; c->nlut = (size_t)l->n; }
        else if (l->t == T_STREAM) {
            Buf b = stream_decode(d, l, NULL);
            c->lut = (uint8_t *)arena_strndup(ar, (char *)b.p, b.n); c->nlut = b.n;
            free(b.p);
        }
    } else if (!strcmp(s, "Separation") || !strcmp(s, "DeviceN")) {
        c->kind = CS_TINT; c->n = p->t == T_ARR ? (p->n > 32 ? 32 : p->n) : 1;
        c->none = is_name(p, "None");
        c->base = cspace_load(d, ar, res, arr_get(d, o, 2), depth + 1);
        c->fn = func_load(d, ar, arr_get(d, o, 3), 0);
    } else if (!strcmp(s, "Pattern")) {
        c->kind = CS_PATTERN; c->base = cspace_load(d, ar, res, p, depth + 1); c->n = c->base->n;
    } else return &dev[0];
    return c;
}
void cspace_initial(const CSpace *cs, double *c) {
    for (int i = 0; i < 32; i++) c[i] = cs->kind == CS_TINT ? 1 : 0;
    if (cs->kind == CS_CMYK) c[3] = 1;
}
static uint8_t to8(double v) { return !(v > 0) ? 0 : v >= 1 ? 255 : (uint8_t)(v * 255 + 0.5); }

/* Multilinear blend between typical press colours for the 16 ink corners. */
static void cmyk(const double *c, uint8_t *rgb) {
    static const float k[16][3] = {      /* index bits: C M Y K = 1 2 4 8 */
        {1,1,1}, {0,.678f,.937f}, {.925f,0,.549f}, {.180f,.192f,.573f}, {1,.949f,0}, {0,.651f,.314f}, {.929f,.110f,.141f},
        {.212f,.212f,.224f}, {.137f,.122f,.125f}, {0,.059f,.141f}, {.141f,0,0}, {0,0,.008f}, {.110f,.102f,0}, {0,.075f,0}, {.133f,0,0}, {0,0,0} };
    double v[4], r[3] = {0};
    for (int i = 0; i < 4; i++) v[i] = lim(c[i], 0, 1);
    for (int i = 0; i < 16; i++) {
        double w = 1;
        for (int j = 0; j < 4; j++) w *= i >> j & 1 ? v[j] : 1 - v[j];
        if (w > 0) for (int j = 0; j < 3; j++) r[j] += w * k[i][j];
    }
    for (int j = 0; j < 3; j++) rgb[j] = to8(r[j]);
}
static double labf(double t) { return t >= 6.0 / 29 ? t * t * t : 108.0 / 841 * (t - 4.0 / 29); }
static double gam(double v) { return v <= 0.0031308 ? 12.92 * v : 1.055 * pow(v, 1 / 2.4) - 0.055; }

void cspace_rgb(const CSpace *cs, const double *c, uint8_t rgb[3]) {
    double t[32] = {0};
    switch (cs->kind) {
    case CS_GRAY: rgb[0] = rgb[1] = rgb[2] = to8(c[0]); return;
    case CS_RGB: for (int i = 0; i < 3; i++) rgb[i] = to8(c[i]); return;
    case CS_CMYK: cmyk(c, rgb); return;
    case CS_LAB: {
        double m = (c[0] + 16) / 116, x = cs->white[0] * labf(m + c[1] / 500), y = cs->white[1] * labf(m), z = cs->white[2] * labf(m - c[2] / 200);
        x *= 0.9505 / cs->white[0]; z *= 1.089 / cs->white[2];      /* to D65 */
        rgb[0] = to8(gam(3.2406 * x - 1.5372 * y - 0.4986 * z));
        rgb[1] = to8(gam(-0.9689 * x + 1.8758 * y + 0.0415 * z));
        rgb[2] = to8(gam(0.0557 * x - 0.2040 * y + 1.0570 * z));
        return;
    }
    case CS_INDEXED: {
        int i = (int)lim(c[0], 0, cs->hival), n = cs->base->n;
        for (int j = 0; j < n && j < 32; j++) {
            size_t at = (size_t)i * (size_t)n + (size_t)j;
            double v = at < cs->nlut ? cs->lut[at] / 255.0 : 0;
            if (cs->base->kind == CS_LAB) v = j ? cs->base->range[2 * j - 2] + v * (cs->base->range[2 * j - 1] - cs->base->range[2 * j - 2]) : v * 100;
            t[j] = v;
        }
        cspace_rgb(cs->base, t, rgb);
        return;
    }
    case CS_TINT:
        if (!cs->fn) { rgb[0] = rgb[1] = rgb[2] = to8(1 - c[0]); return; }
        func_eval(cs->fn, c, cs->n, t);
        cspace_rgb(cs->base, t, rgb);
        return;
    default: rgb[0] = rgb[1] = rgb[2] = 0;
    }
}
