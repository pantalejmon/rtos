/*
 * task.c — zadania i scheduler priorytetowy (etap 3, docs/04),
 * czekanie na obiekty z limitem czasu (etap 4, docs/05).
 *
 * Zasada: zawsze działa gotowe zadanie o najwyższym priorytecie. Zadania
 * o równym priorytecie dzielą się procesorem po kwancie (round-robin z etapu 2).
 *
 * Struktury:
 *
 *   ready_bitmap   bit p = 1  ⇔  jest gotowe zadanie o priorytecie p
 *   ready[p]       kolejka FIFO gotowych zadań o priorytecie p (head → … → tail), pole next
 *   sleep_head     śpiące zadania posortowane po wake_tick, pole sleep_next
 *   os_waitq_t     zadania czekające na obiekt (semafor, mutex, kolejka), pole next,
 *                  posortowane po priorytecie — w sync.c
 *
 * Zadanie czekające z limitem czasu jest naraz w kolejce obiektu (next)
 * i na liście śpiących (sleep_next). Budzi je to, co nastąpi pierwsze:
 * obiekt (wynik OS_OK) albo SysTick (wynik OS_TIMEOUT).
 *
 * Niezmiennik: działające zadanie jest GŁOWĄ swojej kolejki ready[prio].
 * Dzięki temu wyjęcie go (czekanie, koniec zadania) i przesunięcie na koniec
 * (kwant, os_yield) to operacje O(1) na głowie listy.
 *
 * Wszystkie te struktury zmieniają: zadania i przerwania (w sekcji krytycznej
 * port_enter_critical) oraz PendSV (też przy podniesionym BASEPRI).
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

/* Zapis przełączeń (os_trace_start). trace_cap = 0: zapis wyłączony. */
static os_trace_ev_t *trace_buf;
static uint32_t       trace_cap, trace_len;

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

