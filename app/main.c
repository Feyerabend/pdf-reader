/* The reader itself: a window (or a canvas in a web page) around the core.
 * Everything here is measured in pixels unless it says points. */
#define SDL_MAIN_USE_CALLBACKS 1
#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../core/pdf.h"
#include "fonts.h"
#ifdef __EMSCRIPTEN__
#include <emscripten.h>
#endif
#ifdef SDL_PLATFORM_MACOS
#include "print_mac.h"
#endif
#ifdef SDL_PLATFORM_WINDOWS
#include "print_win.h"
#endif
#ifdef PRINT_LP                  /* set by the build where the commands lp and lpstat are used */
#include "print_lp.h"
#endif
#if defined(SDL_PLATFORM_MACOS) || defined(SDL_PLATFORM_WINDOWS) || defined(__EMSCRIPTEN__) || defined(PRINT_LP)
#define CAN_PRINT 1
#else
#define CAN_PRINT 0
#endif

enum { TILE = 1024, MAX_TILES = 512, MAX_LABELS = 64, BAR = 40, GAP = 12, QMAX = 128 };
#define TILE_BYTES ((size_t)200 << 20)
#define FRAME_MS 12              /* time spent drawing pages before showing a frame */
#define SETTLE_MS 120            /* wait this long after a zoom step before redrawing */

typedef struct { SDL_Texture *tex; int page, tx, ty, w, h; double scale; Uint64 used; } Tile;
typedef struct { SDL_Texture *tex; char text[256]; int fg, bg; float size, w, h; } Label;
typedef struct { pdf_char *c; int n, ready; } Text;
typedef struct { int page, i; } Pos;
enum { FIT_NONE, FIT_WIDTH, FIT_PAGE };
enum { DRAG_NONE, DRAG_TEXT, DRAG_PAN, DRAG_BAR };
enum { A_NONE, A_OPEN, A_PREV, A_NEXT, A_OUT, A_IN, A_FIT, A_PRINT, A_FIND };

static struct {
    SDL_Window *win; SDL_Renderer *ren;
    int w, h; float s;                             /* window size and interface scale */
    pdf_doc *doc; int npages; double *pw, *ph, *py, maxw;  /* page sizes in points, py = sum of heights above */
    double scale, shown, prev;                     /* pixels per point: wanted, last drawn, drawn before that */
    double sx, sy;
    int fit; Uint64 zoomed, tick;
    Tile tile[MAX_TILES]; int ntiles; size_t bytes;
    Label label[MAX_LABELS]; int nlabels;
    Text *text;
    Pos sel0, sel1; int has_sel;
    int drag; float mx, my; double grab;
    char query[QMAX]; Uint32 q[QMAX]; int nq, typing;
    int finding, find_page, find_left, find_dir, not_found;
    SDL_FingerID finger[2]; int nfingers; float fx[2], fy[2];
    char message[256], title[256]; int good;       /* good: the message is no error, and goes away by itself */
    int dirty, busy;
    int print, print_page;                         /* asked for; pages made ready so far (web) */
    Uint32 ev_open;
#ifdef PRINT_LP
    struct { int open, n, printer, copies; char name[LP_MAX][LP_NAME], pages[64]; } ask;   /* the row with print choices */
#endif
} A;

/* ---- text ------------------------------------------------------------- */

static Uint32 fold(Uint32 c) {
    if ((c >= 'A' && c <= 'Z') || (c >= 0xC0 && c <= 0xDE && c != 0xD7) || (c >= 0x391 && c <= 0x3A9) || (c >= 0x410 && c <= 0x42F)) return c + 32;
    if (c >= 0x100 && c < 0x138 && !(c & 1)) return c + 1;
    if (c == '\n' || c == 0xA0) return ' ';
    if (c == 0x2019) return '\'';
    return c;
}
static Text *page_text(int p) {
    Text *t = &A.text[p];
    if (!t->ready) { t->n = pdf_text(A.doc, p, &t->c); t->ready = 1; }
    return t;
}
/* The index after a match that starts at i, or -1. */
static int match_at(const Text *t, int i) {
    static const char *const lig[] = { "ff", "fi", "fl", "ffi", "ffl" };
    int k = 0;
    for (; k < A.nq && i < t->n; i++) {
        Uint32 c = t->c[i].code;
        if (c >= 0xFB00 && c <= 0xFB04) {
            for (const char *l = lig[c - 0xFB00]; *l && k < A.nq; l++, k++) if (A.q[k] != (Uint32)*l) return -1;
        } else if (fold(c) == A.q[k]) k++;
        else if (c == '\n' && k && i && t->c[i - 1].code == '-') continue;
        else return -1;
    }
    return k == A.nq ? i : -1;
}
static int pos_cmp(Pos a, Pos b) { return a.page != b.page ? a.page - b.page : a.i - b.i; }
static void selection(Pos *a, Pos *b) {            /* b is the first character after it */
    int o = pos_cmp(A.sel0, A.sel1) <= 0;
    *a = o ? A.sel0 : A.sel1; *b = o ? A.sel1 : A.sel0;
}
static void copy_selection(void) {
    if (!A.has_sel) return;
    Pos a, b; selection(&a, &b);
    size_t cap = 1, n = 0;
    for (int p = a.page; p <= b.page; p++) cap += (size_t)page_text(p)->n * 4 + 1;
    char *out = SDL_malloc(cap);
    if (!out) return;
    for (int p = a.page; p <= b.page; p++) {
        Text *t = page_text(p);
        int i = p == a.page ? a.i : 0, e = p == b.page ? b.i : t->n;
        for (; i < e && i < t->n; i++) n = (size_t)(SDL_UCS4ToUTF8(t->c[i].code, out + n) - out);
        if (p < b.page) out[n++] = '\n';
    }
    out[n] = 0;
    if (n) SDL_SetClipboardText(out);
    SDL_free(out);
}

/* ---- layout ----------------------------------------------------------- */

