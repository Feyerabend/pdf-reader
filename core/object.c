/* Memory helpers, PDF syntax, cross-reference tables and object lookup. */
#include "internal.h"
#include <stdio.h>

/* ---- memory ---------------------------------------------------------- */

struct ArenaBlock { ArenaBlock *next; size_t used, cap; };
#define BLOCK_HDR ((sizeof(ArenaBlock) + 15) & ~(size_t)15)

void *xmalloc(size_t n) {
    void *p = malloc(n ? n : 1);
    if (!p) { fputs("pdf: out of memory\n", stderr); abort(); }
    return p;
}
void *xcalloc(size_t n, size_t size) {
    void *p = calloc(n ? n : 1, size ? size : 1);
    if (!p) { fputs("pdf: out of memory\n", stderr); abort(); }
    return p;
}
void *xrealloc(void *q, size_t n) {
    void *p = realloc(q, n ? n : 1);
    if (!p) { fputs("pdf: out of memory\n", stderr); abort(); }
    return p;
}
void *arena_alloc(Arena *a, size_t n) {
    n = (n + 15) & ~(size_t)15;
    ArenaBlock *b = a->head;
    if (!b || b->cap - b->used < n) {
        size_t cap = n > 32768 ? n : 32768;
        b = xmalloc(BLOCK_HDR + cap);
        b->used = 0; b->cap = cap; b->next = a->head;
        a->head = b;
    }
    void *p = (char *)b + BLOCK_HDR + b->used;
    b->used += n;
    return memset(p, 0, n);
}
char *arena_strndup(Arena *a, const char *s, size_t n) {
    char *p = arena_alloc(a, n + 1);
    if (n) memcpy(p, s, n);
    return p;
}
void arena_free(Arena *a) {
    for (ArenaBlock *b = a->head, *next; b; b = next) { next = b->next; free(b); }
    a->head = NULL;
}
void buf_put(Buf *b, const void *p, size_t n) {
    if (!n) return;
    if (b->cap - b->n < n) {
        size_t cap = b->cap ? b->cap * 2 : 256;
        while (cap - b->n < n) cap *= 2;
        b->p = xrealloc(b->p, cap);
        b->cap = cap;
    }
    memcpy(b->p + b->n, p, n);
    b->n += n;
}
void buf_byte(Buf *b, int c) { uint8_t x = (uint8_t)c; buf_put(b, &x, 1); }

/* ---- lexer ----------------------------------------------------------- */

Obj obj_null = { T_NULL, 0, { 0 } };

int is_space(int c) { return c == 0 || c == 9 || c == 10 || c == 12 || c == 13 || c == 32; }
int is_delim(int c) {
    return c == '(' || c == ')' || c == '<' || c == '>' || c == '[' || c == ']' ||
           c == '{' || c == '}' || c == '/' || c == '%';
}
static int hexval(int c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}
static int peek(Lex *l) { return l->pos < l->len ? l->p[l->pos] : -1; }

