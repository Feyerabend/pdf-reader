#ifndef PRINT_WIN_H
#define PRINT_WIN_H
#include "../core/pdf.h"

/* Shows the system's print dialog over the window (an HWND) and prints.
 * Returns 1 when done, 0 when the user cancels, -1 on failure. */
int win_print(pdf_doc *doc, const char *title, void *window);

#endif