static double top_of(int p) { return A.py[p] * A.scale + (p + 1) * GAP * A.s; }
static double doc_h(void) { return A.npages ? top_of(A.npages) : 0; }
static double doc_w(void) { return A.maxw * A.scale + 2 * GAP * A.s; }
static double bar_h(void) { return floor(BAR * A.s); }
static double view_h(void) { return A.h - bar_h(); }
static int page_at(double y) {                     /* y in document pixels */
    int lo = 0, hi = A.npages - 1;
    while (lo < hi) { int m = (lo + hi + 1) / 2; if (top_of(m) <= y) lo = m; else hi = m - 1; }
    return lo;
}
static double page_x(int p) { return floor((fmax(A.w, doc_w()) - A.pw[p] * A.scale) / 2 - A.sx); }
static double page_y(int p) { return floor(top_of(p) - A.sy + bar_h()); }
static int current_page(void) { return A.npages ? page_at(A.sy + view_h() / 3) : 0; }
static void clamp_scroll(void) {
    A.sx = fmax(0, fmin(A.sx, doc_w() - A.w));
    A.sy = fmax(0, fmin(A.sy, doc_h() - view_h()));
    A.dirty = 1;
}
static double unit(void) { return A.s * 96 / 72; }  /* pixels per point at 100 % */
static void set_scale(double k, double mx, double my) {   /* keeps the point under (mx, my) in place */
    k = fmax(0.1 * unit(), fmin(k, 32 * unit()));
    if (!A.npages || k == A.scale) return;
    double y = A.sy + my - bar_h();
    int p = page_at(y);
    double px = (mx - page_x(p)) / A.scale, py = (y - top_of(p)) / A.scale;
    A.scale = k;
    A.sx = 0; A.sx = page_x(p) + px * k - mx;
    A.sy = top_of(p) + py * k - (my - bar_h());
    A.zoomed = SDL_GetTicks();
    clamp_scroll();
}
static void do_fit(void) {
    if (!A.npages || !A.fit) return;
    double k = (A.w - 2 * GAP * A.s) / A.maxw;
    if (A.fit == FIT_PAGE) k = fmin(k, (view_h() - 2 * GAP * A.s) / A.ph[current_page()]);
    int p = current_page();
    set_scale(k, A.w / 2.0, bar_h());
    if (A.fit == FIT_PAGE) A.sy = top_of(p) - GAP * A.s;
    clamp_scroll();
}
static void zoom_by(double f, double x, double y) { A.fit = FIT_NONE; set_scale(A.scale * f, x, y); }
static void go_page(int p) {
    if (!A.npages) return;
    p = p < 0 ? 0 : p >= A.npages ? A.npages - 1 : p;
    A.sy = top_of(p) - GAP * A.s;
    clamp_scroll();
}
static void show_pos(Pos a) {
    Text *t = page_text(a.page);
    if (a.i >= t->n) return;
    double y = top_of(a.page) + t->c[a.i].y0 * A.scale, x = page_x(a.page) + t->c[a.i].x0 * A.scale;
    if (y < A.sy + 20 * A.s || y > A.sy + view_h() - 40 * A.s) A.sy = y - view_h() / 3;
    if (x < 0 || x > A.w - 40 * A.s) A.sx += x - A.w / 3.0;
    clamp_scroll();
}
/* The text position nearest a point in the window. */
static Pos pos_at(double x, double y, int *near) {
    int p = page_at(A.sy + y - bar_h());
    Text *t = page_text(p);
    double px = (x - page_x(p)) / A.scale, py = (y - page_y(p)) / A.scale, best = 1e30;
    Pos r = { p, 0 };
    for (int i = 0; i < t->n; i++) {
        pdf_char *c = &t->c[i];
        if (c->code == '\n') continue;
        double dx = px < c->x0 ? c->x0 - px : px > c->x1 ? px - c->x1 : 0, dy = py < c->y0 ? c->y0 - py : py > c->y1 ? py - c->y1 : 0;
        double d = dx + dy * 8;
        if (d < best) { best = d; r.i = i + (px > (c->x0 + c->x1) / 2); }
    }
    if (near) *near = best * A.scale < 6 * A.s;
    return r;
}

/* ---- opening ---------------------------------------------------------- */

static void drop_tile(int i) {
    A.bytes -= (size_t)A.tile[i].w * (size_t)A.tile[i].h * 4;
    SDL_DestroyTexture(A.tile[i].tex);
    A.tile[i] = A.tile[--A.ntiles];
}
static void close_doc(void) {
    while (A.ntiles) drop_tile(0);
    for (int i = 0; A.text && i < A.npages; i++) pdf_free(A.text[i].c);
    free(A.text); free(A.pw); free(A.ph); free(A.py);
    pdf_close(A.doc);
    A.doc = NULL; A.text = NULL; A.pw = A.ph = A.py = NULL;
    A.npages = A.has_sel = A.finding = A.not_found = A.drag = 0; A.sx = A.sy = A.shown = A.prev = 0;
}
static void print_stop(void);
static void open_data(const void *data, size_t len, const char *name) {
    pdf_status st = PDF_NOT_PDF;
    pdf_doc *d = pdf_open(data, len, &st);
    const char *base = name;
    for (const char *c = name; *c; c++) if (*c == '/' || *c == '\\') base = c + 1;
    A.dirty = 1; A.good = 0;
    if (!d) {
        const char *why = st == PDF_ENCRYPTED ? "is encrypted, which is not supported yet" : st == PDF_NOT_PDF ? "is not a PDF file" : "is too damaged to open";
        SDL_snprintf(A.message, sizeof A.message, "%.150s %s", base, why);
        return;
    }
    print_stop();
    close_doc();
    A.message[0] = 0;
    int n = pdf_page_count(d);
    A.doc = d;
    A.pw = calloc((size_t)n + 1, sizeof(double)); A.ph = calloc((size_t)n + 1, sizeof(double)); A.py = calloc((size_t)n + 1, sizeof(double));
    A.text = calloc((size_t)n + 1, sizeof *A.text);
    if (!A.pw || !A.ph || !A.py || !A.text) { close_doc(); return; }
    A.npages = n; A.maxw = 1;
    for (int i = 0; i < n; i++) {
        pdf_page_size(d, i, &A.pw[i], &A.ph[i]);
        A.py[i + 1] = A.py[i] + A.ph[i];
        A.maxw = fmax(A.maxw, A.pw[i]);
    }
    A.scale = unit(); A.fit = FIT_WIDTH;
    if (A.maxw * A.scale + 2 * GAP * A.s < A.w) { A.fit = FIT_NONE; clamp_scroll(); }
    do_fit();
    A.zoomed = 0;
    SDL_snprintf(A.title, sizeof A.title, "%s", base);
    SDL_SetWindowTitle(A.win, A.title);
}
static void open_path(const char *path) {
    size_t n = 0;
    void *p = SDL_LoadFile(path, &n);
    if (!p) { SDL_snprintf(A.message, sizeof A.message, "Cannot read %.200s", path); A.dirty = 1; A.good = 0; return; }
    open_data(p, n, path);
    SDL_free(p);
}
#ifdef __EMSCRIPTEN__
EMSCRIPTEN_KEEPALIVE void web_open(const void *p, int n, const char *name) {
    open_data(p, (size_t)n, name);
    SDL_Event e; SDL_zero(e);                      /* the loop sleeps until an event comes, so wake it to draw */
    e.type = A.ev_open;
    SDL_PushEvent(&e);
}
/* SDL keeps its own clipboard in a browser. The page calls this while the key is
 * being pressed, as browsers allow copying only then. */
EM_JS(void, copy_out, (const char *s), { Module.copyText(UTF8ToString(s)); });
EMSCRIPTEN_KEEPALIVE void web_copy(void) {
    if (!A.has_sel) return;
    copy_selection();
    char *t = SDL_GetClipboardText();
    if (t) copy_out(t);
    SDL_free(t);
}
EM_JS(void, page_ready, (void), { Module.ready(); });
static void ask_open(void) {}                      /* the page does it, see web_opens */
#else
static void SDLCALL picked(void *u, const char *const *files, int filter) {
    (void)u; (void)filter;
    if (!files || !files[0]) return;
    SDL_Event e; SDL_zero(e);                      /* may be another thread, so hand it over */
    e.type = A.ev_open; e.user.data1 = SDL_strdup(files[0]);
    SDL_PushEvent(&e);
}
static void ask_open(void) {
    static const SDL_DialogFileFilter f[] = { { "PDF", "pdf" }, { "All files", "*" } };
    SDL_ShowOpenFileDialog(picked, NULL, A.win, f, 2, NULL, false);
}
#endif

