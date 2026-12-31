/* Stream filters: Flate, LZW, ASCII85, ASCIIHex, RunLength and predictors. */
#include "internal.h"

#define MAX_OUT ((size_t)1 << 30)   /* guard against decompression bombs */

/* ---- inflate (RFC 1950/1951) ----------------------------------------- */

typedef struct { const uint8_t *p; size_t n, pos; uint32_t bits; int cnt; int eof; } Bits;
typedef struct { uint16_t count[16], sym[288]; } Huff;

static int getbits(Bits *b, int n) {
    while (b->cnt < n) {
        uint32_t c = 0;
        if (b->pos < b->n) c = b->p[b->pos++];
        else if (++b->eof > 4) return 0;
        b->bits |= c << b->cnt;
        b->cnt += 8;
    }
    int v = (int)(b->bits & ((1u << n) - 1));
    b->bits >>= n; b->cnt -= n;
    return v;
}
static void huff_build(Huff *h, const uint8_t *len, int n) {
    uint16_t offs[16];
    memset(h, 0, sizeof *h);
    for (int i = 0; i < n; i++) h->count[len[i]]++;
    h->count[0] = 0;
    offs[1] = 0;
    for (int i = 1; i < 15; i++) offs[i + 1] = offs[i] + h->count[i];
    for (int i = 0; i < n; i++) if (len[i]) h->sym[offs[len[i]]++] = (uint16_t)i;
}
static int huff_get(Bits *b, const Huff *h) {
    int code = 0, first = 0, index = 0;
    for (int i = 1; i < 16; i++) {
        code |= getbits(b, 1);
        int c = h->count[i];
        if (code - c < first) return h->sym[index + code - first];
        index += c; first += c;
        first <<= 1; code <<= 1;
    }
    return -1;
}
void inflate_data(const uint8_t *p, size_t n, Buf *out, int zlib) {
    static const uint16_t lbase[] = {3,4,5,6,7,8,9,10,11,13,15,17,19,23,27,31,35,43,51,59,67,83,99,115,131,163,195,227,258};
    static const uint8_t lext[] = {0,0,0,0,0,0,0,0,1,1,1,1,2,2,2,2,3,3,3,3,4,4,4,4,5,5,5,5,0};
    static const uint16_t dbase[] = {1,2,3,4,5,7,9,13,17,25,33,49,65,97,129,193,257,385,513,769,1025,1537,2049,3073,4097,6145,8193,12289,16385,24577};
    static const uint8_t dext[] = {0,0,0,0,1,1,2,2,3,3,4,4,5,5,6,6,7,7,8,8,9,9,10,10,11,11,12,12,13,13};
    static const uint8_t order[] = {16,17,18,0,8,7,9,6,10,5,11,4,12,3,13,2,14,1,15};
    Bits b = { p, n, 0, 0, 0, 0 };
    if (zlib && n >= 2 && (p[0] & 15) == 8 && (p[0] * 256 + p[1]) % 31 == 0) b.pos = 2;
    int last = 0;
    while (!last && b.eof <= 4 && out->n < MAX_OUT) {
        last = getbits(&b, 1);
        int type = getbits(&b, 2);
        if (type == 3) return;
        if (type == 0) {
            b.pos -= (size_t)(b.cnt / 8);       /* give whole bytes back */
            b.bits = 0; b.cnt = 0;
            if (b.pos + 4 > n) return;
            size_t len = p[b.pos] | (size_t)p[b.pos + 1] << 8;
            b.pos += 4;
            if (len > n - b.pos) len = n - b.pos;
            buf_put(out, p + b.pos, len);
            b.pos += len;
            continue;
        }
        Huff hl, hd;
        uint8_t len[320] = {0};
        if (type == 1) {
            for (int i = 0; i < 288; i++) len[i] = i < 144 ? 8 : i < 256 ? 9 : i < 280 ? 7 : 8;
            huff_build(&hl, len, 288);
            memset(len, 5, 30);
            huff_build(&hd, len, 30);
        } else {
            int nl = getbits(&b, 5) + 257, nd = getbits(&b, 5) + 1, nc = getbits(&b, 4) + 4;
            for (int i = 0; i < nc; i++) len[order[i]] = (uint8_t)getbits(&b, 3);
            huff_build(&hl, len, 19);
            memset(len, 0, sizeof len);
            for (int i = 0; i < nl + nd; ) {
                int s = huff_get(&b, &hl);
                if (s < 0) return;
                if (s < 16) { len[i++] = (uint8_t)s; continue; }
                int prev = 0, rep;
                if (s == 16) { if (!i) return; prev = len[i - 1]; rep = 3 + getbits(&b, 2); }
                else if (s == 17) rep = 3 + getbits(&b, 3);
                else rep = 11 + getbits(&b, 7);
                if (i + rep > nl + nd) return;
                while (rep--) len[i++] = (uint8_t)prev;
            }
            if (nl > 288) return;
            huff_build(&hl, len, nl);
            huff_build(&hd, len + nl, nd);
        }
        while (b.eof <= 4 && out->n < MAX_OUT) {
            int s = huff_get(&b, &hl);
            if (s < 0) return;
            if (s < 256) { buf_byte(out, s); continue; }
            if (s == 256) break;
            s -= 257;
            if (s > 28) return;
            int l = lbase[s] + getbits(&b, lext[s]);
            int ds = huff_get(&b, &hd);
            if (ds < 0 || ds > 29) return;
            size_t dist = dbase[ds] + (size_t)getbits(&b, dext[ds]);
            if (dist > out->n) return;
            while (l--) { uint8_t c = out->p[out->n - dist]; buf_byte(out, c); }
        }
    }
}

