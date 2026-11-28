/*
 * app.h — to, co aplikacja udostępnia interfejsowi graficznemu (docs/08).
 *
 * Zadanie `top` co sekundę zbiera statystyki do migawki (pod con_mutex).
 * GUI bierze kopię migawki — nie czyta zmiennych innych zadań wprost i nie
 * trzyma mutexu dłużej niż na czas memcpy.
 *
 * Ustawienia zmieniane z ekranu to zwykłe zmienne volatile: jeden piszący
 * (GUI), czytający — zadania demo. Zapis/odczyt 32 bitów jest atomowy.
 */
#ifndef APP_H
#define APP_H

#include <stdbool.h>
#include <stdint.h>

#include "net.h"
#include "os.h"

#define APP_MAX_TASKS  16u

typedef struct {
    const tcb_t *tcb;                   /* NULL = wiersz pusty */
    const char  *name;
    uint8_t      prio, base_prio;       /* prio > base_prio = odziedziczony */
    uint8_t      state;                 /* os_task_state_t */
    const char  *state_name;            /* "dziala", "czeka", "spi"… */
    uint32_t     permille;              /* CPU w ostatniej sekundzie, ‰; UINT32_MAX = brak pomiaru */
    uint32_t     stack_used, stack_size, runs;
} app_task_row_t;

typedef struct {
    uint32_t       time_s;
    unsigned       n_tasks;
    app_task_row_t task[APP_MAX_TASKS]; /* ostatni = idle */
    uint32_t       switches;            /* przełączeń kontekstu w ostatniej sekundzie */
    uint32_t       late_ms;             /* spóźnienie zadania top */
    uint32_t       high_wait_last, high_wait_max;   /* inwersja: ile wysoki czekał na mutex */
    net_info_t     net;
    uint32_t       www_requests;
    uint32_t       touch_presses, button_presses;
} app_snapshot_t;

/* Kopia migawki z ostatniej sekundy (krótko bierze con_mutex). */
void app_snapshot(app_snapshot_t *s);

/* Wypisz tekst na konsolę pod con_mutex (np. ostrzeżenia LVGL z zadania gui). */
void app_print(const char *s);

/* Gdzie jest palec (dla GUI). Zapisuje zadanie `dotyk`. */
bool app_touch(int32_t *x, int32_t *y);

/* ---- Ustawienia (ekran Ustawienia) ---------------------------------------- */

extern volatile uint32_t app_mid_busy_ms;    /* ile ms na sekundę liczy `sredni` (0–800) */
extern volatile uint32_t app_led_toggle_ms;  /* co ile ms dioda zmienia stan */

/* Scenariusz inwersji: w której ms każdej sekundy co się dzieje (do „oscyloskopu”). */
#define INV_LOW_AT          500u        /* niski bierze mutex i trzyma go 50 ms */
#define INV_HIGH_AT         510u        /* wysoki chce ten sam mutex */
#define INV_MID_AT          520u        /* sredni liczy app_mid_busy_ms, mutexu nie potrzebuje */
#define INV_LOW_HOLD_MS     50u

#endif /* APP_H */