/* ---- printing --------------------------------------------------------- */

#ifdef __EMSCRIPTEN__
/* The page collects one picture per sheet, then opens the browser's dialog. */
EM_JS(void, print_begin, (void), { Module.printBegin(); });
EM_JS(int, print_waiting, (void), { return Module.printWaiting(); });
EM_JS(void, print_add, (const void *px, int w, int h, double pw, double ph), { Module.printAdd(px, w, h, pw, ph); });
EM_JS(void, print_end, (void), { Module.printEnd(); });
EM_JS(void, print_cancel, (void), { Module.printCancel(); });
static void print_stop(void) {
    if (A.print) print_cancel();
    A.print = 0; A.dirty = 1;
}
static void print_step(void) {
    if (!A.print_page) print_begin();
    if (print_waiting()) return;
    A.dirty = 1;
    if (A.print_page == A.npages) { A.print = 0; print_end(); return; }
    int p = A.print_page++;
    double s = 300 / 72.0, most = 16e6;            /* phones allow no larger pictures */
    if (A.pw[p] * A.ph[p] * s * s > most) s = sqrt(most / (A.pw[p] * A.ph[p]));
    int w = SDL_max(1, (int)(A.pw[p] * s)), h = SDL_max(1, (int)(A.ph[p] * s));
    uint8_t *px = malloc((size_t)w * (size_t)h * 4);
    if (!px) { print_stop(); SDL_strlcpy(A.message, "Not enough memory to print", sizeof A.message); return; }
    pdf_render(A.doc, p, s, 0, 0, px, w, h);
    print_add(px, w, h, A.pw[p], A.ph[p]);
    free(px);
}
#elif defined(PRINT_LP)
static void ask_print(void);
static void print_stop(void) {
    if (A.ask.open) SDL_StopTextInput(A.win);
    A.print = A.ask.open = 0; A.dirty = 1;
}
static void print_step(void) { A.print = 0; ask_print(); }
#else
static void print_stop(void) { A.print = 0; }
static void print_step(void) {
    if (SDL_GetMouseState(NULL, NULL)) return;     /* the dialog would swallow the release */
    A.print = 0; A.dirty = 1;
#ifdef SDL_PLATFORM_MACOS
    mac_print(A.doc, A.title, NULL);
#elif defined(SDL_PLATFORM_WINDOWS)
    void *win = SDL_GetPointerProperty(SDL_GetWindowProperties(A.win), SDL_PROP_WINDOW_WIN32_HWND_POINTER, NULL);
    if (win_print(A.doc, A.title, win) < 0) { SDL_strlcpy(A.message, "Printing failed", sizeof A.message); A.good = 0; }
#endif
}
#endif
static void set_typing(int on);
static void print_start(void) {
    if (!CAN_PRINT || !A.npages || A.print) return;
    set_typing(0);
    A.print = 1; A.print_page = 0;
}

/* ---- interface text --------------------------------------------------- */

/* The core draws the interface text too: each label is a one-line PDF. */
static Label *label(const char *s, float size, int fg, int bg) {
    for (int i = 0; i < A.nlabels; i++) {
        Label *l = &A.label[i];
        if (l->fg == fg && l->bg == bg && l->size == size && !strcmp(l->text, s)) return l;
    }
    if (A.nlabels == MAX_LABELS) { for (int i = 0; i < MAX_LABELS; i++) SDL_DestroyTexture(A.label[i].tex); A.nlabels = 0; }
    Label *l = &A.label[A.nlabels];
    memset(l, 0, sizeof *l);
    SDL_snprintf(l->text, sizeof l->text, "%s", s); l->fg = fg; l->bg = bg; l->size = size;
    char body[1200], pdf[2000]; int n = 0;
    n = SDL_snprintf(body, sizeof body, "%.3f %.3f %.3f rg 0 0 2000 20 re f %.3f %.3f %.3f rg BT /F 12 Tf 0 5 Td (",
        (bg >> 16) / 255.0, (bg >> 8 & 255) / 255.0, (bg & 255) / 255.0, (fg >> 16) / 255.0, (fg >> 8 & 255) / 255.0, (fg & 255) / 255.0);
    for (const char *p = l->text; *p;) { Uint32 c = SDL_StepUTF8(&p, NULL); n += SDL_snprintf(body + n, sizeof body - (size_t)n, "\\%03o", c < 256 ? (unsigned)c : '?'); }
    n += SDL_snprintf(body + n, sizeof body - (size_t)n, ") Tj ET");
    int len = SDL_snprintf(pdf, sizeof pdf, "%%PDF-1.4\n1 0 obj <</Type/Catalog/Pages 2 0 R>> endobj\n2 0 obj <</Type/Pages/Count 1/Kids[3 0 R]>> endobj\n"
        "3 0 obj <</Type/Page/Parent 2 0 R/MediaBox[0 0 2000 18]/Contents 4 0 R/Resources<</Font<</F <</Type/Font/Subtype/Type1/BaseFont/Helvetica/Encoding/WinAnsiEncoding>> >> >> >> endobj\n"
        "4 0 obj <</Length %d>> stream\n%s\nendstream endobj\ntrailer <</Root 1 0 R>>\n", n, body);
    pdf_doc *d = pdf_open(pdf, (size_t)len, NULL);
    if (!d) return NULL;
    pdf_char *c; int nc = pdf_text(d, 0, &c);
    double k = size * A.s / 12;
    int w = nc ? (int)ceil(c[nc - 1].x1 * k) + 1 : 1, h = (int)(18 * k);    /* whole rows only */
    pdf_free(c);
    uint8_t *px = malloc((size_t)w * (size_t)h * 4);
    if (px) {
        pdf_render(d, 0, k, 0, 0, px, w, h);
        l->tex = SDL_CreateTexture(A.ren, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_STATIC, w, h);
        if (l->tex) { SDL_UpdateTexture(l->tex, NULL, px, w * 4); l->w = (float)w; l->h = (float)h; A.nlabels++; }
        free(px);
    }
    pdf_close(d);
    return l->tex ? l : NULL;
}
static void color(int c, int a) { SDL_SetRenderDrawColor(A.ren, (Uint8)(c >> 16), (Uint8)(c >> 8), (Uint8)c, (Uint8)a); }
static void rect(double x, double y, double w, double h) { SDL_FRect r = { (float)x, (float)y, (float)w, (float)h }; SDL_RenderFillRect(A.ren, &r); }
/* align: 0 left, 1 centred, 2 right-cut (shows the end of long text) */
static void text_in(const char *s, SDL_FRect r, int align, int fg, int bg) {
    Label *l = *s ? label(s, 13, fg, bg) : NULL;
    if (!l) return;
    float w = SDL_min(l->w, r.w);
    SDL_FRect src = { align == 2 ? l->w - w : 0, 0, w, l->h };
    SDL_FRect dst = { floorf(align == 1 ? r.x + (r.w - w) / 2 : r.x), floorf(r.y + (r.h - l->h) / 2), w, l->h };
    SDL_RenderTexture(A.ren, l->tex, &src, &dst);
}

