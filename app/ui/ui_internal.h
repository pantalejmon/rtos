/*
 * ui_internal.h — wspólne rzeczy ekranów GUI (pliki app/ui/ui_*.c, docs/08).
 *
 * Interfejs jak w telefonie (docs/08):
 *   pulpit (ui_launcher.c) — widżety (czas, CPU, sieć) i dok z ulubionymi aplikacjami,
 *   menu (ui_launcher.c) — siatka wszystkich aplikacji,
 *   aplikacje — każda na własnym ekranie, z paskiem „‹ tytuł” u góry:
 *     Monitor systemu (ui_monitor.c) — zakładki Przegląd, Zadania, Wykresy, Oscyloskop, Sieć,
 *     Dziennik systemu (ui_log.c) — wszystko z printf, jak terminal na UART,
 *     Rozszczepienie (ui_game.c), Ustawienia (ui_settings.c), O systemie (ui_about.c),
 *     xDrive (ui_xdrive.c) — moment na przednią oś, dane z xdrive_src.c,
 *     Błędy (ui_dtc.c), Odczyty (ui_live.c) — aplikacje BMW, dane z bmw_link.c,
 *   pasek stanu (ui.c) — na warstwie lv_layer_top, nad każdym ekranem.
 *
 * Każdy ekran/zakładka to para funkcji:
 *   ui_X_create(parent) — buduje kontrolki (raz, i ponownie po zmianie motywu),
 *   ui_X_update(snap)   — co sekundę wpisuje nowe liczby z migawki.
 * Wszystko woła wyłącznie zadanie gui — LVGL nie jest wielowątkowy.
 */
#ifndef UI_INTERNAL_H
#define UI_INTERNAL_H

#include <stdbool.h>
#include <stdint.h>

#include "app.h"
#include "gui.h"
#include "lvgl.h"
#include "ui.h"                            /* ui_app_t */

/* Kolory stałe (niezależne od motywu): zadania z demo i stany. */
#define UI_C_RUN     lv_palette_main(LV_PALETTE_GREEN)
#define UI_C_READY   lv_palette_main(LV_PALETTE_AMBER)
#define UI_C_WAIT    lv_palette_main(LV_PALETTE_LIGHT_BLUE)
#define UI_C_SLEEP   lv_palette_main(LV_PALETTE_GREY)
#define UI_C_EXIT    lv_palette_main(LV_PALETTE_RED)
#define UI_C_ACCENT  lv_palette_main(LV_PALETTE_TEAL)

/* Wymiary: ekran 480 × 272, pasek stanu 28, pasek aplikacji 36 → treść 480 × 208. */
#define UI_STATUS_H  28
#define UI_HEADER_H  36
#define UI_CONTENT_H (272 - UI_STATUS_H - UI_HEADER_H)

/* ---- Aplikacje i nawigacja (ui.c) ------------------------------------------ */

void ui_open(int app);                     /* ui_app_t, UI_HOME albo UI_MENU; z animacją */
void ui_back(void);                        /* tam, skąd otwarto aplikację (pulpit albo menu) */
const char *ui_app_name(int app);

/* Pusty ekran z miejscem na pasek stanu (padding u góry). */
lv_obj_t *ui_screen_base(void);
/* Ekran aplikacji: pasek „‹ tytuł” i obszar treści 480 × UI_CONTENT_H (*content). */
lv_obj_t *ui_app_screen(const char *title, lv_obj_t **content);
/* Przycisk „‹” — ui_back(). */
lv_obj_t *ui_back_button(lv_obj_t *parent);

/* ---- Ekrany ------------------------------------------------------------------ */

lv_obj_t *ui_desktop_create(void);
void ui_desktop_update(const app_snapshot_t *s);
lv_obj_t *ui_menu_create(void);
lv_obj_t *ui_monitor_create(unsigned active_tab);
void ui_monitor_update(const app_snapshot_t *s);
void ui_monitor_show_tab(unsigned tab);
unsigned ui_monitor_tab(void);
lv_obj_t *ui_log_create(void);
void ui_about_create(lv_obj_t *content);
void ui_about_update(const app_snapshot_t *s);

/* Zakładki Monitora i treść aplikacji. */
void ui_overview_create(lv_obj_t *tab);
void ui_overview_update(const app_snapshot_t *s);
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
void ui_xdrive_create(lv_obj_t *content);     /* xDrive: też własny timer (ui_xdrive.c) */
void ui_dtc_create(lv_obj_t *content);        /* Błędy (ui_dtc.c), własny timer */
void ui_live_create(lv_obj_t *content);       /* Odczyty (ui_live.c), własny timer */
void ui_game_create(lv_obj_t *content);       /* gra: bez update — żyje własnym timerem */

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
