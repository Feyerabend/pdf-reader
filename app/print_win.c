/* Printing on Windows. Pages are drawn by the core and handed over as images. */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <commdlg.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include "print_win.h"

static int print_page(HDC dc, pdf_doc *doc, int page) {
    /* Measured in printer dots. The drawing area starts at the first dot the
     * printer can reach (offx, offy), not at the corner of the paper. */
    double dx = GetDeviceCaps(dc, LOGPIXELSX) / 72.0, dy = GetDeviceCaps(dc, LOGPIXELSY) / 72.0;
    double offx = GetDeviceCaps(dc, PHYSICALOFFSETX), offy = GetDeviceCaps(dc, PHYSICALOFFSETY);
    double pw = GetDeviceCaps(dc, PHYSICALWIDTH) / dx, ph = GetDeviceCaps(dc, PHYSICALHEIGHT) / dy;
    double reachw = GetDeviceCaps(dc, HORZRES), reachh = GetDeviceCaps(dc, VERTRES), w, h;
    pdf_page_size(doc, page, &w, &h);

    /* Turn the page if that suits the paper. Actual size when it fits, or else
     * as large as the printer can reach. */
    int turn = (w > h) != (pw > ph) && w != h;
    double tw = turn ? h : w, th = turn ? w : h, k = 1;
    double midx = pw * dx / 2 - offx, midy = ph * dy / 2 - offy;
    if (tw > pw + 2 || th > ph + 2) {
        k = fmin(reachw / dx / tw, reachh / dy / th);
        midx = reachw / 2; midy = reachh / 2;
    }

    double s = k * fmin(300, dx * 72) / 72, most = 100e6;
    if (w * h * s * s > most) s = sqrt(most / (w * h));
    int iw = (int)ceil(w * s), ih = (int)ceil(h * s), bw = turn ? ih : iw, bh = turn ? iw : ih;
    size_t row = ((size_t)bw * 3 + 3) & ~(size_t)3;
    uint8_t *px = malloc((size_t)iw * (size_t)ih * 4), *bits = calloc((size_t)bh, row);
    int ok = 0;
    if (px && bits) {
        pdf_render(doc, page, s, 0, 0, px, iw, ih);
        for (int y = 0; y < bh; y++) {             /* bottom row first, blue first; turned a quarter to the left */
            uint8_t *o = bits + (size_t)(bh - 1 - y) * row;
            for (int x = 0; x < bw; x++, o += 3) {
                const uint8_t *i = turn ? px + ((size_t)x * (size_t)iw + (size_t)(iw - 1 - y)) * 4 : px + ((size_t)y * (size_t)iw + (size_t)x) * 4;
                o[0] = i[2]; o[1] = i[1]; o[2] = i[0];
            }
        }
        BITMAPINFO b;
        memset(&b, 0, sizeof b);
        b.bmiHeader.biSize = sizeof b.bmiHeader;
        b.bmiHeader.biWidth = bw; b.bmiHeader.biHeight = bh;
        b.bmiHeader.biPlanes = 1; b.bmiHeader.biBitCount = 24; b.bmiHeader.biCompression = BI_RGB;
        int outw = (int)lround(bw * k / s * dx), outh = (int)lround(bh * k / s * dy);
        SetStretchBltMode(dc, COLORONCOLOR);
        ok = StretchDIBits(dc, (int)lround(midx - outw / 2.0), (int)lround(midy - outh / 2.0), outw, outh,
                           0, 0, bw, bh, bits, &b, DIB_RGB_COLORS, SRCCOPY) > 0;
    }
    free(px); free(bits);
    return ok;
}

int win_print(pdf_doc *doc, const char *title, void *window) {
    int n = pdf_page_count(doc);
    if (n < 1) return 0;
    PRINTDLGW d;
    memset(&d, 0, sizeof d);
    d.lStructSize = sizeof d;
    d.hwndOwner = (HWND)window;
    d.Flags = PD_RETURNDC | PD_ALLPAGES | PD_NOSELECTION | PD_USEDEVMODECOPIESANDCOLLATE;
    d.nMinPage = d.nFromPage = 1;
    d.nMaxPage = d.nToPage = (WORD)(n < 65535 ? n : 65535);
    d.nCopies = 1;
    if (!PrintDlgW(&d)) return CommDlgExtendedError() ? -1 : 0;
    if (d.hDevMode) GlobalFree(d.hDevMode);
    if (d.hDevNames) GlobalFree(d.hDevNames);
    if (!d.hDC) return -1;

    int from = 1, to = n, ok;
    if (d.Flags & PD_PAGENUMS) {
        from = d.nFromPage < d.nToPage ? d.nFromPage : d.nToPage;
        to = d.nFromPage < d.nToPage ? d.nToPage : d.nFromPage;
        if (from < 1) from = 1;
        if (to > n) to = n;
    }
    WCHAR name[256];
    if (!MultiByteToWideChar(CP_UTF8, 0, title, -1, name, 256)) lstrcpyW(name, L"PDF");
    DOCINFOW job;
    memset(&job, 0, sizeof job);
    job.cbSize = sizeof job;
    job.lpszDocName = name;
    SetLastError(0);
    if (StartDocW(d.hDC, &job) <= 0) {             /* also when a file name is asked for and refused */
        int refused = GetLastError() == ERROR_CANCELLED;
        DeleteDC(d.hDC);
        return refused ? 0 : -1;
    }
    ok = 1;
    for (int p = from; ok && p <= to; p++) ok = StartPage(d.hDC) > 0 && print_page(d.hDC, doc, p - 1) && EndPage(d.hDC) > 0;
    if (ok) ok = EndDoc(d.hDC) > 0; else AbortDoc(d.hDC);
    DeleteDC(d.hDC);
    return ok ? 1 : -1;
}
