/*
 * font6x12.h — font bitmapowy 6×12, tylko ASCII 0x20..0x7E.
 *
 * Pochodna fontu Terminus Font (Dimitar Toshkov Zhekov), licencja SIL OFL 1.1 —
 * patrz LICENSE w tym katalogu. Wygenerowane przez tools/psf2c.py.
 *
 * Glif znaku c: font6x12_glyphs[c - FONT6X12_FIRST][wiersz], bajt na wiersz,
 * bit 7 = lewy piksel, używane są bity 7..2 (6 pikseli).
 */
#ifndef FONT6X12_H
#define FONT6X12_H

#include <stdint.h>

#define FONT6X12_WIDTH   6
#define FONT6X12_HEIGHT  12
#define FONT6X12_FIRST   0x20
#define FONT6X12_LAST    0x7E

extern const uint8_t font6x12_glyphs[FONT6X12_LAST - FONT6X12_FIRST + 1][FONT6X12_HEIGHT];

#endif /* FONT6X12_H */
