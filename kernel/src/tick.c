/*
 * tick.c — czas systemowy.
 *
 * Etap 2: co tick odliczamy kwant round-robin (os_sched_tick w task.c).
 * Etap 3 dopisze tu budzenie zadań z listy śpiących.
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