/* ---- toolbar ---------------------------------------------------------- */

typedef struct { int act; float x, w; const char *text; } Button;
static const Button buttons[] = {
    { A_OPEN, 6, 56, "Open" }, { A_PREV, 72, 28, "<" }, { A_NONE, 100, 88, NULL }, { A_NEXT, 188, 28, ">" },
    { A_OUT, 226, 28, "-" }, { A_NONE, 254, 56, NULL }, { A_IN, 310, 28, "+" }, { A_FIT, 342, 40, "Fit" },
    { A_PRINT, 386, CAN_PRINT ? 48 : 0, "Print" }, { A_FIND, CAN_PRINT ? 438 : 392, 0, NULL } };
enum { NBUTTONS = sizeof buttons / sizeof *buttons };

static SDL_FRect button_rect(int i) {
    const Button *b = &buttons[i];
    float x = b->x * A.s, w = b->w * A.s;
    if (A.w < 520 * A.s) {          /* narrow: no zoom buttons, and typing takes the whole bar */
        if (i >= 4 && i <= 6) w = 0;
        if (i > 6) x -= (b->act == A_FIT ? 124 : 128) * A.s;
        if (A.typing) { if (b->act == A_FIND) x = 6 * A.s; else w = 0; }
    }
    if (b->act == A_FIND) w = SDL_clamp((float)A.w - x - 6 * A.s, 0, A.w < 520 * A.s ? (float)A.w : 240 * A.s);
    return (SDL_FRect){ x, 6 * A.s, w, (BAR - 12) * A.s };
}
static int button_at(float x, float y) {
    for (int i = 0; i < NBUTTONS; i++) {
        SDL_FRect r = button_rect(i);
        if (buttons[i].act && x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h) return buttons[i].act;
    }
    return A_NONE;
}
#ifdef __EMSCRIPTEN__
/* Browsers show the file dialog only when asked during the click itself, and SDL
 * hands clicks over later. So the page asks here whether a click means Open. */
EMSCRIPTEN_KEEPALIVE int web_opens(float x, float y) {
    return y < bar_h() ? button_at(x, y) == A_OPEN : !A.npages;
}
#endif
static void draw_bar(void) {
    enum { BG = 0x2b2d31, HOT = 0x43464d, FIELD = 0x1c1d20, FG = 0xe8e8ea, DIM = 0x8f9299, RED = 0xff8a80 };
    int hot = A.drag ? A_NONE : button_at(A.mx, A.my);
    color(BG, 255); rect(0, 0, A.w, bar_h());
    for (int i = 0; i < NBUTTONS; i++) {
        const Button *b = &buttons[i];
        SDL_FRect r = button_rect(i);
        if (r.w <= 0) continue;
        char t[QMAX + 32];
        if (b->act == A_FIND) {
            color(FIELD, 255); SDL_RenderFillRect(A.ren, &r);
            if (A.typing) { color(0x6ea8fe, 255); SDL_RenderRect(A.ren, &r); }
            r.x += 8 * A.s; r.w -= 16 * A.s;
            if (r.w <= 0) continue;
            text_in(A.query[0] ? A.query : A.typing ? "" : "Find", r, 2, A.not_found ? RED : A.query[0] ? FG : DIM, FIELD);
            if (A.typing) {
                Label *l = A.query[0] ? label(A.query, 13, A.not_found ? RED : FG, FIELD) : NULL;
                color(FG, 255); rect(r.x + (l ? SDL_min(l->w, r.w) : 0) + A.s, r.y + 6 * A.s, SDL_max(1, floorf(A.s)), r.h - 12 * A.s);
            }
            continue;
        }
        int bg = b->act && b->act == hot ? HOT : BG;
        if (bg == HOT) { color(HOT, 255); SDL_RenderFillRect(A.ren, &r); }
        if (b->text) text_in(b->text, r, 1, A.npages || b->act == A_OPEN ? FG : DIM, bg);
        else if (A.npages) {
            if (i == 2) SDL_snprintf(t, sizeof t, "%d / %d", current_page() + 1, A.npages);
            else SDL_snprintf(t, sizeof t, "%.0f%%", A.scale / unit() * 100);
            text_in(t, r, 1, FG, BG);
        }
    }
}
/* The scroll bar's thumb. */
static int thumb(SDL_FRect *r) {
    double v = view_h(), d = doc_h();
    if (!A.npages || d <= v || v < 40) return 0;
    double h = fmax(32 * A.s, v * v / d);
    *r = (SDL_FRect){ (float)A.w - 10 * A.s, (float)(bar_h() + (v - h) * A.sy / (d - v)), 8 * A.s, (float)h };
    return 1;
}

/* ---- print choices ---------------------------------------------------- */

#ifdef PRINT_LP
/* A row under the toolbar, or two when the window is narrow. */
enum { P_NONE, P_PREV, P_NEXT, P_PAGES, P_LESS, P_MORE, P_GO, P_CANCEL };
static const Button choices[] = {
    { P_PREV, 6, 24, "<" }, { P_NONE, 32, 150, NULL }, { P_NEXT, 184, 24, ">" }, { P_NONE, 214, 42, "Pages" }, { P_PAGES, 260, 90, NULL },
    { P_NONE, 360, 50, "Copies" }, { P_LESS, 412, 24, "-" }, { P_NONE, 436, 28, NULL }, { P_MORE, 464, 24, "+" }, { P_GO, 500, 56, "Print" }, { P_CANCEL, 560, 58, "Cancel" } };
enum { NCHOICES = sizeof choices / sizeof *choices, SECOND_ROW = 5 };

