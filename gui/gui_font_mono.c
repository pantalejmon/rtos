/*
 * gui_font_mono.c — czcionka 6×12 z konsoli LCD (docs/03a) jako czcionka LVGL (docs/08, rozdz. 11).
 *
 * Czcionka w LVGL to struktura lv_font_t z dwiema funkcjami:
 *   get_glyph_dsc     — „jaki duży jest znak c i gdzie go postawić”,
 *   get_glyph_bitmap  — „daj jego piksele” (tu: 8 bitów przezroczystości na piksel, A8).
 * Skąd biorą się piksele, LVGL nie obchodzi — może być plik TTF (gui_port.c),
 * tablica z konwertera albo, jak tu, nasza tablica bajtów: bit = piksel.
 *
 * Wszystkie znaki mają tę samą szerokość, więc kolumny w tekście (np. tabela
 * z komendy `top`) zostają równo, jak w terminalu. Znaki spoza ASCII (polskie
 * litery, ikony LV_SYMBOL_*) LVGL bierze z czcionki zapasowej.
 */
#include "gui.h"

#include "font6x12.h"

#define BASELINE 2                      /* tyle pikseli glifu jest pod linią bazową (ogonki g, p, y) */

static bool glyph_dsc(const lv_font_t *font, lv_font_glyph_dsc_t *d, uint32_t letter, uint32_t next)
{
    (void)font;
    (void)next;
    if (letter < FONT6X12_FIRST || letter > FONT6X12_LAST)
        return false;                   /* nie mamy — LVGL spróbuje czcionki zapasowej */
    d->adv_w = FONT6X12_WIDTH;          /* o tyle przesunąć się do następnego znaku */
    d->box_w = FONT6X12_WIDTH;
    d->box_h = FONT6X12_HEIGHT;
    d->ofs_x = 0;
    d->ofs_y = -BASELINE;               /* dół glifu 2 px pod linią bazową */
    d->stride = 0;
    d->format = LV_FONT_GLYPH_FORMAT_A1; /* bitmapa (rozpakujemy ją do A8) */
    d->is_placeholder = 0;
    d->gid.index = letter;
    return true;
}

static const void *glyph_bitmap(lv_font_glyph_dsc_t *g, lv_draw_buf_t *buf)
{
    if (g->req_raw_bitmap || buf == NULL)
        return NULL;                    /* surowy format chcą tylko akceleratory, których nie mamy */

    const uint8_t *rows = font6x12_glyphs[g->gid.index - FONT6X12_FIRST];
    uint32_t stride = lv_draw_buf_width_to_stride(FONT6X12_WIDTH, LV_COLOR_FORMAT_A8);
    uint8_t *out = buf->data;
    for (unsigned y = 0; y < FONT6X12_HEIGHT; y++)
    {
        for (unsigned x = 0; x < FONT6X12_WIDTH; x++)
            out[x] = (rows[y] & (0x80u >> x)) ? 0xFFu : 0x00u;   /* bit 7 = lewy piksel */
        out += stride;
    }
    lv_draw_buf_flush_cache(buf, NULL);
    return buf;
}

static lv_font_t mono = {
    .get_glyph_dsc    = glyph_dsc,
    .get_glyph_bitmap = glyph_bitmap,
    .line_height      = FONT6X12_HEIGHT,
    .base_line        = BASELINE,
    .underline_position  = -1,
    .underline_thickness = 1,
};

const lv_font_t *gui_font_mono(void)
{
    if (mono.fallback == NULL)
        mono.fallback = gui_font(12);   /* ą, ę, ł… i ikony */
    return &mono;
}
