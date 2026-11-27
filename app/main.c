/*
 * main.c — etap 3: scheduler priorytetowy, os_delay, zadanie idle (docs/04).
 *
 * Zadania (większy priorytet = ważniejsze):
 *   top         3  co sekundę (os_delay_until) rysuje tabelę zadań: UART + ekran
 *   led         2  miga LD1: os_delay(500) — śpi, nie kręci się w pętli jak w etapie 2
 *   obciazenie  1  udaje ciężką pracę: 200 ms liczenia, 300 ms snu (~40% CPU)
 *   idle        0  tworzy je jądro; działa, gdy nic innego nie jest gotowe (WFI)
 *
 * Co pokazuje tabela:
 *   - obciazenie liczy aktywnie przez 200 ms, a mimo to led i top budzą się
 *     punktualnie — mają wyższy priorytet, więc je wywłaszczają,
 *   - CPU idle ≈ 60% to czas, w którym rdzeń śpi w WFI,
 *   - spoznienie top = 0 ms: zadanie budzi się dokładnie w swoim ticku
 *     (w etapie 2 raport „pływał” o ~30 ms).
 *
 * Tylko zadanie top woła printf (newlib nie jest bezpieczny dla wielu zadań —
 * mutex w etapie 4). printf trafia też na ekran (lcd_console.c, docs/03a).
 */
#include <stdio.h>

#include "bsp.h"
#include "lcd_console.h"
#include "os.h"
#include "port.h"                       /* port_init — jedyna funkcja portu, której używa aplikacja */

#define SMALL_STACK_WORDS   256u        /* 1 KB */
#define TOP_STACK_WORDS     512u        /* 2 KB: printf z newlib-nano potrzebuje kilkuset bajtów */

#define PRIO_TOP            3u
#define PRIO_LED            2u
#define PRIO_LOAD           1u

static tcb_t top_tcb, led_tcb, load_tcb;

static uint32_t top_stack[TOP_STACK_WORDS] OS_STACK_ALIGN;
static uint32_t led_stack[SMALL_STACK_WORDS] OS_STACK_ALIGN;
static uint32_t load_stack[SMALL_STACK_WORDS] OS_STACK_ALIGN;

static void led_task(void *arg)
{
    (void)arg;
    for (;;)
    {
        bsp_led_toggle();
        os_delay(500);                  /* śpi: procesor dostają inne zadania albo idle */
    }
}

static void load_task(void *arg)
{
    (void)arg;
    for (;;)
    {
        /* „Praca”: aktywne liczenie przez 200 ms. Zadania o wyższym priorytecie
         * i tak je wywłaszczają, gdy tylko się obudzą. */
        uint32_t start = os_ticks();
        while (os_ticks() - start < 200)
        {
        }
        os_delay(300);
    }
}

static const char *state_name(uint8_t state)
{
    switch (state)
    {
    case OS_TASK_READY:   return "gotowe";
    case OS_TASK_RUNNING: return "dziala";
    case OS_TASK_BLOCKED: return "czeka";
    case OS_TASK_EXITED:  return "koniec";
    default:              return "?";
    }
}

static void top_task(void *arg)
{
    (void)arg;
    const tcb_t *tasks[] = { &top_tcb, &led_tcb, &load_tcb, os_idle_task() };
    enum { N = sizeof tasks / sizeof tasks[0] };

    uint32_t prev_cycles[N];
    uint32_t prev_total = os_cycles();
    uint32_t prev_sw = os_context_switches();
    uint32_t wake = os_ticks();

    for (unsigned i = 0; i < N; i++)
        prev_cycles[i] = tasks[i]->run_cycles;

    for (;;)
    {
        os_delay_until(&wake, 1000);
        uint32_t late  = os_ticks() - wake;          /* o ile ticków później, niż miało być */
        uint32_t total = os_cycles() - prev_total;   /* cykle rdzenia w ostatniej sekundzie */
        uint32_t sw    = os_context_switches();
        prev_total += total;

        lcd_console_home();                          /* ekran: tabela w miejscu, bez przewijania */
        printf("\n=== rtos - etap 3: scheduler priorytetowy ===   t = %lu s\n",
               (unsigned long)(os_ticks() / 1000u));
        printf("%-11s %4s  %-6s %7s  %-9s %10s\n",
               "zadanie", "prio", "stan", "CPU", "stos [B]", "uruchomien");

        for (unsigned i = 0; i < N; i++)
        {
            const tcb_t *t = tasks[i];
            uint32_t cyc = t->run_cycles - prev_cycles[i];
            prev_cycles[i] = t->run_cycles;
            uint32_t used = (t->stack_words - os_task_stack_unused(t)) * 4u;

            printf("%-11s %4u  %-6s ", t->name, t->prio, state_name(t->state));
            if (total != 0)
            {
                uint32_t permille = (uint32_t)((uint64_t)cyc * 1000u / total);
                printf("%4lu.%lu%%", (unsigned long)(permille / 10u), (unsigned long)(permille % 10u));
            }
            else
            {
                printf("%7s", "-");                  /* QEMU: brak licznika cykli */
            }
            printf("  %4lu/%-4lu %10lu\n", (unsigned long)used,
                   (unsigned long)(t->stack_words * 4u), (unsigned long)t->run_count);
        }

        printf("przelaczen/s: %lu   spoznienie top: %lu ms\n",
               (unsigned long)(sw - prev_sw), (unsigned long)late);
        prev_sw = sw;
        lcd_console_clear_below();
    }
}

int main(void)
{
    bsp_init();
    bool lcd = lcd_console_init();      /* od teraz printf pisze też na ekran */
    port_init(bsp_core_clock_hz(), OS_TICK_HZ);

    printf("\n=== rtos - etap 3: scheduler priorytetowy ===\n");
    printf("plytka: %s, rdzen: %lu MHz, tick: %u Hz, kwant: %u ms\n",
           bsp_board_name(), (unsigned long)(bsp_core_clock_hz() / 1000000u),
           OS_TICK_HZ, OS_TIME_SLICE_TICKS * 1000u / OS_TICK_HZ);
    printf("ekran: %s\n", lcd ? "konsola LCD 80x24" : "brak");

    os_task_create(&top_tcb,  "top",        top_task,  NULL, PRIO_TOP,  top_stack,  TOP_STACK_WORDS);
    os_task_create(&led_tcb,  "led",        led_task,  NULL, PRIO_LED,  led_stack,  SMALL_STACK_WORDS);
    os_task_create(&load_tcb, "obciazenie", load_task, NULL, PRIO_LOAD, load_stack, SMALL_STACK_WORDS);

    os_start();                          /* nie wraca */
}