/* ---- the other filters ----------------------------------------------- */

static void lzw(const uint8_t *p, size_t n, Buf *out, int early) {
    static const int CLEAR = 256, END = 257;
    uint16_t *prefix = xmalloc(4097 * sizeof *prefix);
    uint8_t *suffix = xmalloc(4097), *stack = xmalloc(4097);
    int next = 258, width = 9, prev = -1, first = 0;
    uint32_t bits = 0; int cnt = 0;
    for (size_t i = 0; i < n && out->n < MAX_OUT; ) {
        while (cnt < width && i < n) { bits = bits << 8 | p[i++]; cnt += 8; }
        while (cnt >= width) {
            int code = (int)(bits >> (cnt - width)) & ((1 << width) - 1);
            cnt -= width;
            if (code == END) goto done;
            if (code == CLEAR) { next = 258; width = 9; prev = -1; continue; }
            int c = code, sp = 0;
            if (prev < 0) { if (code > 255) goto done; }
            else if (code >= next) { if (code > next) goto done; stack[sp++] = (uint8_t)first; c = prev; }
            while (c > 257 && sp < 4096) { stack[sp++] = suffix[c]; c = prefix[c]; }
            first = c & 255;
            buf_byte(out, first);
            while (sp) buf_byte(out, stack[--sp]);
            if (prev >= 0 && next < 4096) { prefix[next] = (uint16_t)prev; suffix[next++] = (uint8_t)first; }
            prev = code;
            width = next + early >= 2048 ? 12 : next + early >= 1024 ? 11 : next + early >= 512 ? 10 : 9;
        }
    }
done:
    free(prefix); free(suffix); free(stack);
}
static void ascii85(const uint8_t *p, size_t n, Buf *out) {
    uint32_t v = 0; int k = 0;
    for (size_t i = 0; i < n; i++) {
        int c = p[i];
        if (is_space(c)) continue;
        if (c == '~') break;
        if (c == 'z' && !k) { buf_put(out, "\0\0\0\0", 4); continue; }
        if (c < '!' || c > 'u') continue;
        v = v * 85 + (uint32_t)(c - '!');
        if (++k == 5) {
            for (int j = 3; j >= 0; j--) buf_byte(out, (int)(v >> (8 * j)) & 255);
            v = 0; k = 0;
        }
    }
    if (k > 1) {
        for (int j = k; j < 5; j++) v = v * 85 + 84;
        for (int j = 0; j < k - 1; j++) buf_byte(out, (int)(v >> (24 - 8 * j)) & 255);
    }
}
static void asciihex(const uint8_t *p, size_t n, Buf *out) {
    int hi = -1;
    for (size_t i = 0; i < n && p[i] != '>'; i++) {
        int c = p[i], v;
        if (c >= '0' && c <= '9') v = c - '0';
        else if ((c | 32) >= 'a' && (c | 32) <= 'f') v = (c | 32) - 'a' + 10;
        else continue;
        if (hi < 0) hi = v; else { buf_byte(out, hi * 16 + v); hi = -1; }
    }
    if (hi >= 0) buf_byte(out, hi * 16);
}
static void runlength(const uint8_t *p, size_t n, Buf *out) {
    for (size_t i = 0; i < n && p[i] != 128 && out->n < MAX_OUT; ) {
        int c = p[i++];
        if (c < 128) {
            size_t k = (size_t)c + 1;
            if (k > n - i) k = n - i;
            buf_put(out, p + i, k); i += k;
        } else if (i < n) { for (int k = 257 - c; k--; ) buf_byte(out, p[i]); i++; }
    }
}
static int iabs(int v) { return v < 0 ? -v : v; }

