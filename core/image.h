#ifndef IMAGE_H
#define IMAGE_H
#include "color.h"

/* Decoded picture, already shrunk by whole factors. n is 4 (premultiplied
 * RGBA) or 1 (coverage). */
typedef struct { int w, h, n; uint8_t *px; double fw, fh; } Image;  /* fw, fh: exact size after shrinking */

enum { IMGKIND_COLOR, IMGKIND_STENCIL, IMGKIND_ALPHA, IMGKIND_MASK };
Image *image_load(Doc *d, Arena *ar, Obj *res, Obj *st, int kind, int fx, int fy);
void image_free(Image *im);
/* u, v in the unit square, v downwards. Writes n bytes. */
void image_sample(const Image *im, double u, double v, int smooth, uint8_t *out);
#endif
