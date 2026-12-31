#ifndef COLOR_H
#define COLOR_H
#include "internal.h"

typedef struct Func Func;
Func *func_load(Doc *d, Arena *ar, Obj *o, int depth);   /* NULL if unusable */
/* out must hold 32 values. Returns the output count. */
int   func_eval(const Func *f, const double *in, int nin, double *out);

enum { CS_GRAY, CS_RGB, CS_CMYK, CS_LAB, CS_INDEXED, CS_TINT, CS_PATTERN };
typedef struct CSpace CSpace;
struct CSpace {
    int kind, n;
    CSpace *base;              /* indexed, tint, uncoloured pattern */
    const uint8_t *lut; size_t nlut; int hival;
    Func *fn; int none;
    double white[3], range[4];
};
CSpace *cspace_load(Doc *d, Arena *ar, Obj *res, Obj *o, int depth);   /* never NULL */
CSpace *cspace_device(int n);
void cspace_rgb(const CSpace *cs, const double *c, uint8_t rgb[3]);
void cspace_initial(const CSpace *cs, double *c);
#endif
