/*
 * task.c — zadania i scheduler priorytetowy (etap 3, docs/04).
 *
 * Zasada: zawsze działa gotowe zadanie o najwyższym priorytecie. Zadania
 * o równym priorytecie dzielą się procesorem po kwancie (round-robin z etapu 2).
 *
 * Struktury:
 *
 *   ready_bitmap   bit p = 1  ⇔  jest gotowe zadanie o priorytecie p
 *   ready[p]       kolejka FIFO gotowych zadań o priorytecie p (head → … → tail)
 *   sleep_head     śpiące zadania posortowane po wake_tick (najwcześniejsze pierwsze)
 *
 *   ready_bitmap = 0b…0000_1011
 *                         │ ││
 *   ready[3]: top ────────┘ ││
 *   ready[1]: obciazenie ───┘│
 *   ready[0]: idle ──────────┘     (idle jest zawsze gotowe → bitmapa nigdy nie jest 0)
 *
 *   sleep_head → led (wake 1500) → obciazenie (wake 1700) → NULL
 *
 * Niezmiennik: działające zadanie jest GŁOWĄ swojej kolejki ready[prio].
 * Dzięki temu wyjęcie go (os_delay, koniec zadania) i przesunięcie na koniec
 * (kwant, os_yield) to operacje O(1) na głowie listy.
 *
 * Kto woła co:
 *   SysTick_Handler → os_tick_isr() → os_sched_tick()   — budzi śpiących, odlicza kwant
 *   os_delay / os_yield / koniec zadania → port_request_context_switch() → PendSV
 *   PendSV_Handler (context_switch.S) → os_pick_next()  — CLZ na bitmapie, głowa kolejki
 *
 * Wszystkie te struktury zmieniają: zadania (w sekcji krytycznej), SysTick
 * i PendSV. SysTick i PendSV mają ten sam, najniższy priorytet, więc nie
 * przerywają się nawzajem.
 */
#include <stdbool.h>
#include <stddef.h>

#include "os.h"
#include "port.h"
#include "sched_internal.h"

typedef struct {
    tcb_t *head;
    tcb_t *tail;
} task_queue_t;

tcb_t *volatile os_current_tcb;          /* NULL, dopóki os_start() nie uruchomi pierwszego zadania */

static task_queue_t ready[OS_MAX_PRIORITIES];
static uint32_t     ready_bitmap;
static tcb_t       *sleep_head;

static uint32_t          slice_ticks;    /* ile ticków bieżące zadanie już wykorzystało */
static uint32_t          last_switch_cycles;
static volatile uint32_t switch_count;

static tcb_t    idle_tcb;
static uint32_t idle_stack[OS_IDLE_STACK_WORDS] OS_STACK_ALIGN;

static void task_exit(void);

/* ---- Kolejki gotowych ------------------------------------------------- */

static void ready_push_tail(tcb_t *t)
{
    task_queue_t *q = &ready[t->prio];
    t->next = NULL;
    if (q->tail != NULL)
        q->tail->next = t;
    else
        q->head = t;
    q->tail = t;
    ready_bitmap |= 1u << t->prio;
}

static tcb_t *ready_pop_head(uint8_t prio)
{
    task_queue_t *q = &ready[prio];
    tcb_t *t = q->head;
    q->head = t->next;
    if (q->head == NULL)
    {
        q->tail = NULL;
        ready_bitmap &= ~(1u << prio);   /* kolejka pusta → zgaś bit */
    }
    t->next = NULL;
    return t;
}

/* Głowa na koniec kolejki — następne zadanie o tym priorytecie dostaje procesor.
 * Zwraca false, gdy w kolejce jest tylko jedno zadanie (nie ma z kim się dzielić). */
static bool ready_rotate(uint8_t prio)
{
    task_queue_t *q = &ready[prio];
    if (q->head == NULL || q->head->next == NULL)
        return false;
    ready_push_tail(ready_pop_head(prio));
    return true;
}

/* ---- Lista śpiących --------------------------------------------------- */

/* Porównanie ticków odporne na przekręcenie licznika (co ~49 dni):
 * a jest „wcześniej” niż b, jeśli różnica jako liczba ze znakiem jest ujemna. */
