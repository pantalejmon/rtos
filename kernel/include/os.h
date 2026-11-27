/*
 * os.h — publiczne API jądra.
 *
 * Etap 1 (bare-metal start) — zaimplementowane:
 *   os_tick_isr(), os_ticks()
 * Etap 2 (przełączanie kontekstu, round-robin) — zaimplementowane:
 *   tcb_t, os_task_create(), os_start(), os_yield(), statystyki
 * Etap 3 (scheduler priorytetowy) — zaimplementowane:
 *   priorytety, os_delay(), os_delay_until(), zadanie idle, pomiar CPU
 *
 * Kolejne etapy dopisują resztę. Docelowe API (z docs/01-od-petli-do-rtosa.md)
 * jest niżej w komentarzu, żeby było widać, dokąd zmierzamy — odkomentowuj
 * deklaracje w miarę implementacji, wtedy kompilator pilnuje zgodności.
 */
#ifndef OS_H
#define OS_H

#include <stdint.h>

#include "os_config.h"

/* ---- Etap 1: czas ------------------------------------------------------ */

/* Wołane z SysTick_Handler co 1/OS_TICK_HZ s. Tylko dla portu. */
void os_tick_isr(void);

/* Liczba ticków od startu. Przepełnia się po ~49 dniach — porównuj różnicą:
 *   if (os_ticks() - start >= timeout) ...   (działa też przez przepełnienie) */
uint32_t os_ticks(void);

/* ---- Etap 2–3: zadania i scheduler ------------------------------------- */

typedef void (*os_task_fn)(void *arg);

typedef enum {
    OS_TASK_READY,          /* gotowe, czeka na procesor */
    OS_TASK_RUNNING,        /* wykonuje się teraz (zawsze dokładnie jedno) */
    OS_TASK_BLOCKED,        /* śpi w os_delay() — nie bierze udziału w wyborze */
    OS_TASK_EXITED,         /* funkcja zadania wróciła — zadanie wypadło z planowania */
} os_task_state_t;

/*
 * TCB (Task Control Block) — wszystko, co jądro wie o zadaniu (docs/03 rozdz. 2, docs/04).
 * Aplikacja przydziela TCB i stos statycznie i przekazuje je do os_task_create();
 * jądro nie używa malloc.
 */
typedef struct tcb {
    uint32_t     *sp;           /* zapisany wskaźnik stosu — MUSI być pierwszym polem,
                                 * bo PendSV (context_switch.S) czyta go spod [tcb + 0] */
    struct tcb   *next;         /* następne na liście, na której zadanie akurat jest:
                                 * gotowych swojego priorytetu albo śpiących */
    const char   *name;         /* do raportów i debuggera */
    uint8_t       prio;         /* 0 .. OS_MAX_PRIORITIES-1, większy = ważniejszy; 0 ma idle */
    uint8_t       state;        /* os_task_state_t */
    uint32_t      wake_tick;    /* BLOCKED: tick, w którym zadanie ma się obudzić */
    uint32_t     *stack_base;   /* najniższy adres stosu — tu dochodzi przepełnienie */
    uint32_t      stack_words;  /* rozmiar stosu w słowach 32-bitowych */
    uint32_t      run_count;    /* ile razy zadanie dostało procesor */
    uint32_t      run_cycles;   /* cykle rdzenia spędzone w zadaniu (licznik się przekręca:
                                 * licz różnice, np. co sekundę) */
} tcb_t;

/* Stos zadania musi być wyrównany do 8 bajtów (wymóg AAPCS i ramki wyjątku):
 *   static uint32_t led_stack[256] OS_STACK_ALIGN; */
#define OS_STACK_ALIGN __attribute__((aligned(8)))

