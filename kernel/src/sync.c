/*
 * sync.c — semafory, mutexy, kolejki (etap 4, docs/05).
 *
 * Wszystkie trzy obiekty działają według jednego wzoru:
 *
 *   for (;;) {
 *       sekcja krytyczna {
 *           zasób dostępny?  → weź go, wyjdź z sekcji, return OS_OK
 *           czas minął?      → wyjdź z sekcji, return OS_TIMEOUT
 *           os_sched_block(kolejka obiektu, pozostały czas)
 *       }                    ← tu PendSV przełącza na inne zadanie; wracamy po obudzeniu
 *       obudził nas limit czasu? → return OS_TIMEOUT
 *       obudził nas obiekt       → spróbuj jeszcze raz (pętla)
 *   }
 *
 * Druga próba jest potrzebna, bo między obudzeniem a dojściem do procesora
 * zasób mogło zabrać zadanie ważniejsze. Strona „oddająca” (give, unlock,
 * send) tylko zwalnia zasób i budzi najważniejsze czekające zadanie.
 */
#include <stddef.h>
#include <string.h>

#include "os.h"
#include "port.h"
#include "sched_internal.h"

/* Ile ticków zostało z limitu `timeout` liczonego od `start`. 0 = czas minął. */
static uint32_t time_left(uint32_t timeout, uint32_t start)
{
    if (timeout == OS_WAIT_FOREVER)
        return OS_WAIT_FOREVER;
    uint32_t elapsed = os_ticks() - start;
    return elapsed >= timeout ? 0u : timeout - elapsed;
}

/* ---- Semafor ---------------------------------------------------------- */

void os_sem_init(os_sem_t *s, uint32_t initial)
{
    s->count = initial;
    s->waiters.head = NULL;
}

int os_sem_take(os_sem_t *s, uint32_t timeout)
{
    if (port_in_isr())
        return OS_ERROR;                 /* przerwanie nie może czekać */

    uint32_t start = os_ticks();
    for (;;)
    {
        uint32_t c = port_enter_critical();
        if (s->count > 0u)
        {
            s->count--;
            port_exit_critical(c);
            return OS_OK;
        }
        uint32_t left = time_left(timeout, start);
        if (left == 0u)
        {
            port_exit_critical(c);
            return OS_TIMEOUT;
        }
        os_sched_block(&s->waiters, left);
        port_exit_critical(c);           /* ← śpimy tutaj */

        if (os_current_tcb->wait_result == OS_TIMEOUT)
            return OS_TIMEOUT;
    }
}

void os_sem_give(os_sem_t *s)
{
    uint32_t c = port_enter_critical();
    s->count++;
    os_sched_wake_one(&s->waiters);
    port_exit_critical(c);
}

/* ---- Mutex ------------------------------------------------------------ */

void os_mutex_init(os_mutex_t *m)
{
    m->owner = NULL;
    m->next_held = NULL;
    m->waiters.head = NULL;
}

/* Dziedziczenie priorytetu: domyślnie z os_config.h, przełączane w biegu
 * (docs/08: przełącznik w Ustawieniach pokazuje inwersję na żywo). */
static volatile bool inheritance = OS_MUTEX_PRIO_INHERITANCE;

void os_mutex_set_inheritance(bool on)
{
    inheritance = on;
}

bool os_mutex_inheritance(void)
{
    return inheritance;
}

/* Priorytet, jaki powinien mieć właściciel: własny (base_prio) albo wyższy —
 * najważniejszego zadania czekającego na którykolwiek z jego mutexów.
 * Bez dziedziczenia zawsze własny. */
static uint8_t inherited_prio(const tcb_t *owner)
{
    uint8_t p = owner->base_prio;
    if (!inheritance)
        return p;
    for (const os_mutex_t *m = owner->held; m != NULL; m = m->next_held)
        if (m->waiters.head != NULL && m->waiters.head->prio > p)
            p = m->waiters.head->prio;   /* kolejka posortowana: głowa = najważniejszy */
    return p;
}

int os_mutex_lock(os_mutex_t *m, uint32_t timeout)
{
    if (port_in_isr())
        return OS_ERROR;

    tcb_t *self = os_current_tcb;
    uint32_t start = os_ticks();
    for (;;)
    {
        uint32_t c = port_enter_critical();
        if (m->owner == NULL)
        {
            m->owner = self;
            m->next_held = self->held;   /* dopisz do mutexów trzymanych przez zadanie */
            self->held = m;
            port_exit_critical(c);
            return OS_OK;
        }
        if (m->owner == self)
        {
            port_exit_critical(c);
            return OS_ERROR;             /* drugi lock w tym samym zadaniu = zakleszczenie */
        }
        uint32_t left = time_left(timeout, start);
        if (left == 0u)
        {
            port_exit_critical(c);
            return OS_TIMEOUT;
        }

        os_sched_block(&m->waiters, left);
        /* Dziedziczenie: właściciel dostaje nasz priorytet, żeby żadne zadanie
         * o priorytecie pośrednim nie mogło go wywłaszczyć, zanim odda mutex. */
        if (inheritance && m->owner->prio < self->prio)
            os_sched_set_prio(m->owner, self->prio);
        port_exit_critical(c);           /* ← śpimy tutaj */

        if (self->wait_result == OS_TIMEOUT)
        {
            /* Zrezygnowaliśmy — właściciel nie musi już mieć naszego priorytetu. */
            c = port_enter_critical();
            if (m->owner != NULL)
                os_sched_set_prio(m->owner, inherited_prio(m->owner));
            port_exit_critical(c);
            return OS_TIMEOUT;
        }
    }
}

