/*
 * ui.h — interfejs graficzny JJ OS na ekranie dotykowym (docs/08).
 */
#ifndef UI_H
#define UI_H

#include <stddef.h>

#include "bsp.h"

typedef struct {
    const bsp_display_t *disp;      /* z lcd_console_display(); NULL = brak ekranu (QEMU) */
    void                *heap;      /* sterta LVGL w SDRAM (LV_MEM_SIZE bajtów, lv_conf.h) */
    size_t               heap_size;
} ui_config_t;

/* Przełącz zakładkę (0 = Start … 5 = Ustawienia). Wolno z innego zadania
 * (np. komenda konsoli `tab`): zadanie gui wykona to w swojej pętli. */
void ui_show_tab(unsigned n);

/* Nagraj „oscyloskopem” najbliższe okno (jak przycisk Nagraj). Wolno z innego zadania. */
void ui_scope_record(void);

/* Płynność w ostatniej sekundzie: klatki/s i ile procesora zjadło rysowanie (‰). */
void ui_perf(uint32_t *fps, uint32_t *render_permille);

/* Funkcja zadania gui. arg: const ui_config_t *. Bez ekranu zadanie od razu się kończy. */
void ui_task(void *arg);

#endif /* UI_H */