static bool tick_before(uint32_t a, uint32_t b)
{
    return (int32_t)(a - b) < 0;
}

static void sleep_insert(tcb_t *t)
{
    tcb_t **pp = &sleep_head;
    while (*pp != NULL && !tick_before(t->wake_tick, (*pp)->wake_tick))
        pp = &(*pp)->next;               /* równe czasy: za istniejącymi (FIFO) */
    t->next = *pp;
    *pp = t;
}

/* ---- Tworzenie i start ------------------------------------------------ */

static void tcb_init(tcb_t *tcb, const char *name, os_task_fn fn, void *arg,
                     uint8_t prio, uint32_t *stack, uint32_t stack_words)
{
    /* Wypełnij stos wzorem. Później os_task_stack_unused() policzy, ile słów
     * od dołu zostało nietkniętych — tak mierzy się zużycie stosu (high-water mark). */
    for (uint32_t i = 0; i < stack_words; i++)
        stack[i] = OS_STACK_FILL;

    tcb->name        = name;
    tcb->prio        = prio;
    tcb->state       = OS_TASK_READY;
    tcb->wake_tick   = 0;
    tcb->stack_base  = stack;
    tcb->stack_words = stack_words;
    tcb->run_count   = 0;
    tcb->run_cycles  = 0;

    /* Stos rośnie w dół, więc zaczynamy od końca tablicy. Port układa na nim
     * ramkę „jakby zadanie zostało kiedyś przerwane” (docs/03, rozdz. 3). */
    tcb->sp = port_stack_init(stack + stack_words, fn, arg, task_exit);
}

int os_task_create(tcb_t *tcb, const char *name, os_task_fn fn, void *arg,
                   uint8_t prio, uint32_t *stack, uint32_t stack_words)
{
    if (tcb == NULL || fn == NULL || stack == NULL || stack_words < OS_MIN_STACK_WORDS
        || prio >= OS_MAX_PRIORITIES)
        return -1;

    tcb_init(tcb, name, fn, arg, prio, stack, stack_words);

    uint32_t s = port_enter_critical();
    ready_push_tail(tcb);
    /* Utworzone z działającego zadania i ważniejsze od niego → niech od razu ruszy. */
    if (os_current_tcb != NULL && prio > os_current_tcb->prio)
        port_request_context_switch();
    port_exit_critical(s);

    return 0;
}

/* Zadanie idle: działa tylko wtedy, gdy nic innego nie jest gotowe. WFI usypia
 * rdzeń do najbliższego przerwania (SysTick co 1 ms) — mniej prądu i ciepła. */
static void idle_task(void *arg)
{
    (void)arg;
    for (;;)
        port_wait_for_interrupt();
}

void os_start(void)
{
    tcb_init(&idle_tcb, "idle", idle_task, NULL, 0, idle_stack, OS_IDLE_STACK_WORDS);
    ready_push_tail(&idle_tcb);

    /* Przerwania wyłączone aż do chwili, w której port uruchomi pierwsze zadanie.
     * Wcześniej SysTick nie może zgłosić PendSV (patrz port_start_first_task()). */
    (void)port_enter_critical();

    tcb_t *first = ready[port_highest_bit(ready_bitmap)].head;
    first->state = OS_TASK_RUNNING;
    first->run_count++;
    slice_ticks = 0;
    last_switch_cycles = port_cycles();
    os_current_tcb = first;

    port_start_first_task();             /* nie wraca */
}

/* ---- Oddawanie procesora ---------------------------------------------- */

void os_yield(void)
{
    uint32_t s = port_enter_critical();
    ready_rotate(os_current_tcb->prio);
    port_request_context_switch();       /* PendSV czeka na koniec sekcji krytycznej */
    port_exit_critical(s);
}