/* Tworzy zadanie w stanie Ready. Zwraca 0 albo -1 przy złych argumentach
 * (stos mniejszy niż OS_MIN_STACK_WORDS, prio >= OS_MAX_PRIORITIES). Wolno wołać
 * przed os_start() i z działającego zadania. Priorytet 0 ma zadanie idle —
 * zadania aplikacji powinny mieć 1 i więcej. */
int os_task_create(tcb_t *tcb, const char *name, os_task_fn fn, void *arg,
                   uint8_t prio, uint32_t *stack, uint32_t stack_words);

/* Tworzy zadanie idle i uruchamia gotowe zadanie o najwyższym priorytecie.
 * Nie wraca — od tej chwili rządzi scheduler, a stos main() zostaje oddany
 * przerwaniom. */
void os_start(void) __attribute__((noreturn));

/* Oddaj procesor następnemu gotowemu zadaniu o TYM SAMYM priorytecie.
 * Zadaniom o niższym priorytecie nic nie oddaje — do tego służy os_delay(). */
void os_yield(void);

/* Uśpij bieżące zadanie na `ticks` ticków (1 tick = 1/OS_TICK_HZ s). Zadanie
 * nie zużywa w tym czasie procesora. os_delay(0) działa jak os_yield().
 * Tylko z zadania — nigdy z przerwania. */
void os_delay(uint32_t ticks);

/* Uśpij do *prev_wake + period, potem *prev_wake += period. Dla zadań
 * okresowych: okres nie „pływa” o czas wykonania pętli, jak przy os_delay().
 *   uint32_t t = os_ticks();
 *   for (;;) { os_delay_until(&t, 1000); praca(); } */
void os_delay_until(uint32_t *prev_wake, uint32_t period);

/* Ile słów stosu zadanie nigdy nie użyło (od dołu stosu, wzór OS_STACK_FILL).
 * 0 = stos był w całości zajęty, czyli prawie na pewno przepełniony. */
uint32_t os_task_stack_unused(const tcb_t *tcb);

/* Liczba przełączeń kontekstu od startu (tylko faktyczne zmiany zadania). */
uint32_t os_context_switches(void);

/* Licznik cykli rdzenia (do liczenia obciążenia z run_cycles). W QEMU zawsze 0. */
uint32_t os_cycles(void);

/* TCB zadania idle (do raportów: jego udział w CPU = czas bezczynności). */
const tcb_t *os_idle_task(void);

/* ---- Tylko dla portu (port/cortex-m7) ---------------------------------- */

/* Bieżące zadanie. PendSV zapisuje i odczytuje os_current_tcb->sp. */
extern tcb_t *volatile os_current_tcb;

/* Wybiera następne zadanie (ustawia os_current_tcb). Woła PendSV_Handler
 * przy zamaskowanych przerwaniach. */
void os_pick_next(void);

/* ---- Etap 4–5: plan API ------------------------------------------------ */
#if 0
#define OS_WAIT_FOREVER 0xFFFFFFFFu

/* Etap 4: synchronizacja */
typedef struct os_sem   os_sem_t;
typedef struct os_mutex os_mutex_t;           /* z dziedziczeniem priorytetu */
typedef struct os_queue os_queue_t;

void os_sem_init(os_sem_t *s, uint32_t initial);
int  os_sem_take(os_sem_t *s, uint32_t timeout);
void os_sem_give(os_sem_t *s);                /* wolno wołać z przerwania */

void os_mutex_init(os_mutex_t *m);
int  os_mutex_lock(os_mutex_t *m, uint32_t timeout);   /* NIGDY z przerwania */
void os_mutex_unlock(os_mutex_t *m);

void os_queue_init(os_queue_t *q, void *buf, uint32_t item_size, uint32_t capacity);
int  os_queue_send(os_queue_t *q, const void *item, uint32_t timeout);
int  os_queue_send_isr(os_queue_t *q, const void *item);   /* nie blokuje */
int  os_queue_receive(os_queue_t *q, void *item, uint32_t timeout);
#endif

#endif /* OS_H */
