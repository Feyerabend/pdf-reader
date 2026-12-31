/* Drives the reader without a window: shell_test file.pdf outprefix word
 * Writes a picture after each step. Run with SDL_VIDEO_DRIVER=dummy. */
#define SDL_main_h_                      /* no SDL main: this file has its own */
#include "../app/main.c"

static const char *prefix;
static int shots, bad;
static void pump(void) {
    SDL_Event e;
    for (int i = 0; i < 400; i++) {
        while (SDL_PollEvent(&e)) SDL_AppEvent(NULL, &e);
        SDL_AppIterate(NULL);
        if (A.zoomed && SDL_GetTicks() - A.zoomed < SETTLE_MS) { SDL_Delay(5); continue; }
        if (!A.dirty && !A.busy && !A.finding) return;
    }
    printf("FAIL: never became idle\n"); bad = 1;
}
static void shot(const char *what) {
    char path[1024];
    pump(); draw();
    SDL_Surface *s = SDL_RenderReadPixels(A.ren, NULL);
    SDL_snprintf(path, sizeof path, "%s-%d.bmp", prefix, ++shots);
    if (!s || !SDL_SaveBMP(s, path)) bad = 1;
    SDL_DestroySurface(s);
    printf("%d %s: page %d scale %.3f scroll %.0f,%.0f tiles %d (%zu MB) selected %d\n", shots, what, current_page() + 1, A.scale, A.sx, A.sy, A.ntiles, A.bytes >> 20, A.has_sel);
}
static void key(SDL_Keycode k, SDL_Keymod m) { SDL_Event e; SDL_zero(e); e.type = SDL_EVENT_KEY_DOWN; e.key.key = k; e.key.mod = m; SDL_AppEvent(NULL, &e); }
static void mouse(int type, float x, float y) {
    SDL_Event e; SDL_zero(e); e.type = (Uint32)type;
    if (type == SDL_EVENT_MOUSE_MOTION) { e.motion.x = x; e.motion.y = y; }
    else { e.button.x = x; e.button.y = y; e.button.button = SDL_BUTTON_LEFT; e.button.clicks = 1; }
    SDL_AppEvent(NULL, &e);
}
static void check(int ok, const char *what) { printf("%s: %s\n", ok ? "ok" : "FAIL", what); if (!ok) bad = 1; }

#ifdef PRINT_LP
static void text(const char *s) { SDL_Event e; SDL_zero(e); e.type = SDL_EVENT_TEXT_INPUT; e.text.text = s; SDL_AppEvent(NULL, &e); }
static void press(int c) {
    for (int i = 0; i < NCHOICES; i++) if (choices[i].act == c) {
        SDL_FRect r = choice_rect(i);
        mouse(SDL_EVENT_MOUSE_BUTTON_DOWN, r.x + r.w / 2, r.y + r.h / 2); mouse(SDL_EVENT_MOUSE_BUTTON_UP, r.x, r.y);
    }
}
/* Prints to the stand-ins in tests/fake_cups. */
static void test_lp(void) {
    char to[1024], path[1100]; size_t n, len; const void *pdf = pdf_data(A.doc, &len);
    SDL_snprintf(to, sizeof to, "%s-lp", prefix);
    SDL_setenv_unsafe("PATH", FAKE_CUPS ":/usr/bin:/bin", 1); SDL_setenv_unsafe("FAKE_LP", to, 1);
    SDL_SetEnvironmentVariable(SDL_GetEnvironment(), "PATH", FAKE_CUPS ":/usr/bin:/bin", true);
    SDL_SetEnvironmentVariable(SDL_GetEnvironment(), "FAKE_LP", to, true);
    check(lp_pages_ok("", 9) && lp_pages_ok("1-3,9", 9) && !lp_pages_ok("0", 9) && !lp_pages_ok("3-1", 9) && !lp_pages_ok("10", 9)
        && !lp_pages_ok("1,", 9) && !lp_pages_ok("-2", 9) && !lp_pages_ok("99999999999999999999", 9), "page lists are checked");
    key(SDLK_P, SDL_KMOD_CTRL); pump();
    check(A.ask.open && A.ask.n == 2 && !strcmp(A.ask.name[A.ask.printer], "Home_Laser"), "print row opens with the default printer");
    shot("small print row");
    SDL_SetWindowSize(A.win, 1000, 800); pump(); shot("print row");
    text("9x9999"); key(SDLK_RETURN, 0); check(A.ask.open && !strcmp(A.ask.pages, "99999"), "pages that do not exist are refused");
    shot("wrong pages");
    for (int i = 0; i < 5; i++) key(SDLK_BACKSPACE, 0);
    text("1-1"); press(P_MORE); press(P_MORE); press(P_LESS); press(P_GO); pump();
    check(!A.ask.open && A.good && !strcmp(A.message, "Sent to Home_Laser"), "sent"); shot("sent");
    SDL_snprintf(path, sizeof path, "%s.pdf", to);
    void *got = SDL_LoadFile(path, &n); check(got && n == len && !memcmp(got, pdf, len), "the whole file arrived"); SDL_free(got);
    SDL_snprintf(path, sizeof path, "%s.args", to);
    char want[400], *args = SDL_LoadFile(path, &n);
    SDL_snprintf(want, sizeof want, "-d\nHome_Laser\n-t\n%s\n-n\n2\n-o\nprint-scaling=auto-fit\n-P\n1-1\n", A.title);
    check(args && !strcmp(args, want), "with the right choices"); SDL_free(args);
    key(SDLK_P, SDL_KMOD_CTRL); pump(); check(!A.message[0], "the note goes away"); press(P_NEXT); press(P_GO); pump();
    check(!A.good && strstr(A.message, "on fire") != NULL, "a refusal is shown"); shot("refused");
    key(SDLK_ESCAPE, 0); key(SDLK_P, SDL_KMOD_CTRL); pump(); key(SDLK_ESCAPE, 0); check(!A.ask.open && !A.message[0], "escape closes the row");
    SDL_SetEnvironmentVariable(SDL_GetEnvironment(), "PATH", "/nowhere", true); SDL_setenv_unsafe("PATH", "/nowhere", 1);
    key(SDLK_P, SDL_KMOD_CTRL); pump(); check(!A.ask.open && A.message[0], "a missing print system is reported"); shot("no print system");
}
#endif

