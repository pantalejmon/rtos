/*
 * sched_internal.h — funkcje wewnętrzne jądra (task.c ↔ tick.c, sync.c),
 * niewidoczne dla aplikacji i portu.
 *
 * Wszystkie poza os_sched_tick() wołać WYŁĄCZNIE w sekcji krytycznej
 * (port_enter_critical) — zmieniają listy schedulera.
 */
#ifndef SCHED_INTERNAL_H
#define SCHED_INTERNAL_H

#include <stdbool.h>
#include <stdint.h>

#include "os.h"

/* Budzi śpiące zadania i odlicza kwant (task.c). Woła os_tick_isr() co tick. */
void os_sched_tick(void);

/*
 * Bieżące zadanie przestaje być gotowe i czeka:
 *   wq != NULL — w kolejce obiektu (posortowanej po priorytecie),
 *   timeout    — na liście śpiących (OS_WAIT_FOREVER = bez limitu).
 * Zgłasza PendSV: przełączenie nastąpi przy wyjściu z sekcji krytycznej,
 * a wołający wróci z port_exit_critical() dopiero po obudzeniu. Wynik czekania
 * jest wtedy w os_current_tcb->wait_result (OS_OK albo OS_TIMEOUT).
 */
void os_sched_block(os_waitq_t *wq, uint32_t timeout);

/* Budzi najważniejsze zadanie z kolejki (wynik OS_OK). false = kolejka pusta.
 * Jeśli obudzone jest ważniejsze od bieżącego, zgłasza PendSV. */
bool os_sched_wake_one(os_waitq_t *wq);

/* Zmienia bieżący priorytet zadania w dowolnym stanie (dziedziczenie priorytetu)
 * i przestawia je w odpowiedniej kolejce. Zgłasza PendSV, jeśli trzeba. */
void os_sched_set_prio(tcb_t *t, uint8_t prio);

#endif /* SCHED_INTERNAL_H */
