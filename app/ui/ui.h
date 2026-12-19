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

/* Aplikacje na ekranie głównym (w tej kolejności; numer = komenda `app N`). */
typedef enum {
    UI_APP_MONITOR,                     /* Monitor systemu: Przegląd, Zadania, Wykresy, Oscyloskop, Sieć */
    UI_APP_LOG,                         /* Dziennik systemu: konsola UART na ekranie */
    UI_APP_GAME,                        /* Rozszczepienie */
    UI_APP_SETTINGS,
    UI_APP_ABOUT,
    UI_APP_XDRIVE,                      /* xDrive: moment na przednią oś (projekt ~/projekty/xdrive) */
    UI_APP_DTC,                         /* Błędy: pamięć błędów sterowników BMW (tylko odczyt) */
    UI_APP_LIVE,                        /* Odczyty: PID-y OBD i hipotezy BMW */
    UI_APP_COUNT,
    UI_HOME = -1,                       /* pulpit z widżetami */
    UI_MENU = -2,                       /* menu: siatka wszystkich aplikacji */
} ui_app_t;

/* Nawigacja z innego zadania (konsola, przycisk B1): zadanie gui wykona ją
 * w swojej pętli. Zakładki Monitora: 0 Przegląd, 1 Zadania, 2 Wykresy,
 * 3 Oscyloskop, 4 Sieć. */
void ui_show_home(void);                   /* pulpit */
void ui_show_menu(void);
void ui_show_back(void);                   /* jak „‹”: tam, skąd otwarto aplikację */
void ui_show_app(unsigned app);
void ui_show_tab(unsigned n);              /* otwiera Monitor na zakładce n */

/* Nagraj „oscyloskopem” najbliższe okno (jak przycisk Nagraj). Wolno z innego zadania. */
void ui_scope_record(void);

/* Rozszczepienie: pokaz — komputer gra sam ze sobą. Wolno z innego zadania. */
void ui_game_demo(void);

/* Płynność w ostatniej sekundzie: klatki/s i ile procesora zjadło rysowanie (‰). */
void ui_perf(uint32_t *fps, uint32_t *render_permille);

/* Funkcja zadania gui. arg: const ui_config_t *. Bez ekranu zadanie od razu się kończy. */
void ui_task(void *arg);

#endif /* UI_H */