void lex_skip(Lex *l) {
    while (l->pos < l->len) {
        int c = l->p[l->pos];
        if (c == '%') {
            while (l->pos < l->len && l->p[l->pos] != 10 && l->p[l->pos] != 13) l->pos++;
        } else if (is_space(c)) l->pos++;
        else break;
    }
}
static Obj *mk(Lex *l, Type t) {
    Obj *o = arena_alloc(l->ar, sizeof *o);
    o->t = t;
    return o;
}
static Obj *mk_str(Lex *l, Type t, Buf *b) {
    Obj *o = mk(l, t);
    o->u.s = arena_strndup(l->ar, (char *)b->p, b->n);
    o->n = (int)b->n;
    free(b->p);
    return o;
}
static Obj *lex_string(Lex *l) {
    Buf b = {0};
    int depth = 1;
    l->pos++;
    while (l->pos < l->len) {
        int c = l->p[l->pos++];
        if (c == '(') depth++;
        else if (c == ')') { if (--depth == 0) break; }
        else if (c == 13) { if (peek(l) == 10) l->pos++; c = 10; }
        else if (c == '\\') {
            if (l->pos >= l->len) break;
            c = l->p[l->pos++];
            switch (c) {
            case 'n': c = 10; break;
            case 'r': c = 13; break;
            case 't': c = 9; break;
            case 'b': c = 8; break;
            case 'f': c = 12; break;
            case 10: continue;
            case 13: if (peek(l) == 10) l->pos++; continue;
            default:
                if (c >= '0' && c <= '7') {
                    int v = c - '0';
                    for (int i = 0; i < 2 && peek(l) >= '0' && peek(l) <= '7'; i++)
                        v = v * 8 + l->p[l->pos++] - '0';
                    c = v & 255;
                }
            }
        }
        buf_byte(&b, c);
    }
    return mk_str(l, T_STR, &b);
}
static Obj *lex_hex(Lex *l) {
    Buf b = {0};
    int hi = -1;
    l->pos++;
    while (l->pos < l->len) {
        int c = l->p[l->pos++];
        if (c == '>') break;
        int v = hexval(c);
        if (v < 0) continue;
        if (hi < 0) hi = v;
        else { buf_byte(&b, hi * 16 + v); hi = -1; }
    }
    if (hi >= 0) buf_byte(&b, hi * 16);
    return mk_str(l, T_STR, &b);
}
static Obj *lex_name(Lex *l) {
    Buf b = {0};
    l->pos++;
    while (l->pos < l->len) {
        int c = l->p[l->pos];
        if (is_space(c) || is_delim(c)) break;
        l->pos++;
        if (c == '#' && l->pos + 1 < l->len) {
            int h = hexval(l->p[l->pos]), k = hexval(l->p[l->pos + 1]);
            if (h >= 0 && k >= 0) { c = h * 16 + k; l->pos += 2; }
        }
        buf_byte(&b, c);
    }
    return mk_str(l, T_NAME, &b);
}
/* Parses a number from a token; returns 0 if the token is not numeric. */
static int parse_num(const uint8_t *s, size_t n, Obj *o) {
    size_t i = 0;
    int neg = 0, dot = 0, digits = 0;
    double v = 0, scale = 1;
    while (i < n && (s[i] == '+' || s[i] == '-')) { if (s[i] == '-') neg = 1; i++; }
    for (; i < n; i++) {
        if (s[i] >= '0' && s[i] <= '9') {
            digits++;
            if (dot) { scale /= 10; v += (s[i] - '0') * scale; }
            else v = v * 10 + (s[i] - '0');
        } else if (s[i] == '.' && !dot) dot = 1;
        else if (s[i] == '-' && digits) break;      /* "12-34" seen in the wild */
        else return 0;
    }
    if (!digits && !dot) return 0;
    if (neg) v = -v;
    if (dot || v > 9e15 || v < -9e15) { o->t = T_REAL; o->u.r = v; }
    else { o->t = T_INT; o->u.i = (int64_t)v; }
    return 1;
}
static Obj *lex_token(Lex *l) {
    size_t s = l->pos;
    while (l->pos < l->len && !is_space(l->p[l->pos]) && !is_delim(l->p[l->pos])) l->pos++;
    if (l->pos == s) l->pos++;                       /* stray delimiter */
    size_t n = l->pos - s;
    Obj *o = mk(l, T_OP);
    if (parse_num(l->p + s, n, o)) return o;
    if (n == 4 && !memcmp(l->p + s, "true", 4)) { o->t = T_BOOL; o->u.i = 1; return o; }
    if (n == 5 && !memcmp(l->p + s, "false", 5)) { o->t = T_BOOL; return o; }
    if (n == 4 && !memcmp(l->p + s, "null", 4)) { o->t = T_NULL; return o; }
    o->u.s = arena_strndup(l->ar, (const char *)l->p + s, n);
    o->n = (int)n;
    return o;
}
/* After an integer: is this "n g R"? */
static int try_ref(Lex *l, Obj *o) {
    size_t p = l->pos;
    int gen = 0, digits = 0;
    while (p < l->len && is_space(l->p[p])) p++;
    while (p < l->len && l->p[p] >= '0' && l->p[p] <= '9' && digits < 6) {
        gen = gen * 10 + l->p[p++] - '0'; digits++;
    }
    if (!digits || p >= l->len || !is_space(l->p[p])) return 0;
    while (p < l->len && is_space(l->p[p])) p++;
    if (p >= l->len || l->p[p] != 'R') return 0;
    if (p + 1 < l->len && !is_space(l->p[p + 1]) && !is_delim(l->p[p + 1])) return 0;
    l->pos = p + 1;
    o->t = T_REF;
    o->n = gen;
    return 1;
}
Obj *lex_obj(Lex *l, int depth) {
    lex_skip(l);
    int c = peek(l);
    if (c < 0 || depth > 100) return NULL;
    if (c == '(') return lex_string(l);
    if (c == '/') return lex_name(l);
    if (c == '<' && !(l->pos + 1 < l->len && l->p[l->pos + 1] == '<')) return lex_hex(l);
    if (c == '[' || c == '<') {
        int dict = c == '<';
        Obj **v = NULL;
        int n = 0, cap = 0;
        l->pos += dict ? 2 : 1;
        for (;;) {
            lex_skip(l);
            c = peek(l);
            if (c < 0) break;
            if (!dict && c == ']') { l->pos++; break; }
            if (dict && c == '>') { l->pos += (l->pos + 1 < l->len && l->p[l->pos + 1] == '>') ? 2 : 1; break; }
            size_t before = l->pos;
            Obj *o = lex_obj(l, depth + 1);
            if (!o) break;
            if (o->t == T_OP) {
                if (!strcmp(o->u.s, "endobj") || !strcmp(o->u.s, "stream")) { l->pos = before; break; }
                continue;
            }
            if (n == cap) { cap = cap ? cap * 2 : 16; v = xrealloc(v, cap * sizeof *v); }
            v[n++] = o;
        }
        Obj *o = mk(l, dict ? T_DICT : T_ARR);
        if (!dict) {
            o->n = n;
            o->u.a = arena_alloc(l->ar, (n + 1) * sizeof(Obj *));
            if (n) memcpy(o->u.a, v, n * sizeof *v);
        } else {
            o->u.d.k = arena_alloc(l->ar, (n / 2 + 1) * sizeof(char *));
            o->u.d.v = arena_alloc(l->ar, (n / 2 + 1) * sizeof(Obj *));
            for (int i = 0; i + 1 < n; ) {
                if (v[i]->t != T_NAME) { i++; continue; }
                o->u.d.k[o->n] = v[i]->u.s;
                o->u.d.v[o->n++] = v[i + 1];
                i += 2;
            }
        }
        free(v);
        return o;
    }
    Obj *o = lex_token(l);
    if (l->refs && o->t == T_INT && o->u.i >= 0) try_ref(l, o);
    return o;
}

