#ifndef PDFFONT_H
#define PDFFONT_H
#include "internal.h"

typedef struct { uint32_t lo, hi; uint8_t nb, nu; uint32_t u[4]; } CMapEnt;
typedef struct { CMapEnt *e; int n, cap; CMapEnt *space; int nspace; int vertical; } CMap;
typedef struct { int lo, hi; double w; } CidW;

typedef struct Font {
    Obj *dict;
    FontFile *ff;
    Buf data;                       /* embedded program */
    int embedded, type0, type3, vertical;
    int gid[256];
    uint32_t uni[256];
    double width[256];              /* in text space units; <0 unknown */
    CMap *cmap, *touni;             /* cmap NULL: two-byte identity */
    CidW *cw; int ncw; double dw;
    Buf cidmap; int has_cidmap;
    Path **glyph; int nglyph;       /* outline cache by gid */
    Mat fm; Obj *procs[256]; Obj *res;   /* Type 3 */
    int fake_italic;
} Font;

Font *font_get(Doc *d, Obj *dict);
void  font_free(Font *f);
/* Reads the next character. Returns bytes used. */
int   font_next(Font *f, const uint8_t *s, int n, uint32_t *code);
int   font_gid(Font *f, uint32_t code);
double font_width(Font *f, uint32_t code);
int   font_unicode(Font *f, uint32_t code, uint32_t out[4]);
const Path *font_glyph(Font *f, int gid);
const uint8_t *font_provider(const char *name, int flags, size_t *len);
#endif