/* Wyjmij bieżące zadanie z gotowych i uśpij do ticka `wake`. */
static void sleep_until(uint32_t wake)
{
    uint32_t s = port_enter_critical();
    tcb_t *self = os_current_tcb;
    ready_pop_head(self->prio);          /* niezmiennik: bieżące jest głową swojej kolejki */
    self->state     = OS_TASK_BLOCKED;
    self->wake_tick = wake;
    sleep_insert(self);
    port_request_context_switch();
    port_exit_critical(s);               /* tu PendSV od razu przełącza na inne zadanie,
                                          * a wracamy dopiero po obudzeniu */
}

void os_delay(uint32_t ticks)
{
    if (os_current_tcb == NULL)
    {
        /* Przed os_start() nie ma czego uśpić — czekamy aktywnie (SysTick już działa). */
        uint32_t start = os_ticks();
        while (os_ticks() - start < ticks) { }
        return;
    }
    if (ticks == 0)
    {
        os_yield();
        return;
    }
    sleep_until(os_ticks() + ticks);
}

void os_delay_until(uint32_t *prev_wake, uint32_t period)
{
    uint32_t wake = *prev_wake + period;
    *prev_wake = wake;
    if (tick_before(os_ticks(), wake))
        sleep_until(wake);
    /* Termin już minął (zadanie się spóźniło) — nie śpimy, nadrabiamy od razu. */
}

/* ---- Wywoływane z przerwań -------------------------------------------- */

/* Z PendSV_Handler przy wyłączonych przerwaniach. Musi być krótkie. */
void os_pick_next(void)
{
    tcb_t *cur = os_current_tcb;

    /* Pomiar czasu: od poprzedniego przełączenia do teraz działało `cur`. */
    uint32_t now = port_cycles();
    cur->run_cycles += now - last_switch_cycles;
    last_switch_cycles = now;

    /* Najwyższy gotowy priorytet = najstarszy ustawiony bit: jedna instrukcja CLZ. */
    tcb_t *next = ready[port_highest_bit(ready_bitmap)].head;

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

/* Z os_tick_isr(), czyli z SysTick_Handler, co 1 ms. */
void os_sched_tick(void)
{
    tcb_t *cur = os_current_tcb;
    if (cur == NULL)
        return;                          /* scheduler jeszcze nie wystartował */

    bool need_switch = false;

    /* 1. Budzenie: lista jest posortowana, więc sprawdzamy tylko jej początek. */
    uint32_t now = os_ticks();
    while (sleep_head != NULL && !tick_before(now, sleep_head->wake_tick))
    {
        tcb_t *t = sleep_head;
        sleep_head = t->next;
        t->state = OS_TASK_READY;
        ready_push_tail(t);
        if (t->prio > cur->prio)
            need_switch = true;          /* obudziło się coś ważniejszego — wywłaszcz */
    }

    /* 2. Kwant: liczy się tylko wtedy, gdy jest z kim się dzielić (inne gotowe
     *    zadanie o tym samym priorytecie). Samotne zadanie działa bez przerw. */
    if (cur->state == OS_TASK_RUNNING && ready[cur->prio].head->next != NULL)
    {
        if (++slice_ticks >= OS_TIME_SLICE_TICKS)
        {
            ready_rotate(cur->prio);
            need_switch = true;
        }
    }

    if (need_switch)
        port_request_context_switch();   /* PendSV wykona się zaraz po wyjściu z SysTick */
}

/* ---- Koniec zadania --------------------------------------------------- */

/*
 * Tu „wraca” funkcja zadania, jeśli kiedyś zakończy pętlę — port wpisał adres
 * task_exit do LR w początkowej ramce stosu. Zadanie wypada z kolejki gotowych
 * i oddaje procesor; jego TCB i stos można potem użyć ponownie.
 */
static void task_exit(void)
{
    uint32_t s = port_enter_critical();
    tcb_t *self = os_current_tcb;
    ready_pop_head(self->prio);
    self->state = OS_TASK_EXITED;
    port_request_context_switch();
    port_exit_critical(s);

    for (;;) { }                         /* nie wrócimy tu: zadania nie ma w żadnej kolejce */
}

/* ---- Statystyki ------------------------------------------------------- */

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

uint32_t os_cycles(void)
{
    return port_cycles();
}

const tcb_t *os_idle_task(void)
{
    return &idle_tcb;
}