/* ---- accessors ------------------------------------------------------- */

Obj *stream_dict(Obj *o) { return o && o->t == T_STREAM ? o->u.st.dict : o; }
Obj *dict_raw(Obj *o, const char *key) {
    o = stream_dict(o);
    if (!o || o->t != T_DICT) return NULL;
    for (int i = 0; i < o->n; i++) if (!strcmp(o->u.d.k[i], key)) return o->u.d.v[i];
    return NULL;
}
Obj *dict_get(Doc *d, Obj *o, const char *key) { return resolve(d, dict_raw(resolve(d, o), key)); }
Obj *dict_get2(Doc *d, Obj *o, const char *key, const char *abbrev) {
    Obj *r = dict_get(d, o, key);
    return r->t == T_NULL ? dict_get(d, o, abbrev) : r;
}
Obj *arr_get(Doc *d, Obj *o, int i) {
    if (!o || o->t != T_ARR || i < 0 || i >= o->n) return &obj_null;
    return resolve(d, o->u.a[i]);
}
int is_num(const Obj *o) { return o && (o->t == T_INT || o->t == T_REAL); }
double num(const Obj *o, double def) {
    if (!o) return def;
    return o->t == T_INT ? (double)o->u.i : o->t == T_REAL ? o->u.r : def;
}
int inum(const Obj *o, int def) {
    double v = num(o, def);
    return v > 2147483647.0 ? 2147483647 : v < -2147483647.0 ? -2147483647 : (int)v;
}
int is_name(const Obj *o, const char *s) { return o && o->t == T_NAME && !strcmp(o->u.s, s); }

