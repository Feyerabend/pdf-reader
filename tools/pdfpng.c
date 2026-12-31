/* pdfpng file.pdf [-r dpi] [-p first[-last]] [-t] [-o prefix]
 * Renders pages to PNG, or prints their text with -t. */
#include "../core/pdf.h"
#include "../app/fonts.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static uint32_t crct[256];
static uint32_t crc(uint32_t c, const uint8_t *p, size_t n) {
    if (!crct[1]) for (uint32_t i = 0; i < 256; i++) { uint32_t v = i; for (int k = 0; k < 8; k++) v = v & 1 ? 0xedb88320u ^ v >> 1 : v >> 1; crct[i] = v; }
    while (n--) c = crct[(c ^ *p++) & 255] ^ c >> 8;
    return c;
}
static void be(uint8_t *p, uint32_t v) { p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16); p[2] = (uint8_t)(v >> 8); p[3] = (uint8_t)v; }
static void chunk(FILE *f, const char *t, const uint8_t *p, size_t n) {
    uint8_t h[8]; be(h, (uint32_t)n); memcpy(h + 4, t, 4);
    fwrite(h, 1, 8, f); if (n) fwrite(p, 1, n, f);
    be(h, ~crc(crc(~0u, h + 4, 4), p, n)); fwrite(h, 1, 4, f);
}
static int write_png(const char *name, const uint8_t *rgba, int w, int h) {   /* stored, uncompressed */
    FILE *f = fopen(name, "wb");
    if (!f) return 0;
    size_t row = (size_t)w * 3 + 1, raw = row * (size_t)h, n = 2;
    uint8_t *r = malloc(raw), *z = malloc(raw + raw / 65535 * 5 + 16), hd[13] = { 0 };
    for (int y = 0; y < h; y++) {
        uint8_t *o = r + row * (size_t)y; *o++ = 0;
        for (int x = 0; x < w; x++, o += 3) memcpy(o, rgba + 4 * ((size_t)y * (size_t)w + (size_t)x), 3);
    }
    z[0] = 0x78; z[1] = 1;
    uint32_t a = 1, b = 0;
    for (size_t i = 0; i < raw; i++) { a = (a + r[i]) % 65521; b = (b + a) % 65521; }
    for (size_t i = 0; i < raw; i += 65535) {
        size_t k = raw - i < 65535 ? raw - i : 65535;
        z[n++] = i + k == raw; z[n++] = (uint8_t)k; z[n++] = (uint8_t)(k >> 8); z[n++] = (uint8_t)~k; z[n++] = (uint8_t)(~k >> 8);
        memcpy(z + n, r + i, k); n += k;
    }
    be(z + n, b << 16 | a); n += 4;
    fwrite("\x89PNG\r\n\x1a\n", 1, 8, f);
    be(hd, (uint32_t)w); be(hd + 4, (uint32_t)h); hd[8] = 8; hd[9] = 2;
    chunk(f, "IHDR", hd, 13); chunk(f, "IDAT", z, n); chunk(f, "IEND", NULL, 0);
    free(r); free(z);
    return fclose(f) == 0;
}
static void put8(uint32_t c) {
    if (c < 0x80) putchar((int)c);
    else if (c < 0x800) { putchar((int)(0xc0 | c >> 6)); putchar((int)(0x80 | (c & 63))); }
    else if (c < 0x10000) { putchar((int)(0xe0 | c >> 12)); putchar((int)(0x80 | (c >> 6 & 63))); putchar((int)(0x80 | (c & 63))); }
    else { putchar((int)(0xf0 | c >> 18)); putchar((int)(0x80 | (c >> 12 & 63))); putchar((int)(0x80 | (c >> 6 & 63))); putchar((int)(0x80 | (c & 63))); }
}
int main(int argc, char **argv) {
    const char *in = NULL, *out = "page"; double dpi = 96; int first = 1, last = 1 << 30, text = 0, bench = 0;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "-r") && i + 1 < argc) dpi = atof(argv[++i]);
        else if (!strcmp(argv[i], "-o") && i + 1 < argc) out = argv[++i];
        else if (!strcmp(argv[i], "-t")) text = 1;
        else if (!strcmp(argv[i], "-b")) bench = 1;
        else if (!strcmp(argv[i], "-p") && i + 1 < argc) { char *e; first = (int)strtol(argv[++i], &e, 10); last = *e == '-' ? atoi(e + 1) : first; }
        else in = argv[i];
    }
    FILE *f = in ? fopen(in, "rb") : NULL;
    if (!f) { fprintf(stderr, "usage: pdfpng file.pdf [-r dpi] [-p first[-last]] [-t] [-b] [-o prefix]\n"); return 2; }
    fseek(f, 0, SEEK_END); long n = ftell(f); rewind(f);
    uint8_t *p = malloc((size_t)n + 1); size_t got = fread(p, 1, (size_t)n, f); fclose(f);
    sysfonts_init(NULL);
    pdf_status st;
    pdf_doc *d = pdf_open(p, got, &st);
    free(p);
    if (!d) { fprintf(stderr, "%s: %s\n", in, st == PDF_NOT_PDF ? "not a PDF" : st == PDF_ENCRYPTED ? "encrypted, not supported" : "damaged"); return 1; }
    for (int i = first; i <= last && i <= pdf_page_count(d); i++) {
        if (text) {
            pdf_char *c; int k = pdf_text(d, i - 1, &c);
            for (int j = 0; j < k; j++) put8(c[j].code);
            putchar('\n'); pdf_free(c);
            continue;
        }
        double w, h, s = dpi / 72; pdf_page_size(d, i - 1, &w, &h);
        int pw = (int)(w * s + 0.999), ph = (int)(h * s + 0.999);
        uint8_t *px = malloc((size_t)pw * (size_t)ph * 4);
        clock_t t = clock();
        pdf_render(d, i - 1, s, 0, 0, px, pw, ph);
        if (bench) printf("page %d: %dx%d %.0f ms\n", i, pw, ph, 1000.0 * (double)(clock() - t) / CLOCKS_PER_SEC);
        else { char name[1024]; snprintf(name, sizeof name, "%s-%d.png", out, i); if (!write_png(name, px, pw, ph)) { perror(name); return 1; } }
        free(px);
    }
    pdf_close(d);
    return 0;
}
