/* PDF font dictionaries: encodings, widths, CMaps and substitution. */
#include "pdffont.h"
#include "pdf.h"

static pdf_font_fn provider;
static void *provider_ctx;
void pdf_set_font_provider(pdf_font_fn fn, void *ctx) { provider = fn; provider_ctx = ctx; }
const uint8_t *font_provider(const char *name, int flags, size_t *len) {
    return provider ? provider(provider_ctx, name, flags, len) : NULL;
}

/* ---- CMaps ----------------------------------------------------------- */

static uint32_t strval(const Obj *o) {
    uint32_t v = 0;
    for (int i = 0; i < o->n; i++) v = v << 8 | (uint8_t)o->u.s[i];
    return v;
}
static void cmap_add(CMap *m, CMapEnt e) {
    if (m->n == m->cap) { m->cap = m->cap ? m->cap * 2 : 64; m->e = xrealloc(m->e, m->cap * sizeof *m->e); }
    m->e[m->n++] = e;
}
static void utf16(const Obj *o, CMapEnt *e) {
    for (int i = 0; i + 1 < o->n && e->nu < 4; i += 2) {
        uint32_t c = (uint32_t)(uint8_t)o->u.s[i] << 8 | (uint8_t)o->u.s[i + 1];
        if (c >= 0xd800 && c < 0xdc00 && i + 3 < o->n) {
            uint32_t d = (uint32_t)(uint8_t)o->u.s[i + 2] << 8 | (uint8_t)o->u.s[i + 3];
            c = 0x10000 + ((c - 0xd800) << 10) + ((d - 0xdc00) & 0x3ff); i += 2;
        }
        e->u[e->nu++] = c;
    }
    if (o->n == 1) e->u[e->nu++] = (uint8_t)o->u.s[0];
}
static int ent_cmp(const void *a, const void *b) {
    const CMapEnt *x = a, *y = b;
    return x->lo < y->lo ? -1 : x->lo > y->lo;
}
static CMap *cmap_load(Doc *d, Obj *st) {
    CMap *m = xcalloc(1, sizeof *m);
    Buf b = stream_decode(d, st, NULL);
    Arena ar = {0};
    Lex l = { b.p, 0, b.n, &ar, 0 };
    Obj *o, *prev = NULL;
    m->vertical = inum(dict_get(d, st, "WMode"), 0) == 1;
    while ((o = lex_obj(&l, 0))) {
        if (o->t != T_OP) {
            if (is_name(prev, "WMode") && o->t == T_INT) m->vertical = o->u.i == 1;
            prev = o; continue;
        }
        const char *s = o->u.s;
        int kind = !strcmp(s, "begincodespacerange") ? 1 : !strcmp(s, "begincidrange") ? 2 : !strcmp(s, "begincidchar") ? 3 :
                   !strcmp(s, "beginbfrange") ? 4 : !strcmp(s, "beginbfchar") ? 5 : 0;
        while (kind) {
            Obj *a = lex_obj(&l, 0), *hi = a, *v;
            if (!a || a->t != T_STR) break;
            if (kind != 3 && kind != 5) { hi = lex_obj(&l, 0); if (!hi || hi->t != T_STR) break; }
            CMapEnt e = { strval(a), strval(hi), (uint8_t)a->n, 0, {0} };
            if (kind == 1) { m->space = xrealloc(m->space, (m->nspace + 1) * sizeof e); m->space[m->nspace++] = e; continue; }
            if (!(v = lex_obj(&l, 0))) break;
            if (kind <= 3) { e.nu = 1; e.u[0] = (uint32_t)inum(v, 0); cmap_add(m, e); }
            else if (v->t == T_STR) { utf16(v, &e); cmap_add(m, e); }
            else if (v->t == T_ARR) for (int i = 0; i < v->n && e.lo + (uint32_t)i <= e.hi; i++) {
                CMapEnt q = { e.lo + (uint32_t)i, e.lo + (uint32_t)i, e.nb, 0, {0} };
                if (v->u.a[i]->t == T_STR) { utf16(v->u.a[i], &q); cmap_add(m, q); }
            }
        }
        prev = o;
    }
    arena_free(&ar);
    free(b.p);
    if (m->n) qsort(m->e, m->n, sizeof *m->e, ent_cmp);
    return m;
}
static const CMapEnt *cmap_find(const CMap *m, uint32_t c) {
    int lo = 0, hi = m->n - 1;
    while (lo <= hi) {
        int k = (lo + hi) / 2;
        if (m->e[k].lo > c) hi = k - 1; else lo = k + 1;
    }
    for (int k = hi; k >= 0 && k > hi - 4; k--) if (c >= m->e[k].lo && c <= m->e[k].hi) return &m->e[k];
    return NULL;
}
static void cmap_free(CMap *m) { if (m) { free(m->e); free(m->space); free(m); } }