/* ---- object loading -------------------------------------------------- */

#define MAX_OBJ 8388608

static XRef *xref_slot(Doc *d, int64_t num) {
    if (num < 0 || num >= MAX_OBJ) return NULL;
    if (num >= d->nxref) {
        int n = d->nxref ? d->nxref : 64;
        while (n <= num) n *= 2;
        d->xref = xrealloc(d->xref, n * sizeof(XRef));
        memset(d->xref + d->nxref, 0, (n - d->nxref) * sizeof(XRef));
        d->nxref = n;
    }
    return &d->xref[num];
}
static size_t find(const uint8_t *p, size_t from, size_t len, const char *s) {
    size_t n = strlen(s);
    while (from + n <= len) {
        const uint8_t *q = memchr(p + from, s[0], len - from - n + 1);
        if (!q) break;
        if (!memcmp(q, s, n)) return (size_t)(q - p);
        from = (size_t)(q - p) + 1;
    }
    return (size_t)-1;
}
/* Parses "n g obj ..." at off. num receives the object number found. */
static Obj *parse_indirect(Doc *d, size_t off, int *num_out) {
    Lex l = { d->data, off, d->len, &d->ar, 0 };
    if (off >= d->len) return NULL;
    Obj *a = lex_obj(&l, 0), *b = lex_obj(&l, 0), *c = lex_obj(&l, 0);
    if (!a || !b || !c || a->t != T_INT || b->t != T_INT || c->t != T_OP || strncmp(c->u.s, "obj", 3)) return NULL;
    if (num_out) *num_out = inum(a, -1);
    l.refs = 1;
    Obj *o = lex_obj(&l, 0);
    if (!o || o->t == T_OP) return &obj_null;
    if (o->t != T_DICT) return o;
    lex_skip(&l);
    if (l.pos + 6 > l.len || memcmp(l.p + l.pos, "stream", 6)) return o;
    size_t s = l.pos + 6;
    if (s < l.len && l.p[s] == 13) s++;
    if (s < l.len && l.p[s] == 10) s++;
    Obj *lo = resolve(d, dict_raw(o, "Length"));
    size_t n = (size_t)-1;
    if (lo->t == T_INT && lo->u.i >= 0 && (uint64_t)lo->u.i <= l.len - s) {
        size_t e = s + (size_t)lo->u.i;
        while (e < l.len && is_space(l.p[e])) e++;
        if (e + 9 <= l.len && !memcmp(l.p + e, "endstream", 9)) n = (size_t)lo->u.i;
    }
    if (n == (size_t)-1) {
        size_t e = find(l.p, s, l.len, "endstream");
        if (e == (size_t)-1) e = find(l.p, s, l.len, "endobj");
        if (e == (size_t)-1) e = l.len;
        n = e - s;
        if (n && l.p[s + n - 1] == 10) n--;
        if (n && l.p[s + n - 1] == 13) n--;
    }
    Obj *st = arena_alloc(&d->ar, sizeof *st);
    st->t = T_STREAM;
    st->u.st.dict = o; st->u.st.p = l.p + s; st->u.st.len = n;
    return st;
}
static ObjStm *load_objstm(Doc *d, int num) {
    for (int i = 0; i < d->nostm; i++) if (d->ostm[i]->num == num) return d->ostm[i];
    Obj ref = { T_REF, 0, { .i = num } };
    if (num < 0 || num >= d->nxref || d->xref[num].type == 2) return NULL;
    Obj *st = resolve(d, &ref);
    if (st->t != T_STREAM) return NULL;
    ObjStm *os = xcalloc(1, sizeof *os);
    os->num = num;
    os->data = stream_decode(d, st, NULL);
    int n = inum(dict_get(d, st, "N"), 0), first = inum(dict_get(d, st, "First"), 0);
    if (n < 0 || (size_t)n > os->data.n || first < 0) n = 0;
    os->nums = xcalloc(n, sizeof(int));
    os->offs = xcalloc(n, sizeof(size_t));
    Arena tmp = {0};
    Lex l = { os->data.p, 0, os->data.n, &tmp, 0 };
    for (int i = 0; i < n; i++) {
        Obj *a = lex_obj(&l, 0), *b = lex_obj(&l, 0);
        if (!a || !b || a->t != T_INT || b->t != T_INT) break;
        os->nums[i] = inum(a, -1);
        os->offs[i] = (size_t)first + (size_t)(b->u.i < 0 ? 0 : b->u.i);
        os->count++;
    }
    arena_free(&tmp);
    d->ostm = xrealloc(d->ostm, (d->nostm + 1) * sizeof *d->ostm);
    return d->ostm[d->nostm++] = os;
}
Obj *resolve(Doc *d, Obj *o) {
    for (int hops = 0; o && o->t == T_REF && hops < 32; hops++) {
        int64_t num = o->u.i;
        if (num >= d->nxref) return &obj_null;
        XRef *x = &d->xref[num];
        if (x->obj) { o = x->obj; continue; }
        if (x->busy || !x->type) return &obj_null;
        x->busy = 1;
        Obj *r = NULL;
        if (x->type == 1) {
            int got = -1;
            r = parse_indirect(d, (size_t)x->off, &got);
            if (r && got != num) r = NULL;
        } else {
            int idx = x->gen;
            ObjStm *os = load_objstm(d, (int)x->off);
            if (os) {
                if (idx < 0 || idx >= os->count || os->nums[idx] != num)
                    for (idx = 0; idx < os->count && os->nums[idx] != num; idx++) {}
                if (idx < os->count) {
                    Lex l = { os->data.p, os->offs[idx], os->data.n, &d->ar, 1 };
                    r = lex_obj(&l, 0);
                }
            }
        }
        x = &d->xref[num];            /* the table may have moved */
        x->busy = 0;
        x->obj = r ? r : &obj_null;
        o = x->obj;
    }
    return o && o->t != T_REF ? o : &obj_null;
}

