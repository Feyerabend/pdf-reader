#ifndef PRINT_MAC_H
#define PRINT_MAC_H
#include "../core/pdf.h"

/* Shows the system's print dialog and prints; returns when it is closed.
 * With save_to set there is no dialog, and the result becomes a PDF file. */
int mac_print(pdf_doc *doc, const char *title, const char *save_to);

#endif