int main(int argc, char **argv) {
    if (argc < 4) return 2;
    prefix = argv[2];
    if (SDL_AppInit(NULL, 1, argv) != SDL_APP_CONTINUE) return 1;
    shot("empty");
    open_path(argv[0]); check(A.message[0] && !A.npages, "a program is not a PDF");
    open_path(argv[1]); check(A.npages > 0, "document opened");
    shot("opened");
    double y = A.sy; key(SDLK_PAGEDOWN, 0); check(A.sy > y || doc_h() <= view_h(), "page down scrolls");
    shot("page down");
    key(SDLK_F, SDL_KMOD_CTRL); check(A.typing, "find has focus");
    SDL_Event e; SDL_zero(e); e.type = SDL_EVENT_TEXT_INPUT; e.text.text = argv[3]; SDL_AppEvent(NULL, &e);
    pump(); check(A.has_sel, "word found");
    shot("search");
    Pos first = A.sel0; key(SDLK_RETURN, 0); pump(); key(SDLK_RETURN, SDL_KMOD_SHIFT); pump();
    check(A.has_sel && !pos_cmp(first, A.sel0), "next then previous comes back");
    copy_selection(); char *c = SDL_GetClipboardText(); check(c && !SDL_strcasecmp(c, argv[3]), "copied text is the word"); SDL_free(c);
    key(SDLK_ESCAPE, 0); check(!A.has_sel && !A.nq, "escape clears");
    int near; Pos under = pos_at(400, 300, &near);
    zoom_by(3, 400, 300); check(!pos_cmp(under, pos_at(400, 300, &near)), "zoom keeps the point under the pointer");
    shot("zoomed in");
    for (int i = 0; i < 40; i++) { key(SDLK_MINUS, SDL_KMOD_CTRL); pump(); }
    shot("zoomed out");
    act(A_FIT); shot("fit width"); act(A_FIT); shot("fit page");
    mouse(SDL_EVENT_MOUSE_BUTTON_DOWN, A.w * 0.3f, A.h * 0.3f); mouse(SDL_EVENT_MOUSE_MOTION, A.w * 0.6f, A.h * 0.5f); mouse(SDL_EVENT_MOUSE_BUTTON_UP, A.w * 0.6f, A.h * 0.5f);
    shot("dragged selection");
    SDL_SetWindowSize(A.win, 420, 600); shot("small window"); set_typing(1); shot("small find"); set_typing(0);
    key(SDLK_END, 0); shot("end"); check(fabs(A.sy - (doc_h() - view_h())) < 2 * A.s, "end reaches the bottom");
#ifdef PRINT_LP
    test_lp();
#elif defined(SDL_PLATFORM_MACOS)
    char path[1024]; SDL_snprintf(path, sizeof path, "%s-print.pdf", prefix); remove(path);
    int n = A.npages; double w = A.pw[0], h = A.ph[0];
    check(mac_print(A.doc, A.title, path), "printed to a file");
    open_path(path); check(!A.message[0] && A.npages == n, "one sheet for each page");
    check((A.pw[0] > A.ph[0]) == (w > h), "paper turned like the first page");
    shot("printed");
#endif
    SDL_AppQuit(NULL, SDL_APP_SUCCESS);
    return bad;
}