/* ---- cross-reference tables ------------------------------------------ */

static void merge_trailer(Doc *d, Obj *t) {
    if (!d->trailer) { d->trailer = t; return; }
    /* Older trailers only fill in what newer ones lack. */
    Obj *a = d->trailer, *m = arena_alloc(&d->ar, sizeof *m);
    m->t = T_DICT;
    m->u.d.k = arena_alloc(&d->ar, (a->n + t->n + 1) * sizeof(char *));
    m->u.d.v = arena_alloc(&d->ar, (a->n + t->n + 1) * sizeof(Obj *));
    for (int i = 0; i < a->n; i++) { m->u.d.k[m->n] = a->u.d.k[i]; m->u.d.v[m->n++] = a->u.d.v[i]; }
    for (int i = 0; i < t->n; i++) if (!dict_raw(a, t->u.d.k[i])) {
        m->u.d.k[m->n] = t->u.d.k[i]; m->u.d.v[m->n++] = t->u.d.v[i];
    }
    d->trailer = m;
}
static int read_xref_stream(Doc *d, size_t off, Obj **trailer) {
    Obj *st = parse_indirect(d, off, NULL);
    if (!st || st->t != T_STREAM) return 0;
    Obj *w = dict_get(d, st, "W");
    if (w->t != T_ARR || w->n < 3) return 0;
    int wd[3];
    for (int i = 0; i < 3; i++) { wd[i] = inum(arr_get(d, w, i), 0); if (wd[i] < 0 || wd[i] > 8) return 0; }
    size_t rec = (size_t)(wd[0] + wd[1] + wd[2]);
    if (!rec) return 0;
    Buf b = stream_decode(d, st, NULL);
    Obj *ix = dict_get(d, st, "Index");
    int pairs = ix->t == T_ARR ? ix->n / 2 : 1;
    size_t p = 0;
    for (int k = 0; k < pairs; k++) {
        int64_t start = ix->t == T_ARR ? inum(arr_get(d, ix, 2 * k), 0) : 0;
        int cnt = ix->t == T_ARR ? inum(arr_get(d, ix, 2 * k + 1), 0) : inum(dict_get(d, st, "Size"), 0);
        for (int i = 0; i < cnt && p + rec <= b.n; i++) {
            uint64_t f[3] = { 1, 0, 0 };
            for (int j = 0; j < 3; j++) {
                if (wd[j]) f[j] = 0;
                for (int q = 0; q < wd[j]; q++) f[j] = f[j] << 8 | b.p[p++];
            }
            XRef *x = xref_slot(d, start + i);
            if (x && !x->type && !x->gen) {
                x->type = f[0] == 1 || f[0] == 2 ? (uint8_t)f[0] : 0;
                x->off = f[1];
                x->gen = x->type ? (int)(f[2] & 0x7fffffff) : -1;   /* -1: known free */
            }
        }
    }
    free(b.p);
    *trailer = st->u.st.dict;
    return 1;
}
static int read_xref_table(Doc *d, size_t off, Obj **trailer) {
    Lex l = { d->data, off + 4, d->len, &d->ar, 0 };
    for (;;) {
        Obj *a = lex_obj(&l, 0);
        if (!a) return 0;
        if (a->t == T_OP && !strcmp(a->u.s, "trailer")) break;
        Obj *b = lex_obj(&l, 0);
        if (a->t != T_INT || !b || b->t != T_INT) return 0;
        for (int64_t i = 0; i < b->u.i; i++) {
            Arena tmp = {0};
            Lex q = { l.p, l.pos, l.len, &tmp, 0 };
            Obj *o = lex_obj(&q, 0), *g = lex_obj(&q, 0), *t = lex_obj(&q, 0);
            int ok = o && g && t && o->t == T_INT && g->t == T_INT && t->t == T_OP;
            if (ok) {
                l.pos = q.pos;
                XRef *x = xref_slot(d, a->u.i + i);
                if (x && !x->type && !x->gen) {
                    if (t->u.s[0] == 'n') { x->type = 1; x->off = (uint64_t)o->u.i; x->gen = inum(g, 0); }
                    else x->gen = -1;
                }
            }
            arena_free(&tmp);
            if (!ok) return 0;
        }
    }
    l.refs = 1;
    Obj *t = lex_obj(&l, 0);
    if (!t || t->t != T_DICT) return 0;
    *trailer = t;
    return 1;
}
static int read_xref_chain(Doc *d) {
    size_t from = d->len > 2048 ? d->len - 2048 : 0, at = (size_t)-1, p = from;
    while ((p = find(d->data, p, d->len, "startxref")) != (size_t)-1) { at = p; p += 9; }
    if (at == (size_t)-1) return 0;
    Lex l = { d->data, at + 9, d->len, &d->ar, 0 };
    Obj *o = lex_obj(&l, 0);
    if (!o || o->t != T_INT || o->u.i < 0) return 0;
    int64_t off = o->u.i;
    for (int guard = 0; guard < 1024; guard++) {
        if (off < 0 || (uint64_t)off >= d->len) return 0;
        Lex q = { d->data, (size_t)off, d->len, &d->ar, 0 };
        lex_skip(&q);
        Obj *t = NULL;
        if (q.pos + 4 <= d->len && !memcmp(d->data + q.pos, "xref", 4)) {
            if (!read_xref_table(d, q.pos, &t)) return 0;
            Obj *xs = dict_raw(t, "XRefStm"), *dummy;
            if (xs && xs->t == T_INT && xs->u.i > 0) read_xref_stream(d, (size_t)xs->u.i, &dummy);
        } else if (!read_xref_stream(d, q.pos, &t)) return 0;
        merge_trailer(d, t);
        Obj *prev = dict_raw(t, "Prev");
        if (!is_num(prev)) return 1;
        off = (int64_t)num(prev, 0);
    }
    return 1;
}
/* Rebuilds the table by scanning the file for "n g obj". */
static void repair(Doc *d) {
    const uint8_t *p = d->data;
    size_t n = d->len;
    d->repaired = 1;
    d->trailer = NULL;
    if (d->xref) memset(d->xref, 0, d->nxref * sizeof(XRef));
    for (size_t i = 0; i + 3 <= n; i++) {
        if (p[i] == 't' && i + 7 <= n && !memcmp(p + i, "trailer", 7)) {
            Lex l = { p, i + 7, n, &d->ar, 1 };
            Obj *t = lex_obj(&l, 0);
            if (t && t->t == T_DICT) {
                Obj *old = d->trailer;
                d->trailer = NULL;
                merge_trailer(d, t);
                if (old) merge_trailer(d, old);
            }
            continue;
        }
        if (p[i] != 'o' || memcmp(p + i, "obj", 3) || i < 4 || !is_space(p[i - 1])) continue;
        size_t q = i;
        while (q && is_space(p[q - 1])) q--;
        size_t e = q;
        while (q && p[q - 1] >= '0' && p[q - 1] <= '9') q--;
        if (q == e || !q || !is_space(p[q - 1])) continue;
        while (q && is_space(p[q - 1])) q--;
        e = q;
        while (q && p[q - 1] >= '0' && p[q - 1] <= '9') q--;
        if (q == e || e - q > 8) continue;
        int64_t num = 0;
        for (size_t k = q; k < e; k++) num = num * 10 + p[k] - '0';
        XRef *x = xref_slot(d, num);
        if (x) { x->type = 1; x->off = q; x->gen = 0; x->obj = NULL; }
    }
    int top = d->nxref;
    for (int i = 0; i < top; i++) {
        if (d->xref[i].type != 1) continue;
        Obj ref = { T_REF, 0, { .i = i } };
        Obj *o = resolve(d, &ref);
        Obj *type = dict_get(d, o, "Type");
        if (o->t == T_STREAM && is_name(type, "ObjStm")) {
            ObjStm *os = load_objstm(d, i);
            for (int k = 0; os && k < os->count; k++) {
                XRef *x = xref_slot(d, os->nums[k]);
                if (x && !x->type) { x->type = 2; x->off = (uint64_t)i; x->gen = k; x->obj = NULL; }
            }
        } else if (o->t == T_STREAM && is_name(type, "XRef")) merge_trailer(d, o->u.st.dict);
    }
    if (d->trailer && dict_get(d, d->trailer, "Root")->t == T_DICT) return;
    for (int i = 0; i < d->nxref; i++) {
        Obj *ref = arena_alloc(&d->ar, sizeof *ref);
        ref->t = T_REF; ref->u.i = i;
        if (!is_name(dict_get(d, ref, "Type"), "Catalog")) continue;
        Obj *t = arena_alloc(&d->ar, sizeof *t);
        t->t = T_DICT; t->n = 1;
        t->u.d.k = arena_alloc(&d->ar, sizeof(char *));
        t->u.d.v = arena_alloc(&d->ar, sizeof(Obj *));
        t->u.d.k[0] = arena_strndup(&d->ar, "Root", 4);
        t->u.d.v[0] = ref;
        d->trailer = t;
    }
}

