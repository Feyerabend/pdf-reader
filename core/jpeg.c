/* JPEG decoder: baseline and progressive, 8 bits, Huffman coded. */
#include "internal.h"
#include <math.h>

typedef struct { uint8_t bits[17], val[256]; int maxcode[18], valptr[17], mincode[17]; int ok; } HT;
typedef struct {
    int id, h, v, tq, td, ta, pred;
    int bw, bh;                 /* allocated size in blocks */
    int cw, ch;                 /* size in blocks for single-component scans */
    int16_t *coef;
    uint8_t *px;
} Comp;
typedef struct {
    const uint8_t *p; size_t n, pos;
    uint32_t bits; int cnt; int marker;
    uint16_t q[4][64];
    HT dc[4], ac[4];
    Comp c[4]; int nc;
    int w, h, hmax, vmax, mcux, mcuy;
    int progressive, restart, adobe, eobrun;
    int ss, se, ah, al;
} J;

static const uint8_t zz[64] = {
    0,1,8,16,9,2,3,10,17,24,32,25,18,11,4,5,12,19,26,33,40,48,41,34,27,20,13,6,7,14,21,28,
    35,42,49,56,57,50,43,36,29,22,15,23,30,37,44,51,58,59,52,45,38,31,39,46,53,60,61,54,47,55,62,63 };