static void ready_push_head(tcb_t *t)
{
    task_queue_t *q = &ready[t->prio];
    t->next = q->head;
    q->head = t;
    if (q->tail == NULL)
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

/* Wyjęcie z dowolnego miejsca kolejki (zmiana priorytetu). O(n), ale zadań
 * o jednym priorytecie jest zwykle kilka. */
static void ready_remove(tcb_t *t)
{
    task_queue_t *q = &ready[t->prio];
    if (q->head == t)
    {
        ready_pop_head(t->prio);
        return;
    }
    tcb_t *prev = q->head;
    while (prev->next != t)
        prev = prev->next;
    prev->next = t->next;
    if (q->tail == t)
        q->tail = prev;
    t->next = NULL;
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
        pp = &(*pp)->sleep_next;         /* równe czasy: za istniejącymi (FIFO) */
    t->sleep_next = *pp;
    *pp = t;
    t->sleeping = 1;
}

static void sleep_remove(tcb_t *t)
{
    tcb_t **pp = &sleep_head;
    while (*pp != t)
        pp = &(*pp)->sleep_next;
    *pp = t->sleep_next;
    t->sleep_next = NULL;
    t->sleeping = 0;
}

/* ---- Kolejki czekających na obiekt ------------------------------------ */

/* Wstaw według priorytetu (najważniejsze pierwsze), równe — w kolejności przyjścia. */
static void waitq_insert(os_waitq_t *wq, tcb_t *t)
{
    tcb_t **pp = &wq->head;
    while (*pp != NULL && (*pp)->prio >= t->prio)
        pp = &(*pp)->next;
    t->next = *pp;
    *pp = t;
}

static void waitq_remove(os_waitq_t *wq, tcb_t *t)
{
    tcb_t **pp = &wq->head;
    while (*pp != t)
        pp = &(*pp)->next;
    *pp = t->next;
    t->next = NULL;
}

/* ---- Blokowanie, budzenie, zmiana priorytetu (sched_internal.h) -------- */

void os_sched_block(os_waitq_t *wq, uint32_t timeout)
{
    tcb_t *self = os_current_tcb;

    ready_pop_head(self->prio);          /* niezmiennik: bieżące jest głową swojej kolejki */
    self->state       = OS_TASK_BLOCKED;
    self->wait_result = OS_OK;
    self->wait_q      = wq;
    if (wq != NULL)
        waitq_insert(wq, self);
    if (timeout != OS_WAIT_FOREVER)
    {
        self->wake_tick = os_ticks() + timeout;
        sleep_insert(self);
    }
    port_request_context_switch();       /* wykona się po wyjściu z sekcji krytycznej */
}

/* Zdejmij zadanie ze wszystkich list czekania i dopisz do gotowych. */
static void wake_task(tcb_t *t, int result)
{
    if (t->wait_q != NULL)
    {
        waitq_remove(t->wait_q, t);
        t->wait_q = NULL;
    }
    if (t->sleeping)
        sleep_remove(t);
    t->wait_result = (int8_t)result;
    t->state = OS_TASK_READY;
    ready_push_tail(t);
    if (t->prio > os_current_tcb->prio)
        port_request_context_switch();   /* obudziło się coś ważniejszego — wywłaszcz */
}

bool os_sched_wake_one(os_waitq_t *wq)
{
    if (wq->head == NULL)
        return false;
    wake_task(wq->head, OS_OK);          /* głowa = najważniejsze czekające */
    return true;
}

void os_sched_set_prio(tcb_t *t, uint8_t prio)
{
    if (t->prio == prio)
        return;

    switch (t->state)
    {
    case OS_TASK_RUNNING:
        /* Zwykle: właściciel mutexu oddaje odziedziczony priorytet. Zostaje głową
         * kolejki nowego priorytetu (niezmiennik), a PendSV sprawdzi, czy teraz
         * nie ma kogoś ważniejszego. */
        ready_remove(t);
        t->prio = prio;
        ready_push_head(t);
        port_request_context_switch();
        break;
    case OS_TASK_READY:
        /* Zwykle: właściciel mutexu dziedziczy priorytet czekającego. */
        ready_remove(t);
        t->prio = prio;
        ready_push_tail(t);
        if (prio > os_current_tcb->prio)
            port_request_context_switch();
        break;
    case OS_TASK_BLOCKED:
        t->prio = prio;
        if (t->wait_q != NULL)
        {
            /* Kolejka czekających jest posortowana po priorytecie — przestaw. */
            os_waitq_t *wq = t->wait_q;
            waitq_remove(wq, t);
            waitq_insert(wq, t);
        }
        break;
    default:
        t->prio = prio;
        break;
    }
}

/* ---- Tworzenie i start ------------------------------------------------ */

static void tcb_init(tcb_t *tcb, const char *name, os_task_fn fn, void *arg,
                     uint8_t prio, uint32_t *stack, uint32_t stack_words)
{
    /* Wypełnij stos wzorem. Później os_task_stack_unused() policzy, ile słów
     * od dołu zostało nietkniętych — tak mierzy się zużycie stosu (high-water mark). */
    for (uint32_t i = 0; i < stack_words; i++)
        stack[i] = OS_STACK_FILL;

    tcb->next        = NULL;
    tcb->sleep_next  = NULL;
    tcb->name        = name;
    tcb->prio        = prio;
    tcb->base_prio   = prio;
    tcb->state       = OS_TASK_READY;
    tcb->sleeping    = 0;
    tcb->wait_result = OS_OK;
    tcb->wait_q      = NULL;
    tcb->held        = NULL;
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
        return OS_ERROR;

    tcb_init(tcb, name, fn, arg, prio, stack, stack_words);

    uint32_t s = port_enter_critical();
    ready_push_tail(tcb);
    /* Utworzone z działającego zadania i ważniejsze od niego → niech od razu ruszy. */
    if (os_current_tcb != NULL && prio > os_current_tcb->prio)
        port_request_context_switch();
    port_exit_critical(s);

    return OS_OK;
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

    /* Sekcja krytyczna aż do chwili, w której port uruchomi pierwsze zadanie.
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
    if (port_in_isr())
        return;
    uint32_t s = port_enter_critical();
    ready_rotate(os_current_tcb->prio);
    port_request_context_switch();       /* PendSV czeka na koniec sekcji krytycznej */
    port_exit_critical(s);
}

void os_delay(uint32_t ticks)
{
    if (port_in_isr())
        return;                          /* przerwanie nie może czekać */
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
    uint32_t s = port_enter_critical();
    os_sched_block(NULL, ticks);         /* NULL: czekamy tylko na czas */
    port_exit_critical(s);               /* tu PendSV przełącza na inne zadanie,
                                          * a wracamy dopiero po obudzeniu */
}

void os_delay_until(uint32_t *prev_wake, uint32_t period)
{
    if (port_in_isr())
        return;
    uint32_t s = port_enter_critical();
    uint32_t wake = *prev_wake + period;
    *prev_wake = wake;
    uint32_t now = os_ticks();
    if (tick_before(now, wake))
        os_sched_block(NULL, wake - now);
    /* Termin już minął (zadanie się spóźniło) — nie śpimy, nadrabiamy od razu. */
    port_exit_critical(s);
}

/* ---- Wywoływane z przerwań -------------------------------------------- */

/* Z PendSV_Handler przy podniesionym BASEPRI. Musi być krótkie. */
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
        if (trace_len < trace_cap)       /* „oscyloskop”: od teraz procesor ma `next` */
        {
            trace_buf[trace_len].cycles = now;
            trace_buf[trace_len].task   = next;
            trace_len++;
        }
    }
    slice_ticks = 0;                     /* nowe zadanie dostaje pełny kwant */
    os_current_tcb = next;
}