/* ---- page tree ------------------------------------------------------- */

static void walk_pages(Doc *d, Obj *node, int depth, int *cap, int *budget) {
    node = resolve(d, node);
    if (node->t != T_DICT || depth > 64 || --*budget < 0) return;
    Obj *kids = dict_get(d, node, "Kids");
    if (kids->t == T_ARR && !is_name(dict_get(d, node, "Type"), "Page")) {
        for (int i = 0; i < kids->n; i++) walk_pages(d, kids->u.a[i], depth + 1, cap, budget);
        return;
    }
    if (d->npages == *cap) { *cap = *cap ? *cap * 2 : 64; d->pages = xrealloc(d->pages, *cap * sizeof *d->pages); }
    d->pages[d->npages++] = node;
}
static int load_pages(Doc *d) {
    int cap = d->npages, budget = 1000000;
    d->npages = 0;
    if (!d->trailer) return 0;
    walk_pages(d, dict_raw(dict_get(d, d->trailer, "Root"), "Pages"), 0, &cap, &budget);
    return d->npages > 0;
}

int doc_load(Doc *d);
int doc_load(Doc *d) {
    /* 1 loaded, 0 damaged, -1 encrypted */
    int ok = read_xref_chain(d);
    if (ok && dict_raw(d->trailer, "Encrypt")) return -1;
    if (ok && load_pages(d)) return 1;
    repair(d);
    if (d->trailer && dict_raw(d->trailer, "Encrypt")) return -1;
    return load_pages(d);
}