/* ---- loading --------------------------------------------------------- */

static int has(const char *s, const char *sub) {   /* case-insensitive substring */
    for (size_t n = strlen(sub); *s; s++) {
        size_t i = 0;
        while (i < n && s[i] && (s[i] | 32) == (sub[i] | 32)) i++;
        if (i == n) return 1;
    }
    return 0;
}
static void substitute(Font *f, const char *name, int pdfflags) {
    int fl = 0;
    if ((pdfflags & 1) || has(name, "courier") || has(name, "mono") || has(name, "consol") || has(name, "menlo")) fl |= PDF_FONT_FIXED;
    if ((pdfflags & 2) || has(name, "times") || has(name, "serif") || has(name, "roman") || has(name, "georgia") ||
        has(name, "garamond") || has(name, "palatino") || has(name, "cambria") || has(name, "minion")) fl |= PDF_FONT_SERIF;
    if (has(name, "sans") || has(name, "arial") || has(name, "helvetica")) fl &= ~PDF_FONT_SERIF;
    if ((pdfflags & 64) || has(name, "italic") || has(name, "oblique")) fl |= PDF_FONT_ITALIC;
    if ((pdfflags & 0x40000) || has(name, "bold") || has(name, "black") || has(name, "heavy")) fl |= PDF_FONT_BOLD;
    if (!strcmp(name, "Symbol") || has(name, "SymbolMT")) fl |= PDF_FONT_SYMBOL;
    if (has(name, "dingbats")) fl |= PDF_FONT_DINGBATS;
    size_t n = 0;
    const uint8_t *p = font_provider(name, fl, &n);
    if (p) f->ff = fontfile_open(p, n);
}
static uint32_t dingbat(int c) {
    if (c == 0x20) return 0x20;
    if (c >= 0x21 && c <= 0x7e) {
        switch (c) { case 0x25: return 0x260e; case 0x2a: return 0x261b; case 0x2b: return 0x261e; case 0x48: return 0x2605;
                     case 0x6c: return 0x25cf; case 0x6e: return 0x25a0; case 0x73: return 0x25b2; case 0x74: return 0x25bc;
                     case 0x75: return 0x25c6; case 0x77: return 0x25d7; }
        return 0x2700 + (uint32_t)(c - 0x20);
    }
    if (c >= 0xa1 && c <= 0xef) {
        if (c == 0xa8) return 0x2663;
        if (c == 0xa9) return 0x2666;
        if (c == 0xaa) return 0x2665;
        if (c == 0xab) return 0x2660;
        if (c >= 0xac && c <= 0xb5) return 0x2460 + (uint32_t)(c - 0xac);
        if (c == 0xd5) return 0x2192;
        if (c == 0xd6) return 0x2194;
        if (c == 0xd7) return 0x2195;
        return 0x2700 + (uint32_t)(c - 0x40);
    }
    return 0;
}
static int mac_code(const char *name) {
    for (int i = 32; i < 256; i++) { const char *s = encoding_name("MacRomanEncoding", i); if (s && !strcmp(s, name)) return i; }
    return -1;
}
static int tt_by_name(const FontFile *ff, const char *name) {
    uint32_t u = glyph_unicode(name);
    int g = u ? ff_gid_unicode(ff, u) : 0;
    if (g > 0) return g;
    if (ff_is_truetype(ff)) {
        int mc = mac_code(name);
        if (mc >= 0 && (g = ff_gid_cmap(ff, 1, 0, (uint32_t)mc)) > 0) return g;
    }
    g = ff_gid_by_name(ff, name);
    if (g <= 0 && name[0] == 'g' && name[1] >= '0' && name[1] <= '9') { g = atoi(name + 1); if (g >= ff_glyphs(ff)) g = 0; }
    return g > 0 ? g : 0;
}
static int tt_by_code(const FontFile *ff, int c) {
    static const uint32_t bias[] = { 0, 0xf000, 0xf100, 0xf200 };
    int g;
    for (int i = 0; i < 4; i++) if ((g = ff_gid_cmap(ff, 3, 0, bias[i] + (uint32_t)c)) > 0) return g;
    if ((g = ff_gid_cmap(ff, 1, 0, (uint32_t)c)) > 0) return g;
    return 0;
}
/* Glyph for a character in a stand-in font, or -1. Fonts without a cmap are searched by name. */
static int standin_gid(const FontFile *ff, uint32_t u) {
    int g = ff_gid_unicode(ff, u), i = 0;
    if (g > 0) return g;
    if (ff_is_truetype(ff)) return -1;
    char one[2] = { (char)u, 0 };
    if (u > 0x20 && u < 0x7f && (g = ff_gid_by_name(ff, one)) >= 0) return g;
    for (const char *nm; (nm = glyph_name(u, &i)); ) if ((g = ff_gid_by_name(ff, nm)) >= 0) return g;
    return -1;
}
static void load_simple(Doc *d, Font *f, Obj *desc, const char *base) {
    const char *names[256] = {0};
    Obj *enc = dict_get(d, f->dict, "Encoding"), *diff = &obj_null;
    int flags = inum(dict_get(d, desc, "Flags"), 0), based = 0;
    const char *be = NULL;
    if (enc->t == T_NAME) be = enc->u.s;
    else if (enc->t == T_DICT) {
        Obj *b = dict_get(d, enc, "BaseEncoding");
        if (b->t == T_NAME) be = b->u.s;
        diff = dict_get(d, enc, "Differences");
    }
    int symbolic = (flags & 4) && !(flags & 32);
    int symfont = !f->embedded && (!strcmp(base, "Symbol") || has(base, "SymbolMT")), ding = !f->embedded && has(base, "dingbats");
    if (be && (!strcmp(be, "WinAnsiEncoding") || !strcmp(be, "MacRomanEncoding") || !strcmp(be, "StandardEncoding"))) based = 1;
    if (symfont) be = "Symbol";
    else if (!based) be = "StandardEncoding";
    for (int i = 0; i < 256; i++) names[i] = ding ? NULL : encoding_name(be, i);
    uint8_t isdiff[256] = {0};
    if (diff->t == T_ARR) for (int i = 0, c = 0; i < diff->n; i++) {
        Obj *o = arr_get(d, diff, i);
        if (o->t == T_INT) c = inum(o, 0);
        else if (o->t == T_NAME) { if (c >= 0 && c < 256) { names[c] = o->u.s; isdiff[c] = 1; } c++; }
    }
    for (int c = 0; c < 256; c++) {
        const char *nm = names[c];
        uint32_t u = nm ? glyph_unicode(nm) : 0;
        int g = 0;
        if (ding && !nm) u = dingbat(c);
        f->uni[c] = u;
        if (!f->ff) { f->gid[c] = 0; continue; }
        if (!f->embedded) {
            g = -1;                          /* no box for what a stand-in font lacks */
            if (ding && !nm) g = ff_gid_builtin(f->ff, c);
            if (g < 0 && u) g = standin_gid(f->ff, u);
            if (g < 0 && u == 0x2126) g = standin_gid(f->ff, 0x3a9);
            if (g < 0 && nm) { g = tt_by_name(f->ff, nm); if (!g) g = -1; }
        } else if (ff_is_truetype(f->ff)) {
            if (isdiff[c] || (based && !symbolic)) { g = nm ? tt_by_name(f->ff, nm) : 0; if (!g) g = tt_by_code(f->ff, c); }
            else { g = tt_by_code(f->ff, c); if (!g && nm) g = tt_by_name(f->ff, nm); }
        } else {
            g = -1;
            if (nm && (based || isdiff[c])) g = ff_gid_by_name(f->ff, nm);
            if (g < 0 && !isdiff[c]) g = ff_gid_builtin(f->ff, c);
            if (g < 0 && nm) g = ff_gid_by_name(f->ff, nm);
            if (g < 0) g = ff_is_cid(f->ff) ? ff_gid_by_cid(f->ff, c) : -1;
        }
        f->gid[c] = g;
    }
    int first = inum(dict_get(d, f->dict, "FirstChar"), 0);
    Obj *w = dict_get(d, f->dict, "Widths");
    double miss = num(dict_get(d, desc, "MissingWidth"), 0) / 1000, k = f->type3 ? f->fm.a : 0.001;
    for (int c = 0; c < 256; c++) {
        if (w->t == T_ARR && c >= first && c - first < w->n) f->width[c] = num(arr_get(d, w, c - first), 0) * k;
        else if (w->t == T_ARR) f->width[c] = miss;
        else { double a = f->ff ? ff_advance(f->ff, f->gid[c]) : -1; f->width[c] = a >= 0 ? a : miss ? miss : 0.5; }
    }
}
static void load_cid_widths(Doc *d, Font *f, Obj *df) {
    Obj *w = dict_get(d, df, "W");
    f->dw = num(dict_get(d, df, "DW"), 1000) / 1000;
    if (w->t != T_ARR) return;
    int cap = 0;
    for (int i = 0; i + 1 < w->n; ) {
        int lo = inum(arr_get(d, w, i), 0);
        Obj *b = arr_get(d, w, i + 1);
        int cnt = b->t == T_ARR ? b->n : 1;
        for (int k = 0; k < cnt; k++) {
            if (f->ncw == cap) { cap = cap ? cap * 2 : 64; f->cw = xrealloc(f->cw, cap * sizeof *f->cw); }
            CidW *c = &f->cw[f->ncw++];
            if (b->t == T_ARR) { c->lo = c->hi = lo + k; c->w = num(arr_get(d, b, k), 0) / 1000; }
            else { c->lo = lo; c->hi = inum(b, 0); c->w = num(arr_get(d, w, i + 2), 0) / 1000; }
        }
        i += b->t == T_ARR ? 2 : 3;
    }
}
Font *font_get(Doc *d, Obj *dict) {
    dict = resolve(d, dict);
    for (int i = 0; i < d->nfonts; i++) if (d->fonts[i]->dict == dict) return d->fonts[i];
    Font *f = xcalloc(1, sizeof *f);
    f->dict = dict;
    f->fm = (Mat){ 0.001, 0, 0, 0.001, 0, 0 };
    Obj *sub = dict_get(d, dict, "Subtype"), *df = dict, *bn = dict_get(d, dict, "BaseFont");
    f->type0 = is_name(sub, "Type0"); f->type3 = is_name(sub, "Type3");
    if (f->type0) df = arr_get(d, dict_get(d, dict, "DescendantFonts"), 0);
    const char *name = bn->t == T_NAME ? bn->u.s : "";
    if (strlen(name) > 7 && name[6] == '+') name += 7;
    Obj *desc = dict_get(d, df, "FontDescriptor");
    Obj *tu = dict_get(d, dict, "ToUnicode");
    if (tu->t == T_STREAM) f->touni = cmap_load(d, tu);
    if (f->type3) {
        Obj *m = dict_get(d, dict, "FontMatrix"), *cp = dict_get(d, dict, "CharProcs");
        if (m->t == T_ARR && m->n == 6) f->fm = (Mat){ num(arr_get(d,m,0),0), num(arr_get(d,m,1),0), num(arr_get(d,m,2),0),
                                                      num(arr_get(d,m,3),0), num(arr_get(d,m,4),0), num(arr_get(d,m,5),0) };
        f->res = dict_get(d, dict, "Resources");
        Obj *diff = dict_get(d, dict_get(d, dict, "Encoding"), "Differences");
        for (int i = 0, c = 0; diff->t == T_ARR && i < diff->n; i++) {
            Obj *o = arr_get(d, diff, i);
            if (o->t == T_INT) c = inum(o, 0);
            else if (o->t == T_NAME) { if (c >= 0 && c < 256) f->procs[c] = dict_get(d, cp, o->u.s); c++; }
        }
    } else {
        static const char *const keys[] = { "FontFile", "FontFile2", "FontFile3" };
        for (int i = 0; i < 3 && !f->ff; i++) {
            Obj *ff = dict_get(d, desc, keys[i]);
            if (ff->t != T_STREAM) continue;
            free(f->data.p);
            f->data = stream_decode(d, ff, NULL);
            f->ff = fontfile_open(f->data.p, f->data.n);
        }
        f->embedded = f->ff != NULL;
        if (!f->ff) substitute(f, name, inum(dict_get(d, desc, "Flags"), 0));
    }
    if (f->type0) {
        Obj *enc = dict_get(d, dict, "Encoding"), *cg = dict_get(d, df, "CIDToGIDMap");
        if (enc->t == T_STREAM) { f->cmap = cmap_load(d, enc); f->vertical = f->cmap->vertical; }
        else if (enc->t == T_NAME && enc->n > 1 && !strcmp(enc->u.s + enc->n - 2, "-V")) f->vertical = 1;
        if (cg->t == T_STREAM) { f->cidmap = stream_decode(d, cg, NULL); f->has_cidmap = 1; }
        load_cid_widths(d, f, df);
    } else load_simple(d, f, desc, name);
    if (f->ff) { f->nglyph = ff_glyphs(f->ff); f->glyph = xcalloc(f->nglyph, sizeof *f->glyph); }
    d->fonts = xrealloc(d->fonts, (d->nfonts + 1) * sizeof *d->fonts);
    return d->fonts[d->nfonts++] = f;
}
void font_free(Font *f) {
    for (int i = 0; i < f->nglyph; i++) if (f->glyph[i]) { path_free(f->glyph[i]); free(f->glyph[i]); }
    free(f->glyph); fontfile_free(f->ff); free(f->data.p); free(f->cidmap.p); free(f->cw);
    cmap_free(f->cmap); cmap_free(f->touni); free(f);
}

