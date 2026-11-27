/*
 * main.c — etap 4: synchronizacja (docs/05).
 *
 * Zadania (większy priorytet = ważniejsze):
 *   top       6  co sekundę zbiera statystyki i rysuje pulpit na ekranie
 *   wysoki    5  ┐ inwersja priorytetów: niski bierze mutex `zasob`, wysoki chce
 *   sredni    3  │ go chwilę później, a sredni w tym czasie liczy 200 ms. Pulpit
 *   niski     1  ┘ pokazuje, jak długo wysoki czekał — z dziedziczeniem i bez
 *   konsola   4  odbiera bajty z kolejki (wkłada je przerwanie UART), składa linie, komendy
 *   przycisk  4  czeka na semafor od przerwania przycisku B1
 *   led       2  miga LD1
 *   idle      0  (jądro)
 *
 * Obiekty synchronizacji:
 *   rx_queue    kolejka bajtów: przerwanie USART1 → zadanie konsola
 *   button_sem  semafor: przerwanie EXTI (przycisk) → zadanie przycisk
 *   con_mutex   mutex: UART (printf), ekran i migawka statystyk — jeden piszący naraz
 *   res_mutex   mutex: „wspólny zasób” w scenariuszu inwersji
 *
 * Ekran to pulpit (rysuje go tylko top), UART to konsola: wpisz `help`.
 */
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "bsp.h"
#include "lcd_console.h"
#include "os.h"
#include "port.h"

#define SMALL_STACK_WORDS   256u        /* 1 KB */
#define BIG_STACK_WORDS     512u        /* 2 KB: zadania z printf/snprintf */

#define PRIO_TOP            6u
#define PRIO_HIGH           5u
#define PRIO_CONSOLE        4u
#define PRIO_BUTTON         4u
#define PRIO_MID            3u
#define PRIO_LED            2u
#define PRIO_LOW            1u

/* Scenariusz inwersji: w każdej sekundzie, w ms od jej początku. */
#define INV_LOW_AT          500u        /* niski bierze mutex i trzyma go 50 ms */
#define INV_HIGH_AT         510u        /* wysoki chce ten sam mutex */
#define INV_MID_AT          520u        /* sredni liczy 200 ms, mutexu nie potrzebuje */
#define INV_LOW_HOLD_MS     50u
#define INV_MID_BUSY_MS     200u

/* ---- Zadania i obiekty ---------------------------------------------------- */

static tcb_t top_tcb, high_tcb, console_tcb, button_tcb, mid_tcb, led_tcb, low_tcb;

static uint32_t top_stack[BIG_STACK_WORDS] OS_STACK_ALIGN;
static uint32_t console_stack[BIG_STACK_WORDS] OS_STACK_ALIGN;
static uint32_t button_stack[BIG_STACK_WORDS] OS_STACK_ALIGN;
static uint32_t high_stack[SMALL_STACK_WORDS] OS_STACK_ALIGN;
static uint32_t mid_stack[SMALL_STACK_WORDS] OS_STACK_ALIGN;
static uint32_t led_stack[SMALL_STACK_WORDS] OS_STACK_ALIGN;
static uint32_t low_stack[SMALL_STACK_WORDS] OS_STACK_ALIGN;

static os_queue_t rx_queue;
static uint8_t    rx_buf[128];
static os_sem_t   button_sem;
static os_mutex_t con_mutex;
static os_mutex_t res_mutex;

/* Liczniki zdarzeń. Każdy zapisuje jedno zadanie (albo jedno przerwanie), a top
 * tylko czyta — 32-bitowy odczyt/zapis jest na Cortex-M atomowy. */
static volatile uint32_t rx_bytes, rx_dropped;
static volatile uint32_t button_presses, button_bounces;
static volatile uint32_t high_wait_last, high_wait_max;
static char last_line[48];              /* chroni con_mutex */

static void con_lock(void)   { os_mutex_lock(&con_mutex, OS_WAIT_FOREVER); }
static void con_unlock(void) { os_mutex_unlock(&con_mutex); }

/* Aktywne liczenie przez `ms` milisekund (udaje pracę; da się wywłaszczyć). */
static void busy_ms(uint32_t ms)
{
    uint32_t start = os_ticks();
    while (os_ticks() - start < ms)
    {
    }
}

