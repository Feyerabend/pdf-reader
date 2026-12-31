/* Image XObjects and inline images. */
#include "image.h"
#include <math.h>

typedef struct { uint32_t key; uint8_t rgb[3], set; } Memo;

Image *image_load(Doc *d, Arena *ar, Obj *res, Obj *st, int kind, int fx, int fy) {
    int w = inum(dict_get2(d, st, "Width", "W"), 0), h = inum(dict_get2(d, st, "Height", "H"), 0);
    int bpc = inum(dict_get2(d, st, "BitsPerComponent", "BPC"), 8), codec = 0, nc;
    if (kind == IMGKIND_STENCIL || kind == IMGKIND_MASK) bpc = 1;
    Buf b = stream_decode(d, st, &codec);
    uint8_t *data = b.p; size_t len = b.n;
    Jpeg jp = {0};
    Obj *cso = dict_get2(d, st, "ColorSpace", "CS"), *dec = dict_get2(d, st, "Decode", "D"), *key = dict_get(d, st, "Mask");
    CSpace *cs = NULL;
    if (codec == IMG_UNSUPPORTED || (codec == IMG_JPEG && !jpeg_decode(b.p, b.n, &jp))) { free(b.p); return NULL; }
    if (codec == IMG_JPEG) { w = jp.w; h = jp.h; bpc = 8; data = jp.px; len = (size_t)w * (size_t)h * (size_t)jp.comps; }
    if (w < 1 || h < 1 || w > 1 << 20 || h > 1 << 20 || (bpc != 1 && bpc != 2 && bpc != 4 && bpc != 8 && bpc != 16)) goto fail;
    if (kind == IMGKIND_COLOR) {
        if (cso->t != T_NULL) cs = cspace_load(d, ar, res, cso, 0);
        if (codec == IMG_JPEG && (!cs || cs->n != jp.comps)) cs = cspace_device(jp.comps);
        if (!cs) cs = cspace_device(1);
        nc = cs->n;
        if (nc < 1) goto fail;
    } else nc = codec == IMG_JPEG ? jp.comps : 1;

    if (fx < 1) fx = 1;
    if (fy < 1) fy = 1;
    if (fx > w) fx = w;
    if (fy > h) fy = h;
    int ow = (w + fx - 1) / fx, oh = (h + fy - 1) / fy, n = kind == IMGKIND_COLOR ? 4 : 1;
    if ((double)ow * oh > 4e8) goto fail;
    Image *im = xcalloc(1, sizeof *im);
    im->w = ow; im->h = oh; im->n = n; im->fw = (double)w / fx; im->fh = (double)h / fy;
    im->px = xmalloc((size_t)ow * (size_t)oh * (size_t)n);

    double dmin[32], dmul[32], maxv = (double)((1 << bpc) - 1);
    int plain = 1;
    for (int c = 0; c < nc && c < 32; c++) {
        double lo = 0, hi = 1;
        if (cs && cs->kind == CS_INDEXED) hi = maxv;
        if (cs && cs->kind == CS_LAB) { lo = c ? cs->range[2 * c - 2] : 0; hi = c ? cs->range[2 * c - 1] : 100; }
        double l0 = lo, h0 = hi;
        if (dec->t == T_ARR && dec->n >= 2 * nc) { lo = num(arr_get(d, dec, 2 * c), lo); hi = num(arr_get(d, dec, 2 * c + 1), hi); }
        if (lo != l0 || hi != h0) plain = 0;
        dmin[c] = lo; dmul[c] = (hi - lo) / maxv;
    }
    int ck[64], haskey = kind == IMGKIND_COLOR && key->t == T_ARR && key->n >= 2 * nc && nc <= 32;
    if (haskey) for (int c = 0; c < 2 * nc; c++) ck[c] = inum(arr_get(d, key, c), 0);

    size_t stride = ((size_t)w * (size_t)nc * (size_t)bpc + 7) / 8;
    uint32_t *acc = xcalloc((size_t)ow * (size_t)n, sizeof *acc);
    uint8_t *row = xmalloc((size_t)w * (size_t)n), *pad = xcalloc(stride + 1, 1), lut1[256], lut3[256][3];
    int *v = xmalloc((size_t)nc * sizeof *v);
    Memo *memo = NULL;
    int fast = cs && plain && bpc == 8 && !haskey ? (cs->kind == CS_RGB ? 3 : cs->kind == CS_GRAY ? 1 : 0) : 0;
    if (nc == 1 && bpc <= 8) for (int i = 0; i <= (int)maxv; i++) {
        double t[32] = { dmin[0] + i * dmul[0] };
        if (cs) cspace_rgb(cs, t, lut3[i]);
        else { double a = kind == IMGKIND_ALPHA ? t[0] : 1 - t[0]; lut1[i] = (uint8_t)((a < 0 ? 0 : a > 1 ? 1 : a) * 255 + 0.5); }
    }
    if (cs && nc > 1 && !fast) memo = xcalloc(8192, sizeof *memo);
    int rows = 0;
    for (int y = 0; y < h; y++) {
        size_t at = (size_t)y * stride;
        const uint8_t *s = data ? data + at : pad;
        int missing = at >= len;
        if (missing) s = pad;
        else if (at + stride > len) { memset(pad, 0, stride); memcpy(pad, s, len - at); s = pad; }
        if (missing && kind != IMGKIND_ALPHA) memset(row, 0, (size_t)w * (size_t)n);     /* truncated: leave blank */
        else if (fast == 3) for (int x = 0; x < w; x++) { row[4*x] = s[3*x]; row[4*x+1] = s[3*x+1]; row[4*x+2] = s[3*x+2]; row[4*x+3] = 255; }
        else if (fast == 1) for (int x = 0; x < w; x++) { row[4*x] = row[4*x+1] = row[4*x+2] = s[x]; row[4*x+3] = 255; }
        else for (int x = 0; x < w; x++) {
            for (int c = 0; c < nc; c++) {
                size_t i = (size_t)x * (size_t)nc + (size_t)c;
                if (bpc == 8) v[c] = s[i];
                else if (bpc == 16) v[c] = s[2 * i] << 8 | s[2 * i + 1];
                else { size_t bit = i * (size_t)bpc; v[c] = s[bit >> 3] >> (8 - bpc - (int)(bit & 7)) & ((1 << bpc) - 1); }
            }
            if (n == 1) {
                if (bpc <= 8 && nc == 1) row[x] = lut1[v[0]];
                else { double a = dmin[0] + v[0] * dmul[0]; row[x] = (uint8_t)((a < 0 ? 0 : a > 1 ? 1 : a) * 255 + 0.5); }
                continue;
            }
            uint8_t *o = row + 4 * x;
            if (haskey) {
                int in = 1;
                for (int c = 0; c < nc; c++) if (v[c] < ck[2 * c] || v[c] > ck[2 * c + 1]) in = 0;
                if (in) { memset(o, 0, 4); continue; }
            }
            o[3] = 255;
            if (nc == 1 && bpc <= 8) { memcpy(o, lut3[v[0]], 3); continue; }
            uint32_t k = 0; Memo *m = NULL;
            if (memo && nc <= 4) {
                for (int c = 0; c < nc; c++) k = k << 8 | (uint32_t)(bpc == 16 ? v[c] >> 8 : v[c]);
                m = &memo[(k * 2654435761u) >> 19];
                if (m->set && m->key == k) { memcpy(o, m->rgb, 3); continue; }
            }
            double t[32];
            for (int c = 0; c < nc; c++) t[c] = dmin[c] + v[c] * dmul[c];
            cspace_rgb(cs, t, o);
            if (m) { m->key = k; m->set = 1; memcpy(m->rgb, o, 3); }
        }
        if (fx == 1 && fy == 1) { memcpy(im->px + (size_t)y * (size_t)w * (size_t)n, row, (size_t)w * (size_t)n); continue; }
        for (int x = 0, ox = 0, k = 0; x < w; x++) {
            for (int c = 0; c < n; c++) acc[ox * n + c] += row[x * n + c];
            if (++k == fx) { k = 0; ox++; }
        }
        if (++rows == fy || y == h - 1) {
            uint8_t *o = im->px + (size_t)(y / fy) * (size_t)ow * (size_t)n;
            for (int ox = 0; ox < ow; ox++) {
                int cols = ox == ow - 1 ? w - ox * fx : fx;
                uint32_t div = (uint32_t)(cols * rows);
                for (int c = 0; c < n; c++) o[ox * n + c] = (uint8_t)((acc[ox * n + c] + div / 2) / div);
            }
            memset(acc, 0, (size_t)ow * (size_t)n * sizeof *acc);
            rows = 0;
        }
    }
    free(acc); free(row); free(pad); free(v); free(memo); free(b.p); free(jp.px);
    return im;
fail:
    free(b.p); free(jp.px);
    return NULL;
}
void image_free(Image *im) { if (im) { free(im->px); free(im); } }