static int bit(J *j) {
    if (!j->cnt) {
        int c = 0;
        if (!j->marker && j->pos < j->n) {
            c = j->p[j->pos++];
            if (c == 0xff) {
                while (j->pos < j->n && j->p[j->pos] == 0xff) j->pos++;
                int m = j->pos < j->n ? j->p[j->pos++] : 0xd9;
                if (m) { j->marker = m; c = 0; }
            }
        } else if (!j->marker) j->marker = 0xd9;
        j->bits = (uint32_t)c; j->cnt = 8;
    }
    return (int)(j->bits >> --j->cnt) & 1;
}
static int bitsn(J *j, int n) { int v = 0; while (n--) v = v << 1 | bit(j); return v; }
static int extend(int v, int n) { return n && v < 1 << (n - 1) ? v - (1 << n) + 1 : v; }
static int huff(J *j, HT *h) {
    int code = 0;
    if (!h->ok) return 0;
    for (int l = 1; l <= 16; l++) {
        code = code << 1 | bit(j);
        if (code <= h->maxcode[l]) return h->val[(h->valptr[l] + code - h->mincode[l]) & 255];
    }
    return 0;
}
static void ht_build(HT *h) {
    int code = 0, k = 0;
    for (int l = 1; l <= 16; l++) {
        h->valptr[l] = k; h->mincode[l] = code;
        code += h->bits[l]; k += h->bits[l];
        h->maxcode[l] = h->bits[l] ? code - 1 : -1;
        code <<= 1;
    }
    h->ok = 1;
}
static void block(J *j, Comp *c, int16_t *b) {
    if (!j->progressive) {
        int t = huff(j, &j->dc[c->td]) & 15;
        c->pred += extend(bitsn(j, t), t);
        b[0] = (int16_t)c->pred;
        for (int k = 1; k < 64; k++) {
            int rs = huff(j, &j->ac[c->ta]), r = rs >> 4, s = rs & 15;
            if (!s) { if (r != 15) break; k += 15; continue; }
            k += r;
            if (k > 63) break;
            b[zz[k]] = (int16_t)extend(bitsn(j, s), s);
        }
        return;
    }
    if (j->ss == 0) {
        if (!j->ah) {
            int t = huff(j, &j->dc[c->td]) & 15;
            c->pred += extend(bitsn(j, t), t);
            b[0] = (int16_t)(c->pred * (1 << j->al));
        } else if (bit(j)) b[0] |= (int16_t)(1 << j->al);
        return;
    }
    if (!j->ah) {
        if (j->eobrun) { j->eobrun--; return; }
        for (int k = j->ss; k <= j->se; k++) {
            int rs = huff(j, &j->ac[c->ta]), r = rs >> 4, s = rs & 15;
            if (!s) {
                if (r < 15) { j->eobrun = (1 << r) - 1 + bitsn(j, r); break; }
                k += 15; continue;
            }
            k += r;
            if (k > 63) break;
            b[zz[k]] = (int16_t)(extend(bitsn(j, s), s) * (1 << j->al));
        }
        return;
    }
    int p1 = 1 << j->al, k = j->ss;
    if (!j->eobrun) {
        for (; k <= j->se; k++) {
            int rs = huff(j, &j->ac[c->ta]), r = rs >> 4, s = rs & 15, val = 0;
            if (!s) { if (r < 15) { j->eobrun = (1 << r) + bitsn(j, r); break; } }
            else val = bit(j) ? p1 : -p1;
            for (; k <= j->se; k++) {
                int16_t *q = &b[zz[k]];
                if (*q) { if (bit(j) && !(*q & p1)) *q = (int16_t)(*q + (*q > 0 ? p1 : -p1)); }
                else { if (!r) { if (val) *q = (int16_t)val; break; } r--; }
            }
            if (j->marker == 0xd9 && j->pos >= j->n) break;
        }
    }
    if (j->eobrun) {
        for (; k <= j->se; k++) {
            int16_t *q = &b[zz[k]];
            if (*q && bit(j) && !(*q & p1)) *q = (int16_t)(*q + (*q > 0 ? p1 : -p1));
        }
        j->eobrun--;
    }
}
static void do_restart(J *j) {
    j->cnt = 0; j->eobrun = 0;
    for (int i = 0; i < j->nc; i++) j->c[i].pred = 0;
    if (!j->marker) {
        while (j->pos + 1 < j->n && !(j->p[j->pos] == 0xff && j->p[j->pos + 1] && j->p[j->pos + 1] != 0xff)) j->pos++;
        if (j->pos + 1 < j->n) { j->marker = j->p[j->pos + 1]; j->pos += 2; }
    }
    if (j->marker >= 0xd0 && j->marker <= 0xd7) j->marker = 0;
}
static void scan_data(J *j, Comp **sc, int ns) {
    int single = ns == 1, total = single ? sc[0]->cw * sc[0]->ch : j->mcux * j->mcuy;
    j->cnt = 0; j->marker = 0; j->eobrun = 0;
    for (int i = 0; i < ns; i++) sc[i]->pred = 0;
    for (int m = 0; m < total; m++) {
        if (j->restart && m && m % j->restart == 0) do_restart(j);
        if (j->marker && !j->cnt && j->marker == 0xd9) break;
        if (single) block(j, sc[0], sc[0]->coef + 64 * ((size_t)(m / sc[0]->cw) * sc[0]->bw + m % sc[0]->cw));
        else for (int i = 0; i < ns; i++) {
            Comp *c = sc[i];
            int mx = m % j->mcux, my = m / j->mcux;
            for (int v = 0; v < c->v; v++) for (int h = 0; h < c->h; h++)
                block(j, c, c->coef + 64 * ((size_t)(my * c->v + v) * c->bw + mx * c->h + h));
        }
    }
}
static void idct(const int16_t *in, const uint16_t *q, uint8_t *out, int stride, const float cs[8][8]) {
    float t[64];
    for (int u = 0; u < 8; u++) {       /* columns */
        float c[8]; int any = 0;
        for (int k = 0; k < 8; k++) { c[k] = (float)in[k * 8 + u] * q[k * 8 + u]; if (k && in[k * 8 + u]) any = 1; }
        for (int y = 0; y < 8; y++) {
            float s = c[0] * cs[y][0];
            if (any) for (int k = 1; k < 8; k++) s += c[k] * cs[y][k];
            t[y * 8 + u] = s;
        }
    }
    for (int y = 0; y < 8; y++) for (int x = 0; x < 8; x++) {
        float s = 128.5f;
        for (int k = 0; k < 8; k++) s += t[y * 8 + k] * cs[x][k];
        out[y * stride + x] = s < 0 ? 0 : s > 255 ? 255 : (uint8_t)s;
    }
}
static uint8_t clamp8(float v) { return v < 0 ? 0 : v > 254.5f ? 255 : (uint8_t)(v + 0.5f); }