/* Z os_tick_isr(), czyli z SysTick_Handler, co 1 ms. */
void os_sched_tick(void)
{
    if (os_current_tcb == NULL)
        return;                          /* scheduler jeszcze nie wystartował */

    /* SysTick ma najniższy priorytet — przerwanie wołające API RTOS-a (np. UART
     * wkładający bajt do kolejki) mogłoby wejść w połowie zmiany list. */
    uint32_t s = port_enter_critical();

    /* 1. Budzenie: lista jest posortowana, więc sprawdzamy tylko jej początek.
     *    Kto jeszcze czekał na obiekt, dostaje OS_TIMEOUT. */
    uint32_t now = os_ticks();
    while (sleep_head != NULL && !tick_before(now, sleep_head->wake_tick))
        wake_task(sleep_head, OS_TIMEOUT);

    /* 2. Kwant: liczy się tylko wtedy, gdy jest z kim się dzielić (inne gotowe
     *    zadanie o tym samym priorytecie). Samotne zadanie działa bez przerw. */
    tcb_t *cur = os_current_tcb;
    if (cur->state == OS_TASK_RUNNING && ready[cur->prio].head->next != NULL)
    {
        if (++slice_ticks >= OS_TIME_SLICE_TICKS)
        {
            ready_rotate(cur->prio);
            port_request_context_switch();
        }
    }

    port_exit_critical(s);
}

/* ---- Koniec zadania --------------------------------------------------- */

/*
 * Tu „wraca” funkcja zadania, jeśli kiedyś zakończy pętlę — port wpisał adres
 * task_exit do LR w początkowej ramce stosu. Zadanie wypada z kolejki gotowych
 * i oddaje procesor; jego TCB i stos można potem użyć ponownie.
 * (Mutexy trzymane przez kończące się zadanie zostają zablokowane — to błąd aplikacji.)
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

bool os_is_running(void)
{
    return os_current_tcb != NULL;
}

uint32_t os_context_switches(void)
{
    return switch_count;
}

uint32_t os_cycles(void)
{
    return port_cycles();
}

void os_trace_start(os_trace_ev_t *buf, uint32_t n)
{
    uint32_t c = port_enter_critical();
    trace_buf = buf;
    trace_len = 0;
    trace_cap = n;
    if (n > 0u)
    {
        buf[0].cycles = port_cycles();
        buf[0].task   = os_current_tcb;
        trace_len = 1;
    }
    port_exit_critical(c);
}

uint32_t os_trace_stop(void)
{
    uint32_t c = port_enter_critical();
    if (trace_len < trace_cap)
    {
        trace_buf[trace_len].cycles = port_cycles();
        trace_buf[trace_len].task   = NULL;      /* koniec ostatniego odcinka */
        trace_len++;
    }
    trace_cap = 0;
    uint32_t n = trace_len;
    port_exit_critical(c);
    return n;
}

const tcb_t *os_idle_task(void)
{
    return &idle_tcb;
}
