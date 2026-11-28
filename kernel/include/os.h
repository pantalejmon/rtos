/*
 * os.h — publiczne API jądra.
 *
 * Etap 1 (bare-metal start) — zaimplementowane:
 *   os_tick_isr(), os_ticks()
 * Etap 2 (przełączanie kontekstu, round-robin) — zaimplementowane:
 *   tcb_t, os_task_create(), os_start(), os_yield(), statystyki
 * Etap 3 (scheduler priorytetowy) — zaimplementowane:
 *   priorytety, os_delay(), os_delay_until(), zadanie idle, pomiar CPU
 * Etap 4 (synchronizacja) — zaimplementowane:
 *   semafory, mutexy z dziedziczeniem priorytetu, kolejki, limity czasu
 *
 * Kolejne etapy dopisują resztę. Docelowe API (z docs/01-od-petli-do-rtosa.md)
 * jest niżej w komentarzu, żeby było widać, dokąd zmierzamy — odkomentowuj
 * deklaracje w miarę implementacji, wtedy kompilator pilnuje zgodności.
 */
#ifndef OS_H
#define OS_H

#include <stdbool.h>
#include <stdint.h>

#include "os_config.h"

/* Wyniki funkcji, które mogą czekać. */
#define OS_OK            0
#define OS_TIMEOUT      (-1)     /* minął limit czasu (albo timeout = 0 i zasób zajęty) */
#define OS_ERROR        (-2)     /* złe użycie: np. mutex z przerwania, unlock nie przez właściciela */

#define OS_WAIT_FOREVER  0xFFFFFFFFu   /* timeout: czekaj bez limitu */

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
    OS_TASK_BLOCKED,        /* czeka: na czas (os_delay) albo na obiekt (semafor, mutex, kolejka) */
    OS_TASK_EXITED,         /* funkcja zadania wróciła — zadanie wypadło z planowania */
} os_task_state_t;

struct tcb;
struct os_mutex;

/* Kolejka zadań czekających na obiekt (semafor, mutex, kolejkę). Posortowana po
 * priorytecie: obiekt zawsze budzi najważniejsze czekające zadanie (docs/05). */
typedef struct os_waitq {
    struct tcb *head;
} os_waitq_t;

/*
 * TCB (Task Control Block) — wszystko, co jądro wie o zadaniu (docs/03 rozdz. 2, docs/04, docs/05).
 * Aplikacja przydziela TCB i stos statycznie i przekazuje je do os_task_create();
 * jądro nie używa malloc.
 */
