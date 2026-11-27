/*
 * task.c — zadania i scheduler round-robin (etap 2, docs/03).
 *
 * Wszystkie zadania gotowe do pracy tworzą pierścień (lista jednokierunkowa,
 * w której ostatni element wskazuje na pierwszy):
 *
 *     ┌──► led ──► licznik A ──► licznik B ──► raport ──┐
 *     └─────────────────────────────────────────────────┘
 *
 * Scheduler po prostu przechodzi do os_current_tcb->next. Nie ma priorytetów
 * (to etap 3) — każde zadanie dostaje po kolei kwant OS_TIME_SLICE_TICKS.
 *
 * Kto woła co:
 *   SysTick_Handler → os_tick_isr() → os_sched_tick()   — odlicza kwant
 *   os_yield() / koniec kwantu → port_request_context_switch() → PendSV
 *   PendSV_Handler (context_switch.S) → os_pick_next()  — wybiera następne zadanie
 */
#include <stddef.h>

#include "os.h"
#include "port.h"
#include "sched_internal.h"

tcb_t *volatile os_current_tcb;          /* NULL, dopóki os_start() nie uruchomi pierwszego zadania */

static tcb_t   *ring_tail;               /* ostatnio dodane zadanie; ring_tail->next = pierwsze */
static uint32_t slice_ticks;             /* ile ticków bieżące zadanie już wykorzystało */
static volatile uint32_t switch_count;

static void task_exit(void);

int os_task_create(tcb_t *tcb, const char *name, os_task_fn fn, void *arg,
                   uint8_t prio, uint32_t *stack, uint32_t stack_words)
{
    if (tcb == NULL || fn == NULL || stack == NULL || stack_words < OS_MIN_STACK_WORDS)
        return -1;

    /* Wypełnij stos wzorem. Później os_task_stack_unused() policzy, ile słów
     * od dołu zostało nietkniętych — tak mierzy się zużycie stosu (high-water mark). */
    for (uint32_t i = 0; i < stack_words; i++)
        stack[i] = OS_STACK_FILL;

    tcb->name        = name;
    tcb->prio        = prio;
    tcb->state       = OS_TASK_READY;
    tcb->stack_base  = stack;
    tcb->stack_words = stack_words;
    tcb->run_count   = 0;

    /* Stos rośnie w dół, więc zaczynamy od końca tablicy. Port układa na nim
     * ramkę „jakby zadanie zostało kiedyś przerwane” (docs/03, rozdz. 3). */
    tcb->sp = port_stack_init(stack + stack_words, fn, arg, task_exit);

    /* Dopisz na koniec pierścienia. Sekcja krytyczna, bo zadanie może być
     * tworzone, gdy scheduler już działa — PendSV nie może zobaczyć pół-wpiętego TCB. */
    uint32_t s = port_enter_critical();
    if (ring_tail == NULL)
    {
        tcb->next = tcb;                 /* jedyne zadanie wskazuje samo na siebie */
    }
    else
    {
        tcb->next = ring_tail->next;     /* nowe → pierwsze */
        ring_tail->next = tcb;           /* dotychczasowe ostatnie → nowe */
    }
    ring_tail = tcb;
    port_exit_critical(s);

    return 0;
}

void os_start(void)
{
    if (ring_tail == NULL)
        for (;;) { }                     /* nie utworzono żadnego zadania */

    /* Przerwania wyłączone aż do chwili, w której port uruchomi pierwsze zadanie.
     * Wcześniej SysTick nie może zgłosić PendSV (patrz port_start_first_task()). */
    (void)port_enter_critical();

    tcb_t *first = ring_tail->next;      /* pierwsze utworzone */
    first->state = OS_TASK_RUNNING;
    first->run_count++;
    slice_ticks = 0;
    os_current_tcb = first;

    port_start_first_task();             /* nie wraca */
}

void os_yield(void)
{
    /* PendSV ma najniższy priorytet, ale zadanie działa w trybie wątku, czyli
     * jeszcze niżej — przełączenie nastąpi od razu po tej instrukcji. */
    port_request_context_switch();
}

/* Wołane z PendSV_Handler przy wyłączonych przerwaniach. Musi być krótkie. */
void os_pick_next(void)
{
    tcb_t *cur  = os_current_tcb;
    tcb_t *next = cur->next;             /* działa też, gdy cur właśnie wypadło z pierścienia:
                                          * jego ->next dalej wskazuje na zadanie z pierścienia */

    if (cur->state == OS_TASK_RUNNING)
        cur->state = OS_TASK_READY;
    next->state = OS_TASK_RUNNING;

    if (next != cur)
    {
        next->run_count++;
        switch_count++;
    }
    slice_ticks = 0;                     /* nowe zadanie dostaje pełny kwant */
    os_current_tcb = next;
}

/* Wołane z os_tick_isr(), czyli z SysTick_Handler. */
void os_sched_tick(void)
{
    if (os_current_tcb == NULL)
        return;                          /* scheduler jeszcze nie wystartował */

    if (++slice_ticks >= OS_TIME_SLICE_TICKS)
    {
        slice_ticks = 0;
        port_request_context_switch();   /* PendSV wykona się zaraz po wyjściu z SysTick */
    }
}

/*
 * Tu „wraca” funkcja zadania, jeśli kiedyś zakończy pętlę — port wpisał adres
 * task_exit do LR w początkowej ramce stosu. Zadanie usuwa się z pierścienia
 * i oddaje procesor; jego TCB i stos można potem użyć ponownie.
 */
static void task_exit(void)
{
    uint32_t s = port_enter_critical();
    tcb_t *self = os_current_tcb;

    tcb_t *prev = self;                  /* szukamy poprzednika w pierścieniu */
    while (prev->next != self)
        prev = prev->next;

    if (prev == self)
        for (;;) { }                     /* ostatnie zadanie — nie ma do czego przełączyć
                                          * (w etapie 3 zawsze będzie jeszcze zadanie idle) */

    prev->next = self->next;
    if (ring_tail == self)
        ring_tail = prev;
    self->state = OS_TASK_EXITED;
    port_exit_critical(s);

    os_yield();
    for (;;) { }                         /* nie wrócimy tu: zadania nie ma już w pierścieniu */
}

uint32_t os_task_stack_unused(const tcb_t *tcb)
{
    uint32_t n = 0;
    while (n < tcb->stack_words && tcb->stack_base[n] == OS_STACK_FILL)
        n++;
    return n;
}

uint32_t os_context_switches(void)
{
    return switch_count;
}