static int parse(J *j) {
    size_t i = 0;
    int got = 0;
    while (i + 4 <= j->n) {
        if (j->p[i] != 0xff) { i++; continue; }
        int m = j->p[i + 1];
        if (m == 0xff) { i++; continue; }
        if (m == 0 || m == 1 || (m >= 0xd0 && m <= 0xd8)) { i += 2; continue; }
        if (m == 0xd9) break;
        size_t len = (size_t)j->p[i + 2] << 8 | j->p[i + 3];
        const uint8_t *s = j->p + i + 4;
        if (len < 2 || i + 2 + len > j->n) break;
        size_t n = len - 2;
        i += 2 + len;
        if (m == 0xdb) {
            while (n >= 65) {
                int pq = s[0] >> 4, tq = s[0] & 3; s++; n--;
                if (pq && n < 128) break;
                for (int k = 0; k < 64; k++) j->q[tq][zz[k]] = (uint16_t)(pq ? s[2 * k] << 8 | s[2 * k + 1] : s[k]);
                s += pq ? 128 : 64; n -= pq ? 128 : 64;
            }
        } else if (m == 0xc4) {
            while (n >= 17) {
                HT *h = (s[0] >> 4 ? j->ac : j->dc) + (s[0] & 3);
                int cnt = 0;
                for (int k = 1; k <= 16; k++) { h->bits[k] = s[k]; cnt += s[k]; }
                s += 17; n -= 17;
                if (cnt > 256 || (size_t)cnt > n) break;
                memcpy(h->val, s, cnt);
                s += cnt; n -= cnt;
                ht_build(h);
            }
        } else if (m == 0xc0 || m == 0xc1 || m == 0xc2) {
            if (j->nc || n < 6 || s[0] != 8) return 0;
            j->progressive = m == 0xc2;
            j->h = s[1] << 8 | s[2]; j->w = s[3] << 8 | s[4];
            int nc = s[5];
            if (!j->w || !j->h || (nc != 1 && nc != 3 && nc != 4) || n < 6 + 3 * (size_t)nc) return 0;
            j->hmax = j->vmax = 1;
            for (int k = 0; k < nc; k++) {
                Comp *c = &j->c[k];
                c->id = s[6 + 3 * k]; c->h = s[7 + 3 * k] >> 4; c->v = s[7 + 3 * k] & 15; c->tq = s[8 + 3 * k] & 3;
                if (c->h < 1 || c->h > 4 || c->v < 1 || c->v > 4) return 0;
                if (c->h > j->hmax) j->hmax = c->h;
                if (c->v > j->vmax) j->vmax = c->v;
            }
            j->nc = nc;
            j->mcux = (j->w + 8 * j->hmax - 1) / (8 * j->hmax);
            j->mcuy = (j->h + 8 * j->vmax - 1) / (8 * j->vmax);
            for (int k = 0; k < nc; k++) {
                Comp *c = &j->c[k];
                c->bw = j->mcux * c->h; c->bh = j->mcuy * c->v;
                c->cw = ((j->w * c->h + j->hmax - 1) / j->hmax + 7) / 8;
                c->ch = ((j->h * c->v + j->vmax - 1) / j->vmax + 7) / 8;
                c->coef = xcalloc((size_t)c->bw * c->bh, 64 * sizeof(int16_t));
            }
        } else if (m == 0xdd && n >= 2) j->restart = s[0] << 8 | s[1];
        else if (m == 0xee && n >= 12 && !memcmp(s, "Adobe", 5)) j->adobe = s[11];
        else if (m == 0xda) {
            Comp *sc[4];
            int ns = s[0];
            if (!j->nc || ns < 1 || ns > j->nc || n < 4 + 2 * (size_t)ns) return got;
            for (int k = 0; k < ns; k++) {
                int f = 0;
                for (int q = 0; q < j->nc; q++) if (j->c[q].id == s[1 + 2 * k]) { sc[k] = &j->c[q]; f = 1; break; }
                if (!f) return got;
                sc[k]->td = s[2 + 2 * k] >> 4 & 3; sc[k]->ta = s[2 + 2 * k] & 3;
            }
            j->ss = s[1 + 2 * ns]; j->se = s[2 + 2 * ns]; j->ah = s[3 + 2 * ns] >> 4; j->al = s[3 + 2 * ns] & 15;
            if (j->se > 63) j->se = 63;
            if (j->al > 13) return got;
            j->pos = i;
            scan_data(j, sc, ns);
            got = 1;
            /* Continue at the next real marker. */
            if (j->marker) i = j->pos >= 2 ? j->pos - 2 : 0; else i = j->pos;
            while (i + 1 < j->n && !(j->p[i] == 0xff && j->p[i + 1] && j->p[i + 1] != 0xff &&
                   !(j->p[i + 1] >= 0xd0 && j->p[i + 1] <= 0xd7))) i++;
        } else if (m >= 0xc3 && m <= 0xcf && m != 0xc8 && m != 0xcc) return 0;   /* lossless, arithmetic */
    }
    return got;
}
int jpeg_decode(const uint8_t *p, size_t n, Jpeg *out) {
    J *j = xcalloc(1, sizeof *j);
    j->p = p; j->n = n; j->adobe = -1;
    int ok = parse(j);
    memset(out, 0, sizeof *out);
    if (ok) {
        float cs[8][8];
        for (int x = 0; x < 8; x++) for (int k = 0; k < 8; k++)
            cs[x][k] = (float)((k ? 0.5 : 0.35355339059327) * cos((2 * x + 1) * k * 3.14159265358979 / 16));
        for (int k = 0; k < j->nc; k++) {
            Comp *c = &j->c[k];
            int stride = c->bw * 8;
            c->px = xmalloc((size_t)stride * c->bh * 8);
            for (int y = 0; y < c->bh; y++) for (int x = 0; x < c->bw; x++)
                idct(c->coef + 64 * ((size_t)y * c->bw + x), j->q[c->tq], c->px + (size_t)y * 8 * stride + x * 8, stride, cs);
        }
        out->w = j->w; out->h = j->h; out->comps = j->nc; out->adobe = j->adobe;
        out->px = xmalloc((size_t)j->w * j->h * j->nc);
        uint8_t *o = out->px;
        int ycc = j->nc == 3 ? j->adobe != 0 : j->nc == 4 ? j->adobe == 2 : 0;
        if (j->nc == 3 && j->adobe < 0 && j->c[0].id == 'R' && j->c[1].id == 'G') ycc = 0;
        for (int y = 0; y < j->h; y++) {
            const uint8_t *row[4];
            for (int k = 0; k < j->nc; k++) row[k] = j->c[k].px + (size_t)(y * j->c[k].v / j->vmax) * j->c[k].bw * 8;
            for (int x = 0; x < j->w; x++, o += j->nc) {
                for (int k = 0; k < j->nc; k++) o[k] = row[k][x * j->c[k].h / j->hmax];
                if (ycc) {
                    float Y = o[0], cb = o[1] - 128.0f, cr = o[2] - 128.0f;
                    o[0] = clamp8(Y + 1.402f * cr);
                    o[1] = clamp8(Y - 0.344136f * cb - 0.714136f * cr);
                    o[2] = clamp8(Y + 1.772f * cb);
                }
            }
        }
    }
    for (int k = 0; k < 4; k++) { free(j->c[k].coef); free(j->c[k].px); }
    free(j);
    return ok;
}