typedef struct tcb {
    uint32_t     *sp;           /* zapisany wskaźnik stosu — MUSI być pierwszym polem,
                                 * bo PendSV (context_switch.S) czyta go spod [tcb + 0] */
    struct tcb   *next;         /* następne w kolejce gotowych swojego priorytetu
                                 * albo w kolejce czekających na obiekt (wait_q) */
    struct tcb   *sleep_next;   /* następne na liście śpiących (os_delay, limit czasu) */
    const char   *name;         /* do raportów i debuggera */
    uint8_t       prio;         /* bieżący: 0 .. OS_MAX_PRIORITIES-1, większy = ważniejszy; 0 ma idle */
    uint8_t       base_prio;    /* nadany przy tworzeniu; prio bywa wyższy przez dziedziczenie */
    uint8_t       state;        /* os_task_state_t */
    uint8_t       sleeping;     /* 1 = jest na liście śpiących */
    int8_t        wait_result;  /* po obudzeniu: OS_OK albo OS_TIMEOUT */
    os_waitq_t   *wait_q;       /* na czym czeka (NULL = tylko na czas albo wcale) */
    struct os_mutex *held;      /* mutexy, które zadanie trzyma (lista przez next_held) */
    uint32_t      wake_tick;    /* śpiące: tick, w którym zadanie ma się obudzić */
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

/* true = scheduler działa (po os_start). Przed nim nie ma czego uśpić, więc
 * sterowniki pracują wtedy bez czekania na semaforach (docs/06). */
bool os_is_running(void);

/* Oddaj procesor następnemu gotowemu zadaniu o TYM SAMYM priorytecie.
 * Zadaniom o niższym priorytecie nic nie oddaje — do tego służy os_delay(). */
void os_yield(void);

/* Uśpij bieżące zadanie na `ticks` ticków (1 tick = 1/OS_TICK_HZ s). Zadanie
 * nie zużywa w tym czasie procesora. os_delay(0) działa jak os_yield().
 * Tylko z zadania — z przerwania nic nie robi. */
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

/* ---- Zapis przełączeń („oscyloskop zadań”, docs/08) --------------------- */

/* Jedno zdarzenie: od chwili `cycles` (licznik cykli rdzenia, port_cycles)
 * procesor ma zadanie `task`. Następne zdarzenie kończy ten odcinek. */
typedef struct {
    uint32_t     cycles;
    const tcb_t *task;
} os_trace_ev_t;

/* Zaczyna zapis do bufora aplikacji (n zdarzeń). Pierwsze zdarzenie = zadanie
 * bieżące. Zapis kończy się sam, gdy bufor się zapełni, albo przez
 * os_trace_stop(). Koszt w PendSV: kilka instrukcji na przełączenie. */
void os_trace_start(os_trace_ev_t *buf, uint32_t n);
/* Kończy zapis (dopisuje zdarzenie „koniec” z task = NULL, jeśli jest miejsce).
 * Zwraca liczbę zapisanych zdarzeń. */
uint32_t os_trace_stop(void);

/* ---- Tylko dla portu (port/cortex-m7) ---------------------------------- */

/* Bieżące zadanie. PendSV zapisuje i odczytuje os_current_tcb->sp. */
extern tcb_t *volatile os_current_tcb;

/* Wybiera następne zadanie (ustawia os_current_tcb). Woła PendSV_Handler
 * przy zamaskowanych przerwaniach. */
void os_pick_next(void);

/* ---- Etap 4: synchronizacja (docs/05) ---------------------------------- */
/*
 * Zasady:
 *   - timeout w tickach: 0 = nie czekaj (spróbuj i wróć), OS_WAIT_FOREVER = bez limitu,
 *   - funkcje, które mogą czekać, wołamy TYLKO z zadań (z przerwania → OS_ERROR),
 *   - z przerwania wolno: os_sem_give, os_queue_send_isr — i tylko z przerwań
 *     o priorytecie >= PORT_MAX_SYSCALL_PRIO (port.h).
 * Struktury są jawne, żeby dało się je tworzyć statycznie, ale pola zmienia
 * tylko jądro.
 */

/* Semafor zliczający: „coś się wydarzyło N razy” / „jest N wolnych zasobów”. */
typedef struct os_sem {
    uint32_t   count;
    os_waitq_t waiters;
} os_sem_t;

void os_sem_init(os_sem_t *s, uint32_t initial);
int  os_sem_take(os_sem_t *s, uint32_t timeout);   /* count > 0 → count--, inaczej czekaj */
void os_sem_give(os_sem_t *s);                     /* count++ i obudź czekającego; także z przerwania */

/* Mutex: wyłączny dostęp do zasobu. Ma właściciela — odblokować może tylko on.
 * Nie jest rekurencyjny (drugi lock w tym samym zadaniu → OS_ERROR).
 * Dziedziczenie priorytetu: OS_MUTEX_PRIO_INHERITANCE w os_config.h. */
typedef struct os_mutex {
    struct tcb      *owner;     /* NULL = wolny */
    struct os_mutex *next_held; /* następny mutex trzymany przez tego samego właściciela */
    os_waitq_t       waiters;
} os_mutex_t;

void os_mutex_init(os_mutex_t *m);
int  os_mutex_lock(os_mutex_t *m, uint32_t timeout);   /* NIGDY z przerwania */
int  os_mutex_unlock(os_mutex_t *m);

/* Dziedziczenie priorytetu w biegu (docs/08). Domyślnie OS_MUTEX_PRIO_INHERITANCE.
 * Po wyłączeniu zadanie, które już ma podniesiony priorytet, odda go przy unlock. */
void os_mutex_set_inheritance(bool on);
bool os_mutex_inheritance(void);

/* Zmienia priorytet bazowy zadania w biegu (1 .. OS_MAX_PRIORITIES-1).
 * Zadanie trzymające mutex może nadal dziedziczyć wyższy. OS_ERROR = zły
 * priorytet, idle albo zadanie zakończone. Z zadania, nie z przerwania. */
int os_task_set_prio(tcb_t *t, uint8_t prio);

/* Kolejka: przekazywanie danych (kopii elementów o stałym rozmiarze) między
 * zadaniami albo z przerwania do zadania. Bufor dostarcza wołający. */
typedef struct os_queue {
    uint8_t   *buf;             /* capacity × item_size bajtów */
    uint32_t   item_size;
    uint32_t   capacity;
    uint32_t   count;           /* ile elementów jest w kolejce */
    uint32_t   read_idx;        /* skąd czytać następny element */
    uint32_t   write_idx;       /* gdzie zapisać następny element */
    os_waitq_t readers;         /* czekają, bo kolejka pusta */
    os_waitq_t writers;         /* czekają, bo kolejka pełna */
} os_queue_t;

void os_queue_init(os_queue_t *q, void *buf, uint32_t item_size, uint32_t capacity);
int  os_queue_send(os_queue_t *q, const void *item, uint32_t timeout);
int  os_queue_send_isr(os_queue_t *q, const void *item);   /* nie czeka: pełna → OS_TIMEOUT */
int  os_queue_receive(os_queue_t *q, void *item, uint32_t timeout);

#endif /* OS_H */
