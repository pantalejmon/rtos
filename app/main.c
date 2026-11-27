/*
 * main.c — etap 2: przełączanie kontekstu, round-robin z wywłaszczaniem (docs/03).
 *
 * Cztery zadania na jednym pierścieniu:
 *   led       — miga LD1; czeka aktywnie (kręci się w pętli), bo os_delay() będzie w etapie 3
 *   licznik A ┐ ta sama funkcja, dwa zadania: każde ma własny stos i własny argument.
 *   licznik B ┘ Pętla bez końca, nigdy nie oddaje procesora — jeśli oba liczniki
 *               rosną, to znaczy, że SysTick + PendSV naprawdę wywłaszczają zadania
 *   raport    — co sekundę wypisuje statystyki; czekając, oddaje procesor (os_yield)
 *
 * Wszystko, co wypisuje printf, trafia też na ekran (lcd_console.c, docs/03a).
 *
 * Tylko zadanie raport woła printf. newlib nie jest bezpieczny dla wielu zadań:
 * dwa printf-y przerwane w połowie potrafią zepsuć wspólny bufor stdout.
 * Mutex na konsolę dojdzie w etapie 4.
 */
#include <stdio.h>

#include "bsp.h"
#include "lcd_console.h"
#include "os.h"
#include "port.h"

#define SMALL_STACK_WORDS   256u        /* 1 KB */
#define REPORT_STACK_WORDS  512u        /* 2 KB: printf z newlib-nano potrzebuje kilkuset bajtów */
#define REPORT_PERIOD_MS    1000u
#define STACKS_EVERY        5u          /* tabela stosów co 5 raportów */

static tcb_t led_tcb, count_a_tcb, count_b_tcb, report_tcb;

static uint32_t led_stack[SMALL_STACK_WORDS] OS_STACK_ALIGN;
static uint32_t count_a_stack[SMALL_STACK_WORDS] OS_STACK_ALIGN;
static uint32_t count_b_stack[SMALL_STACK_WORDS] OS_STACK_ALIGN;
static uint32_t report_stack[REPORT_STACK_WORDS] OS_STACK_ALIGN;

static volatile uint32_t counter_a, counter_b;

static tcb_t *const all_tasks[] = { &led_tcb, &count_a_tcb, &count_b_tcb, &report_tcb };
#define N_TASKS (sizeof all_tasks / sizeof all_tasks[0])

/* Aktywne czekanie. Zadanie zużywa swój kwant na kręcenie się w pętli, ale nie
 * blokuje reszty systemu — po OS_TIME_SLICE_TICKS SysTick i tak je wywłaszczy. */
static void busy_wait(uint32_t ticks)
{
    uint32_t start = os_ticks();
    while (os_ticks() - start < ticks)
    {
    }
}

static void led_task(void *arg)
{
    (void)arg;
    for (;;)
    {
        bsp_led_toggle();
        busy_wait(500);
    }
}

static void counter_task(void *arg)
{
    volatile uint32_t *counter = arg;    /* każde zadanie dostaje wskaźnik na swój licznik */
    for (;;)
        (*counter)++;
}

static void print_stacks(void)
{
    printf("  %-10s %-9s %10s\n", "zadanie", "stos [B]", "uruchomien");
    for (unsigned i = 0; i < N_TASKS; i++)
    {
        const tcb_t *t = all_tasks[i];
        uint32_t used = t->stack_words - os_task_stack_unused(t);
        printf("  %-10s %4lu/%-4lu %10lu\n", t->name,
               (unsigned long)(used * 4u), (unsigned long)(t->stack_words * 4u),
               (unsigned long)t->run_count);
    }
}

static void report_task(void *arg)
{
    (void)arg;
    uint32_t prev_a = 0, prev_b = 0, prev_sw = 0, n = 0;
    uint32_t next = os_ticks() + REPORT_PERIOD_MS;

    for (;;)
    {
        /* Czekanie z oddawaniem procesora: zadanie dostaje CPU raz na obieg
         * pierścienia, sprawdza czas i od razu ustępuje. */
        while ((int32_t)(os_ticks() - next) < 0)
            os_yield();
        next += REPORT_PERIOD_MS;

        uint32_t a = counter_a, b = counter_b, sw = os_context_switches();
        printf("[%6lu ms] licznik A: +%lu  licznik B: +%lu  przelaczen: +%lu\n",
               (unsigned long)os_ticks(),
               (unsigned long)(a - prev_a), (unsigned long)(b - prev_b),
               (unsigned long)(sw - prev_sw));
        prev_a = a;
        prev_b = b;
        prev_sw = sw;

        if (++n % STACKS_EVERY == 0)
            print_stacks();
    }
}

int main(void)
{
    bsp_init();
    bool lcd = lcd_console_init();      /* od teraz printf pisze też na ekran */
    port_init(bsp_core_clock_hz(), OS_TICK_HZ);

    printf("\n=== rtos - etap 2: przelaczanie kontekstu (round-robin) ===\n");
    printf("plytka: %s, rdzen: %lu MHz, tick: %u Hz, kwant: %u ms\n",
           bsp_board_name(), (unsigned long)(bsp_core_clock_hz() / 1000000u),
           OS_TICK_HZ, OS_TIME_SLICE_TICKS * 1000u / OS_TICK_HZ);
    printf("ekran: %s\n", lcd ? "konsola LCD 80x24" : "brak");

    os_task_create(&led_tcb,     "led",       led_task,     NULL,               1, led_stack,     SMALL_STACK_WORDS);
    os_task_create(&count_a_tcb, "licznik A", counter_task, (void *)&counter_a, 1, count_a_stack, SMALL_STACK_WORDS);
    os_task_create(&count_b_tcb, "licznik B", counter_task, (void *)&counter_b, 1, count_b_stack, SMALL_STACK_WORDS);
    os_task_create(&report_tcb,  "raport",    report_task,  NULL,               1, report_stack,  REPORT_STACK_WORDS);

    os_start();                          /* nie wraca */
}
