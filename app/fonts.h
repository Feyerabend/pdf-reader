#ifndef FONTS_H
#define FONTS_H
/* Installs a font provider that looks in the usual system folders, and first
 * in a folder named "fonts" next to the program (base may be NULL). */
void sysfonts_init(const char *base);
#endif
