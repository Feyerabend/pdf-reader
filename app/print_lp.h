#ifndef PRINT_LP_H
#define PRINT_LP_H
#include <stddef.h>

/* Printing through the commands lpstat and lp (CUPS), as found on Linux. */
enum { LP_MAX = 32, LP_NAME = 128 };

/* Fills in the names of the printers and which one is the default.
 * Returns how many there are, or -1 when lpstat cannot be run. */
int lp_printers(char names[LP_MAX][LP_NAME], int *chosen);

/* Checks a list such as "1-3,5" against the number of pages. Empty means all. */
int lp_pages_ok(const char *pages, int npages);

/* Sends a PDF file to a printer. On failure the reason is put in why. */
int lp_print(const void *pdf, size_t len, const char *title, const char *printer,
             const char *pages, int copies, char *why, size_t whylen);

#endif