static SDL_FRect choice_rect(int i) {
    int low = A.w < 624 * A.s && i >= SECOND_ROW;
    return (SDL_FRect){ (choices[i].x - (low ? 354 : 0)) * A.s, (float)bar_h() + (low ? 40 : 6) * A.s, choices[i].w * A.s, 28 * A.s };
}
static double choices_h(void) { return (A.w < 624 * A.s ? 74 : 40) * A.s; }
static int choice_at(float x, float y) {
    for (int i = 0; i < NCHOICES; i++) {
        SDL_FRect r = choice_rect(i);
        if (choices[i].act && x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h) return choices[i].act;
    }
    return P_NONE;
}
static int in_choices(float y) { return A.ask.open && y >= bar_h() && y < bar_h() + choices_h(); }
static void draw_choices(void) {
    enum { BG = 0x34373c, HOT = 0x4d5159, FIELD = 0x1c1d20, FG = 0xe8e8ea, DIM = 0x8f9299, RED = 0xff8a80 };
    int hot = A.drag ? P_NONE : choice_at(A.mx, A.my), ok = lp_pages_ok(A.ask.pages, A.npages);
    color(BG, 255); rect(0, bar_h(), A.w, choices_h());
    for (int i = 0; i < NCHOICES; i++) {
        const Button *b = &choices[i];
        SDL_FRect r = choice_rect(i);
        char t[32]; SDL_snprintf(t, sizeof t, "%d", A.ask.copies);
        if (b->act == P_PAGES) {
            color(FIELD, 255); SDL_RenderFillRect(A.ren, &r);
            color(0x6ea8fe, 255); SDL_RenderRect(A.ren, &r);
            r.x += 8 * A.s; r.w -= 16 * A.s;
            SDL_FRect in = r;
            if (!A.ask.pages[0]) in.x += 5 * A.s;  /* clear of the cursor */
            text_in(A.ask.pages[0] ? A.ask.pages : "All", in, 2, !ok ? RED : A.ask.pages[0] ? FG : DIM, FIELD);
            Label *l = A.ask.pages[0] ? label(A.ask.pages, 13, ok ? FG : RED, FIELD) : NULL;
            color(FG, 255); rect(r.x + (l ? SDL_min(l->w, r.w) : 0) + A.s, r.y + 6 * A.s, SDL_max(1, floorf(A.s)), r.h - 12 * A.s);
            continue;
        }
        int bg = b->act && b->act == hot ? HOT : BG, off = (b->act == P_GO && !ok) || ((b->act == P_PREV || b->act == P_NEXT) && A.ask.n < 2);
        if (bg == HOT) { color(HOT, 255); SDL_RenderFillRect(A.ren, &r); }
        text_in(b->text ? b->text : i == 1 ? A.ask.name[A.ask.printer] : t, r, 1, off ? DIM : FG, bg);
    }
}
static void ask_print(void) {
    int n = lp_printers(A.ask.name, &A.ask.printer);
    A.dirty = 1; A.good = 0; A.message[0] = 0;
    if (n < 1) { SDL_strlcpy(A.message, n ? "Printing needs the commands lp and lpstat (CUPS)" : "No printer was found", sizeof A.message); return; }
    A.ask.n = n; A.ask.copies = 1; A.ask.pages[0] = 0; A.ask.open = 1;
    SDL_StartTextInput(A.win);
}
static void choose(int c) {
    A.dirty = 1;
    switch (c) {
    case P_PREV: A.ask.printer = (A.ask.printer + A.ask.n - 1) % A.ask.n; break;
    case P_NEXT: A.ask.printer = (A.ask.printer + 1) % A.ask.n; break;
    case P_LESS: if (A.ask.copies > 1) A.ask.copies--; break;
    case P_MORE: if (A.ask.copies < 99) A.ask.copies++; break;
    case P_CANCEL: print_stop(); break;
    case P_GO: {
        size_t len; const void *pdf = pdf_data(A.doc, &len);
        char why[160]; const char *to = A.ask.name[A.ask.printer];
        if (!lp_pages_ok(A.ask.pages, A.npages)) break;
        A.good = lp_print(pdf, len, A.title, to, A.ask.pages, A.ask.copies, why, sizeof why);
        if (A.good) SDL_snprintf(A.message, sizeof A.message, "Sent to %s", to);
        else SDL_snprintf(A.message, sizeof A.message, "Not printed: %s", why);
        print_stop();
    } }
}
static void choices_key(SDL_Keycode k) {
    size_t n = strlen(A.ask.pages);
    if (k == SDLK_RETURN || k == SDLK_KP_ENTER) choose(P_GO);
    else if (k == SDLK_ESCAPE) choose(P_CANCEL);
    else if (k == SDLK_UP) choose(P_PREV);
    else if (k == SDLK_DOWN) choose(P_NEXT);
    else if (k == SDLK_BACKSPACE && n) A.ask.pages[n - 1] = 0;
}
static void choices_text(const char *s) {
    for (size_t n = strlen(A.ask.pages); *s && n + 1 < sizeof A.ask.pages; s++)
        if (SDL_isdigit((unsigned char)*s) || *s == '-' || *s == ',') { A.ask.pages[n++] = *s; A.ask.pages[n] = 0; }
    A.dirty = 1;
}
#endif

/* ---- drawing ---------------------------------------------------------- */

static Tile *find_tile(int p, int tx, int ty) {
    for (int i = 0; i < A.ntiles; i++) {
        Tile *t = &A.tile[i];
        if (t->page == p && t->tx == tx && t->ty == ty && t->scale == A.scale) return t;
    }
    return NULL;
}
static void make_tile(int p, int tx, int ty, int w, int h) {
    static uint8_t px[TILE * TILE * 4];
    while (A.ntiles && (A.ntiles == MAX_TILES || A.bytes > TILE_BYTES)) {
        int o = 0;
        for (int i = 1; i < A.ntiles; i++) if (A.tile[i].used < A.tile[o].used) o = i;
        if (A.tile[o].used >= A.tick && A.ntiles < MAX_TILES) break;     /* all are on screen */
        drop_tile(o);
    }
    pdf_render(A.doc, p, A.scale, tx * TILE, ty * TILE, px, w, h);
    SDL_Texture *t = SDL_CreateTexture(A.ren, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_STATIC, w, h);
    if (!t) return;
    SDL_UpdateTexture(t, NULL, px, w * 4);
    SDL_SetTextureBlendMode(t, SDL_BLENDMODE_NONE);
    A.tile[A.ntiles++] = (Tile){ t, p, tx, ty, w, h, A.scale, A.tick };
    A.bytes += (size_t)w * (size_t)h * 4;
}
/* Draws missing tiles within reach of the window until the time is up.
 * Returns 1 when none are left. */
