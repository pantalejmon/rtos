/*
 * gui.h — LVGL na JJ OS (docs/08).
 *
 * Port łączy bibliotekę z naszym systemem w trzech miejscach:
 *   czas     — lv_tick ← os_ticks(),
 *   ekran    — LVGL rysuje fragment do bufora w SRAM1, DMA2D kopiuje go do
 *              bufora ramki w SDRAM (drivers/display.c),
 *   dotyk    — LVGL pyta funkcję aplikacji, gdzie jest palec.
 *
 * Z LVGL korzysta wyłącznie jedno zadanie (to, które woła gui_init i potem
 * lv_timer_handler) — LVGL nie jest bezpieczny dla wielu wątków.
 */
#ifndef GUI_H
#define GUI_H

#include <stdbool.h>
#include <stdint.h>

#include "bsp.h"
#include "lvgl.h"

/* Gdzie jest palec: true = dotyk, *x / *y w pikselach ekranu. */
typedef bool (*gui_touch_fn)(int32_t *x, int32_t *y);

/* lv_init + ekran + dotyk. disp: bufor ramki z bsp_display_init().
 * heap: pamięć na stertę LVGL, co najmniej LV_MEM_SIZE bajtów (lv_conf.h). */
void gui_init(const bsp_display_t *disp, gui_touch_fn touch, void *heap, size_t heap_size);

/* Montserrat z polskimi znakami w rozmiarze `px` (kilka rozmiarów, tworzone
 * przy pierwszym użyciu). Ikony LV_SYMBOL_* — z wbudowanej czcionki zapasowej. */
const lv_font_t *gui_font(int32_t px);

/* Czcionka o stałej szerokości 6 × 12 px (ASCII, z konsoli LCD) — terminal
 * w Dzienniku: kolumny tabel zostają równo. Reszta znaków z gui_font(12). */
const lv_font_t *gui_font_mono(void);

/* Statystyki portu: ile razy i jak długo kopiowaliśmy na ekran. */
typedef struct {
    uint32_t flushes;           /* fragmentów skopiowanych przez DMA2D */
    uint32_t pixels;            /* pikseli razem */
    uint32_t frames;            /* zakończonych klatek (ostatni fragment) */
} gui_stats_t;

void gui_stats(gui_stats_t *st);

#endif /* GUI_H */