int os_mutex_unlock(os_mutex_t *m)
{
    if (port_in_isr())
        return OS_ERROR;

    tcb_t *self = os_current_tcb;
    uint32_t c = port_enter_critical();
    if (m->owner != self)
    {
        port_exit_critical(c);
        return OS_ERROR;                 /* odblokować może tylko właściciel */
    }

    os_mutex_t **pp = &self->held;       /* wypnij z listy trzymanych mutexów */
    while (*pp != m)
        pp = &(*pp)->next_held;
    *pp = m->next_held;
    m->next_held = NULL;
    m->owner = NULL;

    os_sched_wake_one(&m->waiters);
    /* Oddaj odziedziczony priorytet (zostaje wyższy, jeśli ktoś czeka na
     * inny mutex, który dalej trzymamy). Obudzone zadanie ma teraz wyższy
     * priorytet od nas, więc PendSV przełączy na nie zaraz po sekcji krytycznej.
     * Wołamy to także przy wyłączonym dziedziczeniu: ktoś mógł je wyłączyć,
     * kiedy już mieliśmy podniesiony priorytet. */
    os_sched_set_prio(self, inherited_prio(self));
    port_exit_critical(c);
    return OS_OK;
}

/* Tutaj, a nie w task.c: nowy bieżący priorytet zależy od mutexów, które
 * zadanie trzyma (dziedziczenie nadal działa po zmianie bazowego). */
int os_task_set_prio(tcb_t *t, uint8_t prio)
{
    if (t == NULL || prio == 0u || prio >= OS_MAX_PRIORITIES || t == os_idle_task())
        return OS_ERROR;                 /* priorytet 0 należy tylko do idle */
    uint32_t c = port_enter_critical();
    if (t->state == OS_TASK_EXITED)
    {
        port_exit_critical(c);
        return OS_ERROR;
    }
    t->base_prio = prio;
    os_sched_set_prio(t, inherited_prio(t));
    port_exit_critical(c);
    return OS_OK;
}

/* ---- Kolejka ---------------------------------------------------------- */

void os_queue_init(os_queue_t *q, void *buf, uint32_t item_size, uint32_t capacity)
{
    q->buf          = buf;
    q->item_size    = item_size;
    q->capacity     = capacity;
    q->count        = 0;
    q->read_idx     = 0;
    q->write_idx    = 0;
    q->readers.head = NULL;
    q->writers.head = NULL;
}

/* W sekcji krytycznej, gdy jest miejsce: skopiuj element na koniec bufora. */
static void queue_put(os_queue_t *q, const void *item)
{
    memcpy(q->buf + q->write_idx * q->item_size, item, q->item_size);
    q->write_idx = (q->write_idx + 1u) % q->capacity;   /* bufor kołowy */
    q->count++;
    os_sched_wake_one(&q->readers);
}

int os_queue_send(os_queue_t *q, const void *item, uint32_t timeout)
{
    if (port_in_isr())
        return OS_ERROR;                 /* z przerwania: os_queue_send_isr */

    uint32_t start = os_ticks();
    for (;;)
    {
        uint32_t c = port_enter_critical();
        if (q->count < q->capacity)
        {
            queue_put(q, item);
            port_exit_critical(c);
            return OS_OK;
        }
        uint32_t left = time_left(timeout, start);
        if (left == 0u)
        {
            port_exit_critical(c);
            return OS_TIMEOUT;
        }
        os_sched_block(&q->writers, left);   /* pełna — czekaj na miejsce */
        port_exit_critical(c);

        if (os_current_tcb->wait_result == OS_TIMEOUT)
            return OS_TIMEOUT;
    }
}

int os_queue_send_isr(os_queue_t *q, const void *item)
{
    uint32_t c = port_enter_critical();
    if (q->count >= q->capacity)
    {
        port_exit_critical(c);
        return OS_TIMEOUT;               /* pełna: przerwanie nie może czekać, element przepada */
    }
    queue_put(q, item);
    port_exit_critical(c);
    return OS_OK;
}

int os_queue_receive(os_queue_t *q, void *item, uint32_t timeout)
{
    if (port_in_isr())
        return OS_ERROR;

    uint32_t start = os_ticks();
    for (;;)
    {
        uint32_t c = port_enter_critical();
        if (q->count > 0u)
        {
            memcpy(item, q->buf + q->read_idx * q->item_size, q->item_size);
            q->read_idx = (q->read_idx + 1u) % q->capacity;
            q->count--;
            os_sched_wake_one(&q->writers);  /* zwolniło się miejsce */
            port_exit_critical(c);
            return OS_OK;
        }
        uint32_t left = time_left(timeout, start);
        if (left == 0u)
        {
            port_exit_critical(c);
            return OS_TIMEOUT;
        }
        os_sched_block(&q->readers, left);   /* pusta — czekaj na dane */
        port_exit_critical(c);

        if (os_current_tcb->wait_result == OS_TIMEOUT)
            return OS_TIMEOUT;
    }
}
