/*
 * sched_internal.h — funkcje wewnętrzne jądra, niewidoczne dla aplikacji i portu.
 */
#ifndef SCHED_INTERNAL_H
#define SCHED_INTERNAL_H

/* Odlicza kwant czasu bieżącego zadania (task.c). Woła os_tick_isr(). */
void os_sched_tick(void);

#endif /* SCHED_INTERNAL_H */
