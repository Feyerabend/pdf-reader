/* Printing on Linux. The PDF goes to the print system as it is; CUPS does the
 * drawing, turning and shrinking. */
#include <SDL3/SDL.h>
#include <signal.h>
#include "print_lp.h"

int lp_printers(char names[LP_MAX][LP_NAME], int *chosen) {
    static const char *const list[] = { "lpstat", "-e", NULL }, *const def[] = { "lpstat", "-d", NULL };
    int n = 0, code = 0;
    *chosen = 0;
    SDL_Process *p = SDL_CreateProcess(list, true);
    if (!p) return -1;
    char *out = SDL_ReadProcess(p, NULL, &code), *save = NULL;
    SDL_DestroyProcess(p);
    for (char *l = out ? SDL_strtok_r(out, "\r\n", &save) : NULL; l && n < LP_MAX; l = SDL_strtok_r(NULL, "\r\n", &save))
        if (*l && !SDL_strchr(l, ' ')) SDL_strlcpy(names[n++], l, LP_NAME);
    SDL_free(out);
    if (n < 2 || !(p = SDL_CreateProcess(def, true))) return n;
    out = SDL_ReadProcess(p, NULL, &code);         /* "system default destination: name", in any language */
    SDL_DestroyProcess(p);
    if (out) {
        size_t e = SDL_strlen(out);
        while (e && SDL_isspace((unsigned char)out[e - 1])) out[--e] = 0;
        char *name = SDL_strrchr(out, ' ');
        for (int i = 0; name && i < n; i++) if (!SDL_strcmp(names[i], name + 1)) *chosen = i;
    }
    SDL_free(out);
    return n;
}

static int number(const char **s) {
    int v = 0;
    if (!SDL_isdigit((unsigned char)**s)) return 0;
    while (SDL_isdigit((unsigned char)**s)) { if (v < 100000000) v = v * 10 + (**s - '0'); (*s)++; }
    return v;
}
int lp_pages_ok(const char *s, int npages) {
    if (!*s) return 1;
    for (;; s++) {
        int a = number(&s), b = a;
        if (*s == '-') { s++; b = number(&s); }
        if (a < 1 || b < a || b > npages) return 0;
        if (!*s) return 1;
        if (*s != ',') return 0;
    }
}

int lp_print(const void *pdf, size_t len, const char *title, const char *printer,
             const char *pages, int copies, char *why, size_t whylen) {
    char num[16];
    const char *arg[16]; int n = 0;
    SDL_snprintf(num, sizeof num, "%d", copies);
    arg[n++] = "lp"; arg[n++] = "-d"; arg[n++] = printer; arg[n++] = "-t"; arg[n++] = title;
    arg[n++] = "-n"; arg[n++] = num; arg[n++] = "-o"; arg[n++] = "print-scaling=auto-fit";    /* shrink only what is too large */
    if (*pages) { arg[n++] = "-P"; arg[n++] = pages; }
    arg[n] = NULL;

    SDL_PropertiesID props = SDL_CreateProperties();
    SDL_SetPointerProperty(props, SDL_PROP_PROCESS_CREATE_ARGS_POINTER, (void *)arg);
    SDL_SetNumberProperty(props, SDL_PROP_PROCESS_CREATE_STDIN_NUMBER, SDL_PROCESS_STDIO_APP);
    SDL_SetNumberProperty(props, SDL_PROP_PROCESS_CREATE_STDOUT_NUMBER, SDL_PROCESS_STDIO_APP);
    SDL_SetBooleanProperty(props, SDL_PROP_PROCESS_CREATE_STDERR_TO_STDOUT_BOOLEAN, true);
    SDL_Process *p = SDL_CreateProcessWithProperties(props);
    SDL_DestroyProperties(props);
    if (!p) { SDL_strlcpy(why, "the command lp is missing (install CUPS)", whylen); return 0; }

    /* lp may stop reading early, which must not end the reader as well. */
    void (*old)(int) = signal(SIGPIPE, SIG_IGN);
    SDL_IOStream *in = SDL_GetProcessInput(p), *out = SDL_GetProcessOutput(p);
    const char *from = pdf;
    char said[512]; size_t done = 0, ns = 0;
    int code = -1, ended = 0;
    Uint64 moved = SDL_GetTicks();
    while (!ended && SDL_GetTicks() - moved < 30000) {
        size_t k = 0;
        if (in) {
            k = SDL_WriteIO(in, from + done, SDL_min(len - done, 65536));
            done += k;
            if (done == len || (!k && SDL_GetIOStatus(in) != SDL_IO_STATUS_NOT_READY)) { SDL_CloseIO(in); in = NULL; }
        }
        ended = SDL_WaitProcess(p, false, &code);
        char buf[256]; size_t r;                   /* after the end too, for the last words */
        while (out && (r = SDL_ReadIO(out, buf, sizeof buf)) > 0) {
            size_t fit = SDL_min(r, sizeof said - 1 - ns);
            SDL_memcpy(said + ns, buf, fit); ns += fit; k += r;
        }
        if (k) moved = SDL_GetTicks(); else if (!ended) SDL_Delay(5);
    }
    if (!ended) SDL_KillProcess(p, true);
    signal(SIGPIPE, old);
    SDL_DestroyProcess(p);
    if (ended && !code && done == len) return 1;
    said[ns] = 0;
    char *nl = SDL_strpbrk(said, "\r\n");
    if (nl) *nl = 0;
    SDL_strlcpy(why, !ended ? "the print system does not answer" : *said ? said : "lp failed", whylen);
    return 0;
}
