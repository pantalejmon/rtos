/*
 * ui_internal.h — wspólne rzeczy ekranów GUI (pliki app/ui/ui_*.c, docs/08).
 *
 * Każda zakładka to para funkcji:
 *   ui_X_create(tab)   — buduje kontrolki (raz, i ponownie po zmianie motywu),
 *   ui_X_update(snap)  — co sekundę wpisuje nowe liczby z migawki.
 * Wszystko woła wyłącznie zadanie gui — LVGL nie jest wielowątkowy.
 */
#ifndef UI_INTERNAL_H
#define UI_INTERNAL_H

#include <stdbool.h>
#include <stdint.h>

#include "app.h"
#include "gui.h"
#include "lvgl.h"

/* Kolory stałe (niezależne od motywu): zadania z demo i stany. */
#define UI_C_RUN     lv_palette_main(LV_PALETTE_GREEN)
#define UI_C_READY   lv_palette_main(LV_PALETTE_AMBER)
#define UI_C_WAIT    lv_palette_main(LV_PALETTE_LIGHT_BLUE)
#define UI_C_SLEEP   lv_palette_main(LV_PALETTE_GREY)
#define UI_C_EXIT    lv_palette_main(LV_PALETTE_RED)
#define UI_C_ACCENT  lv_palette_main(LV_PALETTE_TEAL)

void ui_home_create(lv_obj_t *tab);
void ui_home_update(const app_snapshot_t *s);
void ui_tasks_create(lv_obj_t *tab);
void ui_tasks_update(const app_snapshot_t *s);
void ui_charts_create(lv_obj_t *tab);
void ui_charts_update(const app_snapshot_t *s);
void ui_net_create(lv_obj_t *tab);
void ui_net_update(const app_snapshot_t *s);
void ui_scope_create(lv_obj_t *tab);
void ui_scope_update(const app_snapshot_t *s);
void ui_settings_create(lv_obj_t *tab);
void ui_settings_update(const app_snapshot_t *s);

/* „Oscyloskop”: nagranie przełączeń (zadanie gui śpi w tym czasie). */
void ui_scope_poll(void);

/* ---- Pomocnicze (ui.c) ----------------------------------------------------- */

lv_obj_t *ui_label(lv_obj_t *parent, int32_t px, const char *text);
lv_obj_t *ui_bar(lv_obj_t *parent, int32_t w, int32_t h, lv_color_t color);
lv_obj_t *ui_row(lv_obj_t *parent);        /* przezroczysty kontener: flex w poziomie */
lv_obj_t *ui_column(lv_obj_t *parent);     /* to samo w pionie */

/* Kolor i polska nazwa stanu zadania. */
lv_color_t  ui_state_color(const app_task_row_t *r);
const char *ui_state_text(const app_task_row_t *r);
/* Kolor zadania na wykresach i w „oscyloskopie” (z demo inwersji — stały). */
lv_color_t  ui_task_color(const char *name);

const app_task_row_t *ui_find_task(const app_snapshot_t *s, const char *name);
uint32_t ui_cpu_permille(const app_snapshot_t *s);   /* 1000 − idle */

/* Ustawienia samego GUI (ekran Ustawienia). */
extern bool     ui_dark;
extern uint32_t ui_screen_off_s;           /* 0 = nigdy */
extern uint32_t ui_fps, ui_render_permille; /* płynność: klatki/s, procesor na rysowanie (‰) */
void ui_rebuild(void);                     /* po zmianie motywu: zbuduj wszystko od nowa */

#endif /* UI_INTERNAL_H */
