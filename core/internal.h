/* Internal declarations shared by the core. Not part of the public API. */
#ifndef PDF_INTERNAL_H
#define PDF_INTERNAL_H

#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

/* ---- memory ---------------------------------------------------------- */

typedef struct ArenaBlock ArenaBlock;
typedef struct { ArenaBlock *head; } Arena;

void *xmalloc(size_t n);              /* aborts when out of memory */
void *xcalloc(size_t n, size_t size);
void *xrealloc(void *p, size_t n);
void *arena_alloc(Arena *a, size_t n); /* zeroed, 16-byte aligned */
char *arena_strndup(Arena *a, const char *s, size_t n);
void  arena_free(Arena *a);

typedef struct { uint8_t *p; size_t n, cap; } Buf;
void buf_put(Buf *b, const void *p, size_t n);
void buf_byte(Buf *b, int c);

/* ---- objects --------------------------------------------------------- */

typedef enum {
    T_NULL, T_BOOL, T_INT, T_REAL, T_STR, T_NAME, T_ARR, T_DICT,
    T_STREAM, T_REF, T_OP
} Type;

typedef struct Obj Obj;
struct Obj {
    Type t;
    int n;                /* string length, array/dict count, ref generation */
    union {
        int64_t i;        /* bool, int, ref number */
        double r;
        char *s;          /* string, name, operator; always NUL terminated */
        Obj **a;
        struct { char **k; Obj **v; } d;
        struct { Obj *dict; const uint8_t *p; size_t len; } st;
    } u;
};

typedef struct Doc Doc;

typedef struct {
    const uint8_t *p;
    size_t pos, len;
    Arena *ar;
    int refs;             /* recognise "n g R" */
} Lex;

int  is_space(int c);
int  is_delim(int c);
void lex_skip(Lex *l);
Obj *lex_obj(Lex *l, int depth);      /* NULL at end of input */

typedef struct {
    uint8_t type;         /* 0 free, 1 offset, 2 in object stream */
    uint8_t busy;
    int gen;              /* generation, or index in object stream */
    uint64_t off;         /* offset, or object stream number */
    Obj *obj;
} XRef;

typedef struct { int num; int count; int *nums; size_t *offs; Buf data; } ObjStm;

struct Doc {
    uint8_t *data;
    size_t len;
    Arena ar;
    XRef *xref;
    int nxref;
    Obj *trailer;
    Obj **pages;
    int npages;
    ObjStm **ostm;
    int nostm;
    struct Font **fonts;
    int nfonts;
    int repaired;
};

extern Obj obj_null;

Obj *resolve(Doc *d, Obj *o);                 /* never NULL */
Obj *dict_raw(Obj *o, const char *key);       /* unresolved, NULL if absent */
Obj *dict_get(Doc *d, Obj *o, const char *key);
Obj *dict_get2(Doc *d, Obj *o, const char *key, const char *abbrev);
Obj *arr_get(Doc *d, Obj *o, int i);
Obj *stream_dict(Obj *o);                     /* dict of a stream, or o */
int  is_num(const Obj *o);
double num(const Obj *o, double def);
int  inum(const Obj *o, int def);
int  is_name(const Obj *o, const char *s);

/* ---- filters --------------------------------------------------------- */

/* Kind of image data left when a stream ends in an image codec. */
enum { IMG_NONE, IMG_JPEG, IMG_UNSUPPORTED };

/* Decodes a stream. If image is non-NULL, decoding stops at an image codec
 * and *image says which; otherwise such data gives an empty result. */
Buf  stream_decode(Doc *d, Obj *st, int *image);
void inflate_data(const uint8_t *p, size_t n, Buf *out, int zlib);

typedef struct { int w, h, comps; int adobe; uint8_t *px; } Jpeg;
int jpeg_decode(const uint8_t *p, size_t n, Jpeg *out);  /* 1 on success */

/* ---- geometry and raster --------------------------------------------- */

typedef struct { double a, b, c, d, e, f; } Mat;
Mat  mat_mul(Mat m, Mat n);                   /* m applied first, then n */
int  mat_inv(Mat m, Mat *out);
void mat_pt(Mat m, double x, double y, double *ox, double *oy);
extern const Mat mat_id;

typedef struct { uint8_t op; float x, y; } PathPt; /* 'M' 'L' 'C'(x3) 'Z' */
typedef struct { PathPt *p; int n, cap; } Path;
void path_add(Path *p, int op, double x, double y);
void path_curve(Path *p, double x1, double y1, double x2, double y2, double x3, double y3);
void path_quad(Path *p, double x0, double y0, double x1, double y1, double x2, double y2);
void path_append(Path *dst, const Path *src, Mat m);
void path_free(Path *p);

typedef struct { int x0, y0, x1, y1; } IRect;
/* 8-bit coverage over a rectangle. */
typedef struct { IRect r; uint8_t *px; } Mask;

typedef struct {
    double width; int cap, join; double miter;
    double *dash; int ndash; double phase;
} Stroke;

Mask *mask_fill(const Path *p, Mat m, int evenodd, IRect clip);
Mask *mask_stroke(const Path *p, Mat m, const Stroke *s, IRect clip);
void  mask_free(Mask *m);

/* ---- fonts ----------------------------------------------------------- */

typedef struct FontFile FontFile;  /* TrueType, CFF or Type 1 program */
FontFile *fontfile_open(const uint8_t *p, size_t n);  /* copies nothing */
void fontfile_free(FontFile *f);
int  ff_is_truetype(const FontFile *f);
int  ff_is_cid(const FontFile *f);
int  ff_glyphs(const FontFile *f);
int  ff_gid_by_name(const FontFile *f, const char *name);   /* -1 if none */
int  ff_gid_by_cid(const FontFile *f, int cid);
int  ff_gid_builtin(const FontFile *f, int code);           /* own encoding */
int  ff_gid_cmap(const FontFile *f, int plat, int enc, uint32_t c); /* -1: no table */
int  ff_gid_unicode(const FontFile *f, uint32_t c);         /* 0 if none */
int  ff_outline(FontFile *f, int gid, Path *out);  /* in 1-unit em space */
double ff_advance(FontFile *f, int gid);     /* em units, <0 unknown */

const char *glyph_name(uint32_t u, int *from);     /* next listed name for u, or NULL; start with *from = 0 */
uint32_t glyph_unicode(const char *name);          /* 0 if unknown */
const char *encoding_name(const char *enc, int code); /* NULL if none */
const char *cff_std_string(int sid);

#endif