static int make_tiles(double reach, Uint64 end) {
    double y0 = bar_h() - reach, y1 = A.h + reach;
    for (int p = page_at(A.sy - reach); p < A.npages && page_y(p) < y1; p++) {
        double X = page_x(p), Y = page_y(p);
        int w = (int)ceil(A.pw[p] * A.scale), h = (int)ceil(A.ph[p] * A.scale);
        for (int ty = 0; ty * TILE < h; ty++) {
            if (Y + (ty + 1) * TILE <= y0 || Y + ty * TILE >= y1) continue;
            for (int tx = 0; tx * TILE < w; tx++) {
                if (X + (tx + 1) * TILE <= 0 || X + tx * TILE >= A.w) continue;
                Tile *t = find_tile(p, tx, ty);
                if (t) { t->used = A.tick; continue; }
                if (SDL_GetTicks() >= end) return 0;
                make_tile(p, tx, ty, SDL_min(TILE, w - tx * TILE), SDL_min(TILE, h - ty * TILE));
            }
        }
    }
    return 1;
}
static void draw_marks(int p, int from, int to, int c, int a) {
    Text *t = page_text(p);
    double X = page_x(p), Y = page_y(p);
    color(c, a);
    for (int i = from; i < to && i < t->n;) {      /* one box for each run on a line */
        pdf_char b = t->c[i];
        if (b.code == '\n') { i++; continue; }
        int j = i + 1;
        for (; j < to && j < t->n; j++) {
            pdf_char *q = &t->c[j];
            if (q->code == '\n' || q->x0 < b.x0 || q->y0 > b.y1 || q->y1 < b.y0) break;
            b.x1 = fmax(b.x1, q->x1); b.y0 = fmin(b.y0, q->y0); b.y1 = fmax(b.y1, q->y1);
        }
        rect(X + b.x0 * A.scale, Y + b.y0 * A.scale, (b.x1 - b.x0) * A.scale, (b.y1 - b.y0) * A.scale);
        i = j;
    }
}
static void draw_pages(void) {
    SDL_Rect clip = { 0, (int)bar_h(), A.w, A.h - (int)bar_h() };
    SDL_SetRenderClipRect(A.ren, &clip);
    Pos a = { 0 }, b = { 0 };
    if (A.has_sel) selection(&a, &b);
    for (int p = page_at(A.sy); p < A.npages && page_y(p) < A.h; p++) {
        double X = page_x(p), Y = page_y(p), w = ceil(A.pw[p] * A.scale), h = ceil(A.ph[p] * A.scale);
        color(0xffffff, 255); rect(X, Y, w, h);
        for (int pass = 0; pass < 2; pass++) for (int i = 0; i < A.ntiles; i++) {   /* stretched old tiles, then sharp ones */
            Tile *t = &A.tile[i];
            if (t->page != p || t->scale != (pass ? A.scale : A.shown == A.scale ? A.prev : A.shown) || (!pass && t->scale == A.scale)) continue;
            double k = A.scale / t->scale;
            SDL_FRect r = { (float)(X + t->tx * TILE * k), (float)(Y + t->ty * TILE * k), (float)(t->w * k), (float)(t->h * k) };
            if (r.y > A.h || r.y + r.h < 0 || r.x > A.w || r.x + r.w < 0) continue;
            t->used = A.tick;
            SDL_RenderTexture(A.ren, t->tex, NULL, &r);
        }
        if (A.nq) {
            Text *t = page_text(p);
            for (int i = 0; i < t->n; i++) { int e = match_at(t, i); if (e > i) { draw_marks(p, i, e, 0xffc800, 90); i = e - 1; } }
        }
        if (A.has_sel && p >= a.page && p <= b.page) draw_marks(p, p == a.page ? a.i : 0, p == b.page ? b.i : page_text(p)->n, 0x2f7bff, 90);
    }
    SDL_FRect r;
    if (thumb(&r)) { color(0x000000, A.drag == DRAG_BAR ? 170 : 100); SDL_RenderFillRect(A.ren, &r); }
    SDL_SetRenderClipRect(A.ren, NULL);
}
static void draw(void) {
    A.tick++;
    int settled = SDL_GetTicks() - A.zoomed >= SETTLE_MS || !A.zoomed, done = 0;
    if (A.npages && settled) {
        if (A.shown != A.scale) { A.prev = A.shown; A.shown = A.scale; }
        Uint64 end = SDL_GetTicks() + FRAME_MS;
        done = make_tiles(0, end) && make_tiles(view_h() / 2, end);
    }
    A.busy = A.npages && !done;
    color(0x54575d, 255); SDL_RenderClear(A.ren);
    SDL_SetRenderDrawBlendMode(A.ren, SDL_BLENDMODE_BLEND);
    if (A.npages) draw_pages();
    draw_bar();
    SDL_FRect r = { 0, (float)bar_h(), (float)A.w, (float)view_h() };
    if (A.message[0] && A.npages) { int c = A.good ? 0x2f5d9b : 0x7a2e2a; r.h = 30 * A.s; color(c, 255); SDL_RenderFillRect(A.ren, &r); text_in(A.message, r, 1, 0xffffff, c); }
#ifdef PRINT_LP
    else if (A.ask.open) draw_choices();
#endif
#ifdef __EMSCRIPTEN__
    else if (A.print) {
        char t[80]; SDL_snprintf(t, sizeof t, "Preparing page %d of %d. Esc stops.", SDL_min(A.print_page + 1, A.npages), A.npages);
        r.h = 30 * A.s; color(0x2f5d9b, 255); SDL_RenderFillRect(A.ren, &r); text_in(t, r, 1, 0xffffff, 0x2f5d9b);
    }
#endif
    else if (!A.npages) text_in(A.message[0] ? A.message : "Open a PDF, or drop one here", r, 1, 0xe8e8ea, 0x54575d);
    SDL_RenderPresent(A.ren);
}

/* ---- search ----------------------------------------------------------- */

static void find_start(int dir, int again) {
    if (!A.npages || !A.nq) return;
    A.find_dir = dir; A.finding = 1; A.not_found = 0; A.dirty = 1;
    if (!A.has_sel) { A.sel0 = A.sel1 = (Pos){ current_page(), 0 }; again = 0; }
    Pos a, b; selection(&a, &b);
    A.sel0 = a;
    if (again) A.sel0.i += dir; else if (dir < 0) A.sel0.i--;
    A.find_page = A.sel0.page; A.find_left = A.npages + 1;
}
static void find_step(void) {
    Uint64 end = SDL_GetTicks() + FRAME_MS;
    while (A.finding && SDL_GetTicks() < end) {
        Text *t = page_text(A.find_page);
        int first = A.find_left == A.npages + 1;
        int i = first ? A.sel0.i : A.find_dir > 0 ? 0 : t->n - 1;
        for (; i >= 0 && i < t->n; i += A.find_dir) {
            int e = match_at(t, i);
            if (e < 0) continue;
            A.sel0 = (Pos){ A.find_page, i }; A.sel1 = (Pos){ A.find_page, e };
            A.has_sel = 1; A.finding = 0;
            show_pos(A.sel0);
            return;
        }
        A.find_page = (A.find_page + A.find_dir + A.npages) % A.npages;
        if (--A.find_left <= 0) { A.finding = A.has_sel = 0; A.not_found = 1; A.dirty = 1; }
    }
}
static void query_changed(void) {
    const char *p = A.query;
    A.nq = 0; A.not_found = 0; A.dirty = 1;
    while (*p) A.q[A.nq++] = fold(SDL_StepUTF8(&p, NULL));
    if (A.nq) find_start(1, 0); else A.finding = A.has_sel = 0;
}
static void set_typing(int on) {
    if (A.typing == on) return;
    A.typing = on; A.dirty = 1;
    if (on) SDL_StartTextInput(A.win); else SDL_StopTextInput(A.win);
}

/* ---- events ----------------------------------------------------------- */

