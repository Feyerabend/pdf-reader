/* Stand-ins for fonts that a document names but does not include. */
#include "fonts.h"
#include "../core/pdf.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Order: regular, bold, italic, bold italic. NULL ends a list of sets. */
typedef const char *Set[4];
static const Set sans[] = {
    { "LiberationSans-Regular.ttf", "LiberationSans-Bold.ttf", "LiberationSans-Italic.ttf", "LiberationSans-BoldItalic.ttf" },
    { "Arial.ttf", "Arial Bold.ttf", "Arial Italic.ttf", "Arial Bold Italic.ttf" },
    { "arial.ttf", "arialbd.ttf", "ariali.ttf", "arialbi.ttf" },
    { "DejaVuSans.ttf", "DejaVuSans-Bold.ttf", "DejaVuSans-Oblique.ttf", "DejaVuSans-BoldOblique.ttf" }, 
    { "NimbusSans-Regular", "NimbusSans-Bold", "NimbusSans-Italic", "NimbusSans-BoldItalic" }, { 0 } };
static const Set serif[] = {
    { "LiberationSerif-Regular.ttf", "LiberationSerif-Bold.ttf", "LiberationSerif-Italic.ttf", "LiberationSerif-BoldItalic.ttf" },
    { "Times New Roman.ttf", "Times New Roman Bold.ttf", "Times New Roman Italic.ttf", "Times New Roman Bold Italic.ttf" },
    { "times.ttf", "timesbd.ttf", "timesi.ttf", "timesbi.ttf" },
    { "DejaVuSerif.ttf", "DejaVuSerif-Bold.ttf", "DejaVuSerif-Italic.ttf", "DejaVuSerif-BoldItalic.ttf" }, 
    { "NimbusRoman-Regular", "NimbusRoman-Bold", "NimbusRoman-Italic", "NimbusRoman-BoldItalic" }, { 0 } };
static const Set fixed[] = {
    { "LiberationMono-Regular.ttf", "LiberationMono-Bold.ttf", "LiberationMono-Italic.ttf", "LiberationMono-BoldItalic.ttf" },
    { "Courier New.ttf", "Courier New Bold.ttf", "Courier New Italic.ttf", "Courier New Bold Italic.ttf" },
    { "cour.ttf", "courbd.ttf", "couri.ttf", "courbi.ttf" },
    { "DejaVuSansMono.ttf", "DejaVuSansMono-Bold.ttf", "DejaVuSansMono-Oblique.ttf", "DejaVuSansMono-BoldOblique.ttf" }, 
    { "NimbusMonoPS-Regular", "NimbusMonoPS-Bold", "NimbusMonoPS-Italic", "NimbusMonoPS-BoldItalic" }, { 0 } };
static const Set symbol[] = { { "Symbol.ttf", 0, 0, 0 }, { "symbol.ttf", 0, 0, 0 }, { "StandardSymbolsPS", 0, 0, 0 }, { "DejaVuSans.ttf", 0, 0, 0 }, { 0 } };
static const Set dingbats[] = { { "ZapfDingbats.ttf", 0, 0, 0 }, { "D050000L", 0, 0, 0 }, { "DejaVuSans.ttf", 0, 0, 0 }, { "seguisym.ttf", 0, 0, 0 }, { 0 } };

static char own[1024];
static const char *const dirs[] = {
    own,
#if defined(__APPLE__)
    "/System/Library/Fonts/Supplemental", "/System/Library/Fonts", "/Library/Fonts",
#elif defined(_WIN32)
    "C:/Windows/Fonts",
#else
    "/usr/share/fonts/truetype/liberation", "/usr/share/fonts/truetype/liberation2", "/usr/share/fonts/liberation",
    "/usr/share/fonts/liberation-sans", "/usr/share/fonts/liberation-serif", "/usr/share/fonts/liberation-mono",
    "/usr/share/fonts/liberation-sans-fonts", "/usr/share/fonts/liberation-serif-fonts", "/usr/share/fonts/liberation-mono-fonts", "/usr/share/fonts/TTF",
    "/usr/share/fonts/truetype/dejavu", "/usr/share/fonts/dejavu", "/usr/share/fonts/truetype/msttcorefonts", "/usr/local/share/fonts",
#endif
    NULL };

typedef struct { const char *name; uint8_t *p; size_t n; } Loaded;
static Loaded cache[32];
static int ncache;

static const uint8_t *load(const char *name, size_t *len) {
    for (int i = 0; i < ncache; i++) if (cache[i].name == name) { *len = cache[i].n; return cache[i].p; }
    if (ncache == 32) return NULL;
    Loaded *c = &cache[ncache++];
    c->name = name;
    for (int i = 0; dirs[i] && !c->p; i++) {
        char path[2048];
        if (!dirs[i][0]) continue;
        snprintf(path, sizeof path, "%s/%s", dirs[i], name);
        FILE *f = fopen(path, "rb");
        if (!f) continue;
        fseek(f, 0, SEEK_END);
        long n = ftell(f);
        rewind(f);
        if (n > 0 && (c->p = malloc((size_t)n))) c->n = fread(c->p, 1, (size_t)n, f);
        fclose(f);
    }
    *len = c->n;
    return c->p;
}
static const uint8_t *provide(void *ctx, const char *name, int flags, size_t *len) {
    (void)ctx; (void)name;
    const Set *s = flags & PDF_FONT_SYMBOL ? symbol : flags & PDF_FONT_DINGBATS ? dingbats :
                   flags & PDF_FONT_FIXED ? fixed : flags & PDF_FONT_SERIF ? serif : sans;
    int k = s == symbol || s == dingbats ? 0 : (flags & PDF_FONT_BOLD ? 1 : 0) + (flags & PDF_FONT_ITALIC ? 2 : 0);
    for (; (*s)[0]; s++) { const uint8_t *p = load((*s)[k], len); if (p) return p; }
    return NULL;
}
void sysfonts_init(const char *base) {
    if (base) snprintf(own, sizeof own, "%s/fonts", base);
    pdf_set_font_provider(provide, NULL);
}