/* ---- Przerwania (callbacki z BSP) ----------------------------------------- */

/* W przerwaniu USART1: bajt do kolejki, bez czekania. */
void bsp_console_rx_callback(uint8_t byte)
{
    if (os_queue_send_isr(&rx_queue, &byte) != OS_OK)
        rx_dropped++;                   /* kolejka pełna — zadanie konsola nie nadąża */
}

/* W przerwaniu EXTI: tylko sygnał, cała obsługa w zadaniu. */
void bsp_button_callback(void)
{
    os_sem_give(&button_sem);
}

/* ---- Statystyki i pulpit --------------------------------------------------- */

static tcb_t *const tasks[] = {
    &top_tcb, &high_tcb, &console_tcb, &button_tcb, &mid_tcb, &led_tcb, &low_tcb, NULL /* idle */
};
enum { N_TASKS = sizeof tasks / sizeof tasks[0] };

typedef struct {
    const char *name;
    uint8_t     prio;
    const char *state;
    uint32_t    permille;               /* udział w CPU w ostatniej sekundzie, ‰; UINT32_MAX = brak pomiaru */
    uint32_t    stack_used, stack_size, runs;
} row_t;

/* Migawka z ostatniej sekundy. Pisze ją top, czyta też konsola (komenda `top`). Chroni con_mutex. */
static row_t    snap[N_TASKS];
static uint32_t snap_time_s, snap_switches, snap_late;

static const char *state_name(const tcb_t *t)
{
    switch (t->state)
    {
    case OS_TASK_READY:   return "gotowe";
    case OS_TASK_RUNNING: return "dziala";
    case OS_TASK_BLOCKED: return t->wait_q != NULL ? "czeka" : "spi";   /* na obiekt / na czas */
    case OS_TASK_EXITED:  return "koniec";
    default:              return "?";
    }
}

typedef void (*out_fn)(const char *s);

static void out_uart(const char *s) { fputs(s, stdout); }
static void out_lcd(const char *s)  { lcd_console_write(s, strlen(s)); }

static void outf(out_fn out, const char *fmt, ...)
{
    char line[96];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    out(line);
}

/* Rysuje pulpit przez `out` — na ekran albo na UART. Wołać z con_mutex. */
static void render(out_fn out)
{
    outf(out, "=== rtos - etap 4: synchronizacja ===               t = %lu s\n",
         (unsigned long)snap_time_s);
    outf(out, "%-10s %4s  %-6s %7s  %-9s %10s\n",
         "zadanie", "prio", "stan", "CPU", "stos [B]", "uruchomien");
    for (unsigned i = 0; i < N_TASKS; i++)
    {
        const row_t *r = &snap[i];
        char cpu[24];
        if (r->permille == UINT32_MAX)
            snprintf(cpu, sizeof cpu, "-");          /* QEMU: brak licznika cykli */
        else
            snprintf(cpu, sizeof cpu, "%lu.%lu%%",
                     (unsigned long)(r->permille / 10u), (unsigned long)(r->permille % 10u));
        outf(out, "%-10s %4u  %-6s %7s  %4lu/%-4lu %10lu\n", r->name, r->prio, r->state, cpu,
             (unsigned long)r->stack_used, (unsigned long)r->stack_size, (unsigned long)r->runs);
    }
    outf(out, "przelaczen/s: %lu   spoznienie top: %lu ms\n",
         (unsigned long)snap_switches, (unsigned long)snap_late);
    outf(out, "\ninwersja priorytetow (dziedziczenie: %s)\n",
         OS_MUTEX_PRIO_INHERITANCE ? "wlaczone" : "WYLACZONE");
    outf(out, "  wysoki czekal na mutex: %lu ms (max %lu ms)\n",
         (unsigned long)high_wait_last, (unsigned long)high_wait_max);
    outf(out, "uart: odebrano %lu B, zgubione: kolejka %lu, sprzet %lu\n",
         (unsigned long)rx_bytes, (unsigned long)rx_dropped,
         (unsigned long)bsp_console_rx_overruns());
    outf(out, "  ostatnia linia: \"%s\"\n", last_line);
    outf(out, "przycisk: %lu nacisniec (drgania styku: %lu przerwan)\n",
         (unsigned long)button_presses, (unsigned long)button_bounces);
}