static void act(int a) {
    double cx = A.w / 2.0, cy = bar_h() + view_h() / 2;
    A.dirty = 1;
    switch (a) {
    case A_OPEN: ask_open(); break;
    case A_PREV: go_page(current_page() - 1); break;
    case A_NEXT: go_page(current_page() + 1); break;
    case A_OUT: zoom_by(1 / 1.2, cx, cy); break;
    case A_IN: zoom_by(1.2, cx, cy); break;
    case A_FIT: A.fit = A.fit == FIT_WIDTH ? FIT_PAGE : FIT_WIDTH; do_fit(); break;
    case A_PRINT: print_start(); break;
    case A_FIND: set_typing(1); break;
    }
}
static void on_key(const SDL_KeyboardEvent *k) {
    int cmd = (k->mod & (SDL_KMOD_CTRL | SDL_KMOD_GUI)) != 0, shift = (k->mod & SDL_KMOD_SHIFT) != 0;
    double line = 48 * A.s, page = view_h() - 48 * A.s;
    A.dirty = 1;
    if (A.good) A.good = A.message[0] = 0;
#ifdef PRINT_LP
    if (A.ask.open && !cmd) { choices_key(k->key); return; }
    if (A.ask.open && k->key != SDLK_P && !(k->key >= SDLK_LCTRL && k->key <= SDLK_RGUI)) print_stop();
#endif
    if (cmd) switch (k->key) {
        case SDLK_O: ask_open(); return;
        case SDLK_P: print_start(); return;
        case SDLK_F: set_typing(1); return;
        case SDLK_G: find_start(shift ? -1 : 1, 1); return;
        case SDLK_C: copy_selection(); return;
        case SDLK_A: if (A.npages) { A.sel0 = (Pos){ 0, 0 }; A.sel1 = (Pos){ A.npages - 1, page_text(A.npages - 1)->n }; A.has_sel = 1; } return;
        case SDLK_V: if (A.typing) { char *t = SDL_GetClipboardText(); if (t) { SDL_utf8strlcpy(A.query + strlen(A.query), t, QMAX - strlen(A.query)); SDL_free(t); query_changed(); } } return;
        case SDLK_EQUALS: case SDLK_PLUS: case SDLK_KP_PLUS: act(A_IN); return;
        case SDLK_MINUS: case SDLK_KP_MINUS: act(A_OUT); return;
        case SDLK_0: A.fit = FIT_NONE; set_scale(unit(), A.w / 2.0, bar_h()); return;
        case SDLK_UP: case SDLK_HOME: go_page(0); return;
        case SDLK_DOWN: case SDLK_END: A.sy = 1e12; clamp_scroll(); return;
        default: return;
    }
    if (k->key == SDLK_RETURN || k->key == SDLK_KP_ENTER || k->key == SDLK_F3) { find_start(shift ? -1 : 1, 1); return; }
    if (k->key == SDLK_ESCAPE) {
        if (A.print) { print_stop(); return; }
        if (A.typing) { set_typing(0); A.query[0] = 0; query_changed(); }
        A.has_sel = 0; A.message[0] = 0;
        return;
    }
    if (A.typing) {
        size_t n = strlen(A.query);
        if (k->key == SDLK_BACKSPACE && n) {
            do n--; while (n && ((unsigned char)A.query[n] & 0xC0) == 0x80);
            A.query[n] = 0; query_changed();
        }
        if (k->key != SDLK_UP && k->key != SDLK_DOWN && k->key != SDLK_PAGEUP && k->key != SDLK_PAGEDOWN) return;
    }
    switch (k->key) {
    case SDLK_UP: A.sy -= line; break;
    case SDLK_DOWN: A.sy += line; break;
    case SDLK_LEFT: if (doc_w() > A.w) A.sx -= line; else { go_page(current_page() - 1); return; } break;
    case SDLK_RIGHT: if (doc_w() > A.w) A.sx += line; else { go_page(current_page() + 1); return; } break;
    case SDLK_PAGEUP: A.sy -= page; break;
    case SDLK_PAGEDOWN: A.sy += page; break;
    case SDLK_SPACE: A.sy += shift ? -page : page; break;
    case SDLK_HOME: A.sy = 0; break;
    case SDLK_END: A.sy = 1e12; break;
    default: return;
    }
    clamp_scroll();
}
static void on_down(const SDL_MouseButtonEvent *b) {
    SDL_FRect t;
    A.mx = b->x; A.my = b->y; A.dirty = 1;
    if (A.good) A.good = A.message[0] = 0;
#ifdef PRINT_LP
    if (in_choices(b->y)) { choose(choice_at(b->x, b->y)); return; }
    print_stop();
#endif
    if (b->y < bar_h()) { int a = button_at(b->x, b->y); if (a != A_FIND) set_typing(0); act(a); return; }
    set_typing(0);
    if (!A.npages) { if (b->button == SDL_BUTTON_LEFT) ask_open(); return; }
    if (b->button == SDL_BUTTON_MIDDLE) { A.drag = DRAG_PAN; return; }
    if (b->button != SDL_BUTTON_LEFT) return;
    if (thumb(&t) && b->x >= t.x - 4 * A.s) {
        A.drag = DRAG_BAR;
        A.grab = b->y >= t.y && b->y < t.y + t.h ? b->y - t.y : t.h / 2;
        return;
    }
    if (b->clicks == 2) {                          /* a word */
        int near; Pos p = pos_at(b->x, b->y, &near); Text *x = page_text(p.page);
        int i = p.i, e = p.i;
#define WORD(C) ((C) > 0x7f || SDL_isalnum((int)(C)))
        while (i > 0 && WORD(x->c[i - 1].code)) i--;
        while (e < x->n && WORD(x->c[e].code)) e++;
        if (near && e > i) { A.sel0 = (Pos){ p.page, i }; A.sel1 = (Pos){ p.page, e }; A.has_sel = 1; }
        return;
    }
    A.has_sel = 0; A.drag = DRAG_TEXT;
    A.sel0 = A.sel1 = pos_at(b->x, b->y, NULL);
}
static void on_move(float x, float y) {
    float ox = A.mx, oy = A.my;
    int hot = button_at(ox, oy);
    A.mx = x; A.my = y;
    if (hot != button_at(x, y)) A.dirty = 1;
#ifdef PRINT_LP
    if (in_choices(oy) || in_choices(y)) A.dirty = 1;
#endif
    if (A.drag == DRAG_PAN) { A.sx -= x - ox; A.sy -= y - oy; clamp_scroll(); }
    else if (A.drag == DRAG_BAR) {
        SDL_FRect t;
        if (thumb(&t)) { A.sy = (y - A.grab - bar_h()) / (view_h() - t.h) * (doc_h() - view_h()); clamp_scroll(); }
    } else if (A.drag == DRAG_TEXT) {
        if (y < bar_h() + 8 * A.s) { A.sy -= 24 * A.s; clamp_scroll(); }
        if (y > A.h - 8 * A.s) { A.sy += 24 * A.s; clamp_scroll(); }
        A.sel1 = pos_at(x, fmax(y, bar_h()), NULL);
        A.has_sel = pos_cmp(A.sel0, A.sel1) != 0; A.dirty = 1;
    }
}
/* Touch: one finger scrolls, two zoom. */
static void on_finger(const SDL_TouchFingerEvent *f) {
    float x = f->x * (float)A.w, y = f->y * (float)A.h;
    int i = A.nfingers > 0 && A.finger[0] == f->fingerID ? 0 : A.nfingers > 1 && A.finger[1] == f->fingerID ? 1 : -1;
    if (f->type == SDL_EVENT_FINGER_DOWN) {
        if (i < 0 && A.nfingers < 2) { i = A.nfingers++; A.finger[i] = f->fingerID; A.fx[i] = x; A.fy[i] = y; }
        if (A.good) { A.good = A.message[0] = 0; A.dirty = 1; }
#ifdef PRINT_LP
        if (A.ask.open && A.nfingers == 1) {
            if (in_choices(y)) { choose(choice_at(x, y)); return; }
            print_stop();
        }
#endif
        if (y < bar_h() && A.nfingers == 1) { int a = button_at(x, y); if (a != A_FIND) set_typing(0); act(a); }
        else if (!A.npages) ask_open();
        return;
    }
    if (i < 0) return;
    if (f->type != SDL_EVENT_FINGER_MOTION) {
        if (i == 0) { A.finger[0] = A.finger[1]; A.fx[0] = A.fx[1]; A.fy[0] = A.fy[1]; }
        A.nfingers--;
        return;
    }
    double cx = (A.fx[0] + A.fx[1]) / 2, cy = (A.fy[0] + A.fy[1]) / 2, d = hypot(A.fx[0] - A.fx[1], A.fy[0] - A.fy[1]);
    float ox = A.fx[i], oy = A.fy[i];
    A.fx[i] = x; A.fy[i] = y;
    if (A.nfingers == 1) { if (oy >= bar_h()) { A.sx -= x - ox; A.sy -= y - oy; clamp_scroll(); } return; }
    double nx = (A.fx[0] + A.fx[1]) / 2, ny = (A.fy[0] + A.fy[1]) / 2, nd = hypot(A.fx[0] - A.fx[1], A.fy[0] - A.fy[1]);
    if (d > 1 && nd > 1) zoom_by(nd / d, cx, cy);
    A.sx -= nx - cx; A.sy -= ny - cy; clamp_scroll();
}
static void resized(void) {
    float s = SDL_GetWindowDisplayScale(A.win);
    SDL_GetRenderOutputSize(A.ren, &A.w, &A.h);
    if (!(s > 0)) s = 1;
    if (s != A.s && A.s > 0) A.scale *= s / A.s;
    A.s = s;
    do_fit();
    if (A.npages) clamp_scroll();
    A.dirty = 1;
}

