/* A small PDF renderer. No dependencies beyond the C library.
 *
 * Not thread-safe per document: use one document from one thread at a time. */
#ifndef PDF_H
#define PDF_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct Doc pdf_doc;

typedef enum { PDF_OK, PDF_NOT_PDF, PDF_DAMAGED, PDF_ENCRYPTED } pdf_status;

/* Opens a document from memory. The data is copied. NULL on failure. */
pdf_doc *pdf_open(const void *data, size_t len, pdf_status *status);
void pdf_close(pdf_doc *doc);

/* The bytes the document was opened from. */
const void *pdf_data(const pdf_doc *doc, size_t *len);

int  pdf_page_count(const pdf_doc *doc);
/* Size in points (1/72 inch), after page rotation. */
void pdf_page_size(pdf_doc *doc, int page, double *w, double *h);

/* Renders to a w*h RGBA buffer (opaque, 4 bytes per pixel). scale is pixels
 * per point; (x, y) is the page pixel that lands in the top left corner. */
void pdf_render(pdf_doc *doc, int page, double scale, int x, int y,
                uint8_t *rgba, int w, int h);

/* Page text in content order, with spaces and line breaks filled in.
 * Coordinates are in points from the top left. Release with pdf_free. */
typedef struct { uint32_t code; float x0, y0, x1, y1; } pdf_char;
int  pdf_text(pdf_doc *doc, int page, pdf_char **chars);
void pdf_free(void *p);

/* Supplies fonts that are not embedded in the document. Return TrueType,
 * OpenType or Type 1 data that outlives all documents, or NULL. */
enum { PDF_FONT_FIXED = 1, PDF_FONT_SERIF = 2, PDF_FONT_ITALIC = 4,
       PDF_FONT_BOLD = 8, PDF_FONT_SYMBOL = 16, PDF_FONT_DINGBATS = 32 };
typedef const uint8_t *(*pdf_font_fn)(void *ctx, const char *name, int flags, size_t *len);
void pdf_set_font_provider(pdf_font_fn fn, void *ctx);

#ifdef __cplusplus
}
#endif
#endif