static void top_task(void *arg)
{
    (void)arg;
    uint32_t prev_cycles[N_TASKS];
    uint32_t prev_total = os_cycles();
    uint32_t prev_sw = os_context_switches();
    uint32_t wake = os_ticks();

    for (unsigned i = 0; i < N_TASKS; i++)
        prev_cycles[i] = (tasks[i] ? tasks[i] : os_idle_task())->run_cycles;

    for (;;)
    {
        os_delay_until(&wake, 1000);
        uint32_t late  = os_ticks() - wake;
        uint32_t total = os_cycles() - prev_total;
        uint32_t sw    = os_context_switches();
        prev_total += total;

        con_lock();
        for (unsigned i = 0; i < N_TASKS; i++)
        {
            const tcb_t *t = tasks[i] ? tasks[i] : os_idle_task();
            uint32_t cyc = t->run_cycles - prev_cycles[i];
            prev_cycles[i] = t->run_cycles;

            row_t *r = &snap[i];
            r->name       = t->name;
            r->prio       = t->prio;
            r->state      = state_name(t);
            r->permille   = total ? (uint32_t)((uint64_t)cyc * 1000u / total) : UINT32_MAX;
            r->stack_used = (t->stack_words - os_task_stack_unused(t)) * 4u;
            r->stack_size = t->stack_words * 4u;
            r->runs       = t->run_count;
        }
        snap_time_s   = os_ticks() / 1000u;
        snap_switches = sw - prev_sw;
        snap_late     = late;
        prev_sw = sw;

        lcd_console_home();             /* ekran: pulpit odświeżany w miejscu */
        render(out_lcd);
        lcd_console_clear_below();
        con_unlock();
    }
}

/* ---- Inwersja priorytetów -------------------------------------------------- */

static void low_task(void *arg)
{
    (void)arg;
    uint32_t wake = INV_LOW_AT;
    os_delay_until(&wake, 0);           /* okres 0 = „śpij do `wake`” (pierwszy raz w 500 ms) */
    for (;;)
    {
        os_mutex_lock(&res_mutex, OS_WAIT_FOREVER);
        busy_ms(INV_LOW_HOLD_MS);       /* praca na wspólnym zasobie */
        os_mutex_unlock(&res_mutex);
        os_delay_until(&wake, 1000);
    }
}

static void high_task(void *arg)
{
    (void)arg;
    uint32_t wake = INV_HIGH_AT;
    os_delay_until(&wake, 0);
    for (;;)
    {
        uint32_t t0 = os_ticks();
        os_mutex_lock(&res_mutex, OS_WAIT_FOREVER);
        uint32_t waited = os_ticks() - t0;
        os_mutex_unlock(&res_mutex);

        high_wait_last = waited;
        if (waited > high_wait_max)
            high_wait_max = waited;
        os_delay_until(&wake, 1000);
    }
}

static void mid_task(void *arg)
{
    (void)arg;
    uint32_t wake = INV_MID_AT;
    os_delay_until(&wake, 0);
    for (;;)
    {
        busy_ms(INV_MID_BUSY_MS);       /* nie potrzebuje mutexu, ale ma priorytet wyższy niż niski */
        os_delay_until(&wake, 1000);
    }
}

/* ---- Konsola, przycisk, dioda --------------------------------------------- */

static void handle_line(const char *line, uint32_t chars)
{
    con_lock();
    snprintf(last_line, sizeof last_line, "%.47s", line);   /* celowo obcięte do bufora */
    if (strcmp(line, "help") == 0)
    {
        printf("komendy:\n"
               "  top    pulpit z ostatniej sekundy (to samo, co na ekranie)\n"
               "  reset  zeruj max czasu czekania w inwersji\n"
               "  help   ta pomoc\n"
               "inne linie: echo z liczba znakow (test, czy nic nie ginie)\n");
    }
    else if (strcmp(line, "top") == 0)
    {
        render(out_uart);
    }
    else if (strcmp(line, "reset") == 0)
    {
        high_wait_max = 0;
        printf("max wyzerowany\n");
    }
    else
    {
        printf("odebrano %lu znakow: \"%s\"\n", (unsigned long)chars, line);
    }
    con_unlock();
}