SDL_AppResult SDL_AppInit(void **state, int argc, char **argv) {
    (void)state;
    SDL_SetAppMetadata("PDF Reader", "0.1", "pdf-reader");
    SDL_SetHint(SDL_HINT_TOUCH_MOUSE_EVENTS, "0");
    if (!SDL_Init(SDL_INIT_VIDEO)) { SDL_Log("SDL: %s", SDL_GetError()); return SDL_APP_FAILURE; }
    int w = 1000, h = 800;
    SDL_WindowFlags how = SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY;
#ifdef __EMSCRIPTEN__
    how |= SDL_WINDOW_FILL_DOCUMENT;                /* new in SDL 3.4; Debian 13 has 3.2 */
#else
    SDL_Rect r;                                    /* leave room for the title bar on small screens */
    if (SDL_GetDisplayUsableBounds(SDL_GetPrimaryDisplay(), &r)) { w = SDL_clamp(r.w - 20, 320, w); h = SDL_clamp(r.h - 50, 240, h); }
#endif
    if (!SDL_CreateWindowAndRenderer("PDF Reader", w, h, how, &A.win, &A.ren)) {
        SDL_Log("SDL: %s", SDL_GetError()); return SDL_APP_FAILURE;
    }
    SDL_SetRenderVSync(A.ren, 1);
    A.ev_open = SDL_RegisterEvents(1);
    const char *base = SDL_GetBasePath();
    sysfonts_init(base ? base : ".");
    resized();
    if (argc > 1) open_path(argv[1]);
#ifdef __EMSCRIPTEN__
    page_ready();
#endif
    return SDL_APP_CONTINUE;
}
SDL_AppResult SDL_AppEvent(void *state, SDL_Event *e) {
    (void)state;
    SDL_ConvertEventToRenderCoordinates(A.ren, e);
    switch (e->type) {
    case SDL_EVENT_QUIT: return SDL_APP_SUCCESS;
    case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED: case SDL_EVENT_WINDOW_DISPLAY_SCALE_CHANGED: resized(); break;
    case SDL_EVENT_WINDOW_EXPOSED: A.dirty = 1; break;
    case SDL_EVENT_DROP_FILE: if (e->drop.data) open_path(e->drop.data); break;
    case SDL_EVENT_KEY_DOWN: on_key(&e->key); break;
    case SDL_EVENT_TEXT_INPUT:
#ifdef PRINT_LP
        if (A.ask.open) { choices_text(e->text.text); break; }
#endif
        if (A.typing && !(SDL_GetModState() & (SDL_KMOD_CTRL | SDL_KMOD_GUI)) && strlen(A.query) + strlen(e->text.text) < QMAX) { SDL_strlcat(A.query, e->text.text, QMAX); query_changed(); }
        break;
    case SDL_EVENT_MOUSE_BUTTON_DOWN: on_down(&e->button); break;
    case SDL_EVENT_MOUSE_BUTTON_UP: A.drag = DRAG_NONE; A.dirty = 1; break;
    case SDL_EVENT_MOUSE_MOTION: on_move(e->motion.x, e->motion.y); break;
    case SDL_EVENT_MOUSE_WHEEL:
        if (!A.npages) break;
        if (SDL_GetModState() & (SDL_KMOD_CTRL | SDL_KMOD_GUI)) zoom_by(pow(1.15, e->wheel.y), A.mx, A.my);
        else { A.sx += e->wheel.x * 48 * A.s; A.sy -= e->wheel.y * 48 * A.s; clamp_scroll(); }
        break;
#if SDL_VERSION_ATLEAST(3, 4, 0)
    case SDL_EVENT_PINCH_UPDATE: if (A.npages && e->pinch.scale > 0) zoom_by(e->pinch.scale, A.mx, A.my); break;
#endif
    case SDL_EVENT_FINGER_DOWN: case SDL_EVENT_FINGER_UP: case SDL_EVENT_FINGER_MOTION: case SDL_EVENT_FINGER_CANCELED: on_finger(&e->tfinger); break;
    default:
        if (e->type == A.ev_open && e->user.data1) { open_path(e->user.data1); SDL_free(e->user.data1); }
    }
    return SDL_APP_CONTINUE;
}
SDL_AppResult SDL_AppIterate(void *state) {
    (void)state;
    if (A.finding) find_step();
    if (A.print) print_step();
    if (A.dirty || A.busy) { A.dirty = 0; draw(); }
    static int waiting = -1;                       /* sleep until something happens */
    int w = !A.dirty && !A.busy && !A.finding && !(A.print && A.print_page);
    if (w != waiting) SDL_SetHint(SDL_HINT_MAIN_CALLBACK_RATE, (waiting = w) ? "waitevent" : "60");
    return SDL_APP_CONTINUE;
}
void SDL_AppQuit(void *state, SDL_AppResult r) {
    (void)state; (void)r;
    close_doc();
}