static void predictor(Doc *d, Obj *parms, Buf *b) {
    int pred = inum(dict_get(d, parms, "Predictor"), 1);
    if (pred < 2) return;
    int colors = inum(dict_get(d, parms, "Colors"), 1), bpc = inum(dict_get(d, parms, "BitsPerComponent"), 8);
    int cols = inum(dict_get(d, parms, "Columns"), 1);
    if (colors < 1 || colors > 32 || bpc < 1 || bpc > 16 || cols < 1 || cols > 1 << 24) return;
    size_t bpp = ((size_t)colors * bpc + 7) / 8, row = ((size_t)colors * bpc * cols + 7) / 8;
    if (pred == 2) {
        for (size_t y = 0; y + row <= b->n; y += row) {
            uint8_t *r = b->p + y;
            if (bpc == 8) for (size_t i = bpp; i < row; i++) r[i] = (uint8_t)(r[i] + r[i - bpp]);
            else if (bpc == 16) for (size_t i = bpp; i + 1 < row; i += 2) {
                int v = (r[i] << 8 | r[i + 1]) + (r[i - bpp] << 8 | r[i - bpp + 1]);
                r[i] = (uint8_t)(v >> 8); r[i + 1] = (uint8_t)v;
            }
        }
        return;
    }
    size_t o = 0;
    uint8_t *zero = xcalloc(row, 1), *up = zero;
    for (size_t y = 0; y + 1 < b->n; y += row + 1) {
        int f = b->p[y];
        size_t len = b->n - y - 1 < row ? b->n - y - 1 : row;
        uint8_t *dst = b->p + o;
        memmove(dst, b->p + y + 1, len);        /* dst never passes src */
        for (size_t i = 0; i < len; i++) {
            int a = i >= bpp ? dst[i - bpp] : 0, u = up[i], c = i >= bpp ? up[i - bpp] : 0, v = 0;
            if (f == 1) v = a;
            else if (f == 2) v = u;
            else if (f == 3) v = (a + u) / 2;
            else if (f == 4) {
                int q = a + u - c, pa = iabs(q - a), pb = iabs(q - u), pc = iabs(q - c);
                v = pa <= pb && pa <= pc ? a : pb <= pc ? u : c;
            }
            dst[i] = (uint8_t)(dst[i] + v);
        }
        up = dst;
        o += len;
        if (len < row) break;
    }
    b->n = o;
    free(zero);
}

Buf stream_decode(Doc *d, Obj *st, int *image) {
    Buf cur = {0};
    if (image) *image = IMG_NONE;
    if (!st || st->t != T_STREAM) return cur;
    buf_put(&cur, st->u.st.p, st->u.st.len);
    Obj *f = dict_get2(d, st, "Filter", "F"), *pm = dict_get2(d, st, "DecodeParms", "DP");
    int n = f->t == T_ARR ? f->n : f->t == T_NAME ? 1 : 0;
    for (int i = 0; i < n; i++) {
        Obj *name = f->t == T_ARR ? arr_get(d, f, i) : f;
        Obj *parms = pm->t == T_ARR ? arr_get(d, pm, i) : pm;
        const char *s = name->t == T_NAME ? name->u.s : "";
        Buf out = {0};
        if (!strcmp(s, "FlateDecode") || !strcmp(s, "Fl")) { inflate_data(cur.p, cur.n, &out, 1); predictor(d, parms, &out); }
        else if (!strcmp(s, "LZWDecode") || !strcmp(s, "LZW")) {
            lzw(cur.p, cur.n, &out, inum(dict_get(d, parms, "EarlyChange"), 1));
            predictor(d, parms, &out);
        }
        else if (!strcmp(s, "ASCII85Decode") || !strcmp(s, "A85")) ascii85(cur.p, cur.n, &out);
        else if (!strcmp(s, "ASCIIHexDecode") || !strcmp(s, "AHx")) asciihex(cur.p, cur.n, &out);
        else if (!strcmp(s, "RunLengthDecode") || !strcmp(s, "RL")) runlength(cur.p, cur.n, &out);
        else if (!strcmp(s, "Crypt")) continue;
        else {
            if (image) *image = !strcmp(s, "DCTDecode") || !strcmp(s, "DCT") ? IMG_JPEG : IMG_UNSUPPORTED;
            else cur.n = 0;
            return cur;
        }
        free(cur.p);
        cur = out;
    }
    return cur;
}