static void console_task(void *arg)
{
    (void)arg;
    char line[64];
    uint32_t len = 0, chars = 0;

    for (;;)
    {
        uint8_t b;
        os_queue_receive(&rx_queue, &b, OS_WAIT_FOREVER);   /* śpi, dopóki przerwanie czegoś nie włoży */
        rx_bytes++;

        if (b == '\r' || b == '\n')
        {
            if (chars == 0)
                continue;               /* pusta linia albo drugi znak z pary CR LF */
            line[len] = '\0';
            con_lock();
            fputs("\n", stdout);        /* koniec echa wpisywanej linii */
            con_unlock();
            handle_line(line, chars);
            len = chars = 0;
        }
        else
        {
            chars++;
            if (len < sizeof line - 1u)
                line[len++] = (char)b;
            con_lock();                 /* echo: terminal sam nie pokazuje wpisywanych znaków */
            bsp_console_putc((char)b);
            con_unlock();
        }
    }
}

static void button_task(void *arg)
{
    (void)arg;
    for (;;)
    {
        os_sem_take(&button_sem, OS_WAIT_FOREVER);
        button_presses++;

        /* Styk przycisku drga przez kilka ms i daje serię przerwań. Odczekaj
         * i „zjedz” nadmiarowe sygnały, które semafor zdążył policzyć. */
        os_delay(30);
        while (os_sem_take(&button_sem, 0) == OS_OK)
            button_bounces++;

        con_lock();
        printf("przycisk: nacisniecie nr %lu\n", (unsigned long)button_presses);
        con_unlock();

        while (bsp_button_pressed())    /* czekaj na puszczenie, potem znów zbierz drgania */
            os_delay(10);
        os_delay(30);
        while (os_sem_take(&button_sem, 0) == OS_OK)
            button_bounces++;
    }
}

static void led_task(void *arg)
{
    (void)arg;
    for (;;)
    {
        bsp_led_toggle();
        os_delay(500);
    }
}

/* ---- Start ------------------------------------------------------------------ */

int main(void)
{
    bsp_init();
    bool lcd = lcd_console_init();
    port_init(bsp_core_clock_hz(), OS_TICK_HZ);

    printf("\n=== rtos - etap 4: synchronizacja ===\n");
    printf("plytka: %s, rdzen: %lu MHz, ekran: %s\n", bsp_board_name(),
           (unsigned long)(bsp_core_clock_hz() / 1000000u), lcd ? "pulpit" : "brak");
    printf("wpisz help i Enter\n");
    lcd_console_mirror(false);          /* od teraz ekran rysuje tylko top */

    os_queue_init(&rx_queue, rx_buf, sizeof rx_buf[0], sizeof rx_buf);
    os_sem_init(&button_sem, 0);
    os_mutex_init(&con_mutex);
    os_mutex_init(&res_mutex);

    os_task_create(&top_tcb,     "top",      top_task,     NULL, PRIO_TOP,     top_stack,     BIG_STACK_WORDS);
    os_task_create(&high_tcb,    "wysoki",   high_task,    NULL, PRIO_HIGH,    high_stack,    SMALL_STACK_WORDS);
    os_task_create(&console_tcb, "konsola",  console_task, NULL, PRIO_CONSOLE, console_stack, BIG_STACK_WORDS);
    os_task_create(&button_tcb,  "przycisk", button_task,  NULL, PRIO_BUTTON,  button_stack,  BIG_STACK_WORDS);
    os_task_create(&mid_tcb,     "sredni",   mid_task,     NULL, PRIO_MID,     mid_stack,     SMALL_STACK_WORDS);
    os_task_create(&led_tcb,     "led",      led_task,     NULL, PRIO_LED,     led_stack,     SMALL_STACK_WORDS);
    os_task_create(&low_tcb,     "niski",    low_task,     NULL, PRIO_LOW,     low_stack,     SMALL_STACK_WORDS);

    /* Przerwania wołające API RTOS-a: priorytet nie pilniejszy niż granica z port_config.h. */
    bsp_console_rx_irq_enable(PORT_MAX_SYSCALL_PRIO);
    bsp_button_irq_enable(PORT_MAX_SYSCALL_PRIO + 1u);

    os_start();                         /* nie wraca */
}
