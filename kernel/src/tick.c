/*
 * tick.c — czas systemowy.
 *
 * Co tick os_sched_tick() (task.c) budzi zadania z listy śpiących
 * i odlicza kwant round-robin.
 */
#include "os.h"
#include "sched_internal.h"

static volatile uint32_t tick_count;

void os_tick_isr(void)
{
    tick_count++;
    os_sched_tick();
}

uint32_t os_ticks(void)
{
    return tick_count;      /* odczyt 32-bitowego słowa jest atomowy na Cortex-M */
}