void image_sample(const Image *im, double u, double v, int smooth, uint8_t *out) {
    double x = u * im->fw, y = v * im->fh;
    int n = im->n;
    if (!smooth) {
        int ix = (int)floor(x), iy = (int)floor(y);
        ix = ix < 0 ? 0 : ix >= im->w ? im->w - 1 : ix; iy = iy < 0 ? 0 : iy >= im->h ? im->h - 1 : iy;
        memcpy(out, im->px + ((size_t)iy * (size_t)im->w + (size_t)ix) * (size_t)n, (size_t)n);
        return;
    }
    x -= 0.5; y -= 0.5;
    int x0 = (int)floor(x), y0 = (int)floor(y);
    int fx = (int)((x - x0) * 256), fy = (int)((y - y0) * 256), x1 = x0 + 1, y1 = y0 + 1;
#define CL(a, m) ((a) < 0 ? 0 : (a) >= (m) ? (m) - 1 : (a))
    x0 = CL(x0, im->w); x1 = CL(x1, im->w); y0 = CL(y0, im->h); y1 = CL(y1, im->h);
    const uint8_t *a = im->px + (size_t)y0 * (size_t)im->w * (size_t)n, *b = im->px + (size_t)y1 * (size_t)im->w * (size_t)n;
    for (int c = 0; c < n; c++) {
        int t = a[x0 * n + c] * (256 - fx) + a[x1 * n + c] * fx, q = b[x0 * n + c] * (256 - fx) + b[x1 * n + c] * fx;
        out[c] = (uint8_t)((t * (256 - fy) + q * fy + 32768) >> 16);
    }
}