/* ---- use ------------------------------------------------------------- */

int font_next(Font *f, const uint8_t *s, int n, uint32_t *code) {
    if (!f->type0) { *code = s[0]; return 1; }
    if (f->cmap && f->cmap->nspace) {
        uint32_t c = 0;
        for (int k = 1; k <= 4 && k <= n; k++) {
            c = c << 8 | s[k - 1];
            for (int i = 0; i < f->cmap->nspace; i++) {
                CMapEnt *e = &f->cmap->space[i];
                int ok = e->nb == k;
                for (int b = 0; ok && b < k; b++) {
                    uint32_t v = c >> (8 * b) & 255;
                    ok = v >= (e->lo >> (8 * b) & 255) && v <= (e->hi >> (8 * b) & 255);
                }
                if (ok) { *code = c; return k; }
            }
        }
    }
    if (n < 2) { *code = s[0]; return 1; }
    *code = (uint32_t)s[0] << 8 | s[1];
    return 2;
}
static int cid_of(Font *f, uint32_t code) {
    if (!f->cmap) return (int)code;
    const CMapEnt *e = cmap_find(f->cmap, code);
    return e ? (int)(e->u[0] + code - e->lo) : 0;
}
int font_unicode(Font *f, uint32_t code, uint32_t out[4]) {
    const CMapEnt *e = f->touni ? cmap_find(f->touni, code) : NULL;
    if (e && e->nu) {
        memcpy(out, e->u, sizeof e->u);
        out[e->nu - 1] += code - e->lo;
        if (out[0]) return e->nu;
    }
    if (!f->type0 && f->uni[code & 255]) { out[0] = f->uni[code & 255]; return 1; }
    return 0;
}
int font_gid(Font *f, uint32_t code) {       /* -1 when there is nothing to draw */
    if (!f->type0) {                         /* glyph 0 is an ordinary glyph in Type 1 fonts */
        int g = f->gid[code & 255];
        if (!f->embedded && f->uni[code & 255] == ' ') return -1;
        return g || (f->ff && !ff_is_truetype(f->ff)) ? g : -1;
    }
    if (!f->ff) return 0;
    int cid = cid_of(f, code);
    if (!f->embedded) { uint32_t u[4]; int g = font_unicode(f, code, u) ? standin_gid(f->ff, u[0]) : -1; return g < 0 && ff_is_truetype(f->ff) ? 0 : g; }
    if (f->has_cidmap) return (size_t)cid * 2 + 1 < f->cidmap.n ? f->cidmap.p[cid * 2] << 8 | f->cidmap.p[cid * 2 + 1] : 0;
    return ff_gid_by_cid(f->ff, cid);
}
double font_width(Font *f, uint32_t code) {
    if (!f->type0) return f->width[code & 255];
    int cid = cid_of(f, code);
    for (int i = 0; i < f->ncw; i++) if (cid >= f->cw[i].lo && cid <= f->cw[i].hi) return f->cw[i].w;
    return f->dw;
}
const Path *font_glyph(Font *f, int g) {
    if (!f->ff || g < 0 || g >= f->nglyph) return NULL;
    if (!f->glyph[g]) { f->glyph[g] = xcalloc(1, sizeof(Path)); ff_outline(f->ff, g, f->glyph[g]); }
    return f->glyph[g];
}
