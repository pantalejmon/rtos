/*
 * main.c — etap 5: sterowniki pod RTOS-em (docs/06). Bazą jest demo etapu 4 (docs/05).
 *
 * Zadania (większy priorytet = ważniejsze):
 *   top       6  co sekundę zbiera statystyki i rysuje pulpit na ekranie
 *   wysoki    5  ┐ inwersja priorytetów: niski bierze mutex `zasob`, wysoki chce
 *   sredni    3  │ go chwilę później, a sredni w tym czasie liczy 200 ms. Pulpit
 *   niski     1  ┘ pokazuje, jak długo wysoki czekał — z dziedziczeniem i bez
 *   konsola   4  odbiera bajty (sterownik console: przerwanie → kolejka), składa linie, komendy
 *   przycisk  4  czeka na semafor od przerwania przycisku B1
 *   dotyk     4  czeka na przerwanie od kontrolera dotyku, czyta pozycję przez I2C
 *   led       2  miga LD1
 *   idle      0  (jądro)
 *
 * Obiekty synchronizacji:
 *   (w drivers/console.c: kolejka odbioru, semafor końca DMA, mutex nadawania)
 *   button_sem  semafor: przerwanie EXTI (przycisk) → zadanie przycisk
 *   con_mutex   mutex: UART (printf), ekran i migawka statystyk — jeden piszący naraz
 *   res_mutex   mutex: „wspólny zasób” w scenariuszu inwersji
 *
 * Ekran to pulpit (rysuje go tylko top), UART to konsola: wpisz `help`.
 * printf idzie przez DMA (drivers/console.c) — komenda `bench` pokazuje różnicę.
 * Ekran: bufor RGB565 w SDRAM, czyszczenie i przewijanie przez DMA2D
 * (drivers/display.c), kolory przez sekwencje ANSI — te same widać w terminalu.
 */
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "bsp.h"
#include "console.h"
#include "display.h"
#include "i2c.h"
#include "lcd_console.h"
#include "os.h"
#include "port.h"
#include "touch.h"

#define SMALL_STACK_WORDS   256u        /* 1 KB */
#define BIG_STACK_WORDS     512u        /* 2 KB: zadania z printf/snprintf */

#define PRIO_TOP            6u
#define PRIO_HIGH           5u
#define PRIO_CONSOLE        4u
#define PRIO_BUTTON         4u
#define PRIO_TOUCH          4u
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

static tcb_t top_tcb, high_tcb, console_tcb, button_tcb, touch_tcb, mid_tcb, led_tcb, low_tcb;

static uint32_t top_stack[BIG_STACK_WORDS] OS_STACK_ALIGN;
static uint32_t console_stack[BIG_STACK_WORDS] OS_STACK_ALIGN;
static uint32_t button_stack[BIG_STACK_WORDS] OS_STACK_ALIGN;
static uint32_t touch_stack[SMALL_STACK_WORDS] OS_STACK_ALIGN;
static uint32_t high_stack[SMALL_STACK_WORDS] OS_STACK_ALIGN;
static uint32_t mid_stack[SMALL_STACK_WORDS] OS_STACK_ALIGN;
static uint32_t led_stack[SMALL_STACK_WORDS] OS_STACK_ALIGN;
static uint32_t low_stack[SMALL_STACK_WORDS] OS_STACK_ALIGN;

static os_sem_t   button_sem;
static os_mutex_t con_mutex;
static os_mutex_t res_mutex;

/* Liczniki zdarzeń. Każdy zapisuje jedno zadanie (albo jedno przerwanie), a top
 * tylko czyta — 32-bitowy odczyt/zapis jest na Cortex-M atomowy. */
static volatile uint32_t rx_bytes;
static volatile uint32_t button_presses, button_bounces;
static volatile uint32_t high_wait_last, high_wait_max;
static volatile uint32_t touch_presses, touch_errors;
static volatile uint16_t touch_x, touch_y;
static volatile uint8_t  touch_points;
static const char *touch_status = "start";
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

/* W przerwaniu EXTI: tylko sygnał, cała obsługa w zadaniu. */
void bsp_button_callback(void)
{
    os_sem_give(&button_sem);
}

/* ---- Statystyki i pulpit --------------------------------------------------- */

static tcb_t *const tasks[] = {
    &top_tcb, &high_tcb, &console_tcb, &button_tcb, &touch_tcb, &mid_tcb, &led_tcb, &low_tcb,
    NULL /* idle */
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

/* Kolory ANSI: rozumie je terminal na UART i lcd_console na ekranie. */
#define C_TITLE  "\x1b[1;33m"
#define C_HEAD   "\x1b[36m"
#define C_SECT   "\x1b[32m"
#define C_HOT    "\x1b[1;31m"
#define C_RUN    "\x1b[1;32m"
#define C_OFF    "\x1b[0m"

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
    outf(out, C_TITLE "=== rtos - etap 5: sterowniki ===                   t = %lu s" C_OFF "\n",
         (unsigned long)snap_time_s);
    outf(out, C_HEAD "%-10s %4s  %-6s %7s  %-9s %10s" C_OFF "\n",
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
        bool hot = r->permille != UINT32_MAX && r->permille >= 100u && tasks[i] != NULL;  /* >= 10%, nie idle */
        bool run = strcmp(r->state, "dziala") == 0;
        outf(out, "%-10s %4u  %s%-6s%s %s%7s%s  %4lu/%-4lu %10lu\n", r->name, r->prio,
             run ? C_RUN : "", r->state, run ? C_OFF : "",
             hot ? C_HOT : "", cpu, hot ? C_OFF : "",
             (unsigned long)r->stack_used, (unsigned long)r->stack_size, (unsigned long)r->runs);
    }
    outf(out, "przelaczen/s: %lu   spoznienie top: %lu ms\n",
         (unsigned long)snap_switches, (unsigned long)snap_late);
    outf(out, "\n" C_SECT "inwersja priorytetow" C_OFF " (dziedziczenie: %s)\n",
         OS_MUTEX_PRIO_INHERITANCE ? "wlaczone" : "WYLACZONE");
    outf(out, "  wysoki czekal na mutex: %lu ms (max %lu ms)\n",
         (unsigned long)high_wait_last, (unsigned long)high_wait_max);
    outf(out, C_SECT "uart" C_OFF ": odebrano %lu B, zgubione: kolejka %lu, sprzet %lu\n",
         (unsigned long)rx_bytes, (unsigned long)console_rx_dropped(),
         (unsigned long)bsp_console_rx_overruns());
    outf(out, "  ostatnia linia: \"%s\"\n", last_line);
    outf(out, C_SECT "przycisk" C_OFF ": %lu nacisniec (drgania styku: %lu przerwan)\n",
         (unsigned long)button_presses, (unsigned long)button_bounces);
    outf(out, C_SECT "dotyk" C_OFF ": %s, x=%u y=%u palcow %u, dotkniec %lu, przerwan INT %lu, bledow I2C %lu\n",
         touch_status, touch_x, touch_y, touch_points, (unsigned long)touch_presses,
         (unsigned long)touch_irq_count(), (unsigned long)touch_errors);
    size_t ext;
    bsp_ext_ram(&ext);
    outf(out, C_SECT "ekran" C_OFF ": RGB565 w SDRAM (wolne %lu KB), DMA2D: %lu operacji\n",
         (unsigned long)(ext / 1024u), (unsigned long)display_hw_ops());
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

/* Zapis i odczyt całej wolnej SDRAM. Bez con_mutex — trwa kilkaset ms, a pulpit
 * w tym czasie ma się odświeżać. */
static void memtest(void)
{
    size_t size;
    volatile uint32_t *m = bsp_ext_ram(&size);
    if (m == NULL)
    {
        con_lock();
        printf("memtest: brak pamieci zewnetrznej\n");
        con_unlock();
        return;
    }
    uint32_t n = (uint32_t)(size / 4u), errors = 0;
    uint32_t t0 = os_ticks();
    for (uint32_t i = 0; i < n; i++)
        m[i] = i * 2654435761u;                  /* inna wartość pod każdym adresem */
    uint32_t t1 = os_ticks();
    for (uint32_t i = 0; i < n; i++)
        if (m[i] != i * 2654435761u)
            errors++;
    uint32_t t2 = os_ticks();

    con_lock();
    printf("memtest: %lu KB, %sbledow: %lu" C_OFF ", zapis %lu ms, odczyt %lu ms\n",
           (unsigned long)(size / 1024u), errors ? C_HOT : C_RUN, (unsigned long)errors,
           (unsigned long)(t1 - t0), (unsigned long)(t2 - t1));
    con_unlock();
}

/* Wysyła ~1,5 KB i mierzy czas oraz procesor zużyty przez zadanie konsola.
 * DMA: zadanie śpi w czasie transferu. Odpytywanie: kręci się na każdym znaku. */
static void bench(bool polled)
{
    static const char text[] =
        "0123456789 abcdefghijklmnopqrstuvwxyz ABCDEFGHIJKLMNOPQRSTUVWXYZ 0123456789\n";
    const uint32_t lines = 20;
    const uint32_t bytes = lines * sizeof text;      /* sizeof liczy '\0' — tyle, ile wysyła "\r\n" */

    os_delay(1);                        /* start od świeżego ticka; run_cycles jest aktualne */
    uint32_t c0 = console_tcb.run_cycles, t0 = os_ticks();
    for (uint32_t i = 0; i < lines; i++)
    {
        if (polled)
        {
            for (const char *p = text; *p != '\0'; p++)
            {
                if (*p == '\n')
                    bsp_console_putc('\r');
                bsp_console_putc(*p);
            }
        }
        else
        {
            console_write(text, sizeof text - 1u);
        }
    }
    uint32_t t1 = os_ticks();
    os_delay(1);                        /* przełączenie: dopisuje cykle do run_cycles */
    uint32_t cyc = console_tcb.run_cycles - c0;

    uint32_t cyc_per_ms = bsp_core_clock_hz() / 1000u;
    printf("bench (%s, start w %3lu ms sekundy): %lu B w %lu ms, procesor zajety przez zadanie: ",
           polled ? "odpytywanie" : "DMA", (unsigned long)(t0 % 1000u), (unsigned long)bytes,
           (unsigned long)(t1 - t0));
    if (cyc == 0u)
        printf("- (brak licznika cykli)\n");
    else
        printf("%lu.%02lu ms\n", (unsigned long)(cyc / cyc_per_ms),
               (unsigned long)(cyc % cyc_per_ms * 100u / cyc_per_ms));
}

static void handle_line(const char *line, uint32_t chars)
{
    con_lock();
    snprintf(last_line, sizeof last_line, "%.47s", line);   /* celowo obcięte do bufora */
    if (strcmp(line, "help") == 0)
    {
        printf("komendy:\n"
               "  top    pulpit z ostatniej sekundy (to samo, co na ekranie)\n"
               "  reset  zeruj max czasu czekania w inwersji\n"
               "  bench  wyslij 1,5 KB przez DMA i zmierz zajetosc procesora\n"
               "  bench poll  to samo, znak po znaku (odpytywanie)\n"
               "  memtest  zapisz i sprawdz cala wolna SDRAM\n"
               "  i2cscan  ktore adresy odpowiadaja na magistrali I2C\n"
               "  help   ta pomoc\n"
               "inne linie: echo z liczba znakow (test, czy nic nie ginie)\n");
    }
    else if (strcmp(line, "top") == 0)
    {
        render(out_uart);
    }
    else if (strcmp(line, "bench") == 0 || strcmp(line, "bench poll") == 0)
    {
        bench(line[5] != '\0');
    }
    else if (strcmp(line, "i2cscan") == 0)
    {
        printf("i2c:");
        uint8_t dummy;
        unsigned found = 0;
        for (uint8_t a = 0x08; a < 0x78; a++)
        {
            int r = i2c_transfer(a, NULL, 0, &dummy, 1, 10);   /* odczyt 1 bajtu: ACK = ktoś jest */
            if (r == OS_OK)
            {
                printf(" 0x%02x", a);
                found++;
            }
            else if (r == OS_TIMEOUT)
            {
                printf(" [0x%02x: timeout]", a);
            }
        }
        printf(found ? "\n" : " nikt nie odpowiada\n");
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
        int b = console_getc(OS_WAIT_FOREVER);   /* śpi, dopóki przerwanie czegoś nie włoży */
        rx_bytes++;

        if (b == '\r' || b == '\n')
        {
            if (chars == 0)
                continue;               /* pusta linia albo drugi znak z pary CR LF */
            line[len] = '\0';
            con_lock();
            fputs("\n", stdout);        /* koniec echa wpisywanej linii */
            con_unlock();
            if (strcmp(line, "memtest") == 0)
                memtest();
            else
                handle_line(line, chars);
            len = chars = 0;
        }
        else
        {
            chars++;
            if (len < sizeof line - 1u)
                line[len++] = (char)b;
            char c = (char)b;
            con_lock();                 /* echo: terminal sam nie pokazuje wpisywanych znaków */
            console_write(&c, 1);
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

static void touch_task(void *arg)
{
    (void)arg;
    static char status[24];
    uint8_t id;
    int r = touch_init(&id);
    if (r != OS_OK)
    {
        if (r == 1)
            snprintf(status, sizeof status, "nieznany id=0x%02x", id);
        else
            snprintf(status, sizeof status, "brak (I2C %s)", r == OS_TIMEOUT ? "timeout" : "blad");
        touch_status = status;
        return;                         /* zadanie się kończy — pulpit pokaże stan „koniec” */
    }
    touch_status = "FT5336";

    touch_state_t st = { 0 };
    for (;;)
    {
        /* Bez dotyku: śpij do przerwania (najwyżej 200 ms — na wypadek zgubionego
         * zbocza). W trakcie dotyku: czytaj co 20 ms, żeby śledzić ruch palca. */
        uint8_t prev = st.points;
        touch_wait(prev ? 20u : 200u);
        if (!touch_read(&st))
        {
            touch_errors++;
            continue;
        }
        touch_points = st.points;
        if (st.points == 0u)
            continue;
        if (prev == 0u)
            touch_presses++;
        touch_x = st.x;
        touch_y = st.y;

        con_lock();                     /* ślad palca na ekranie (zniknie przy odświeżeniu) */
        lcd_console_dot(st.x, st.y, BSP_RGB(255, 60, 255));
        con_unlock();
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
    display_init(PORT_MAX_SYSCALL_PRIO);   /* DMA2D: przed pierwszym rysowaniem */
    bool lcd = lcd_console_init();      /* także SDRAM — bufor ramki leży w niej */
    port_init(bsp_core_clock_hz(), OS_TICK_HZ);

    printf("\n=== rtos - etap 5: sterowniki pod RTOS-em ===\n");
    printf("plytka: %s, rdzen: %lu MHz, ekran: %s\n", bsp_board_name(),
           (unsigned long)(bsp_core_clock_hz() / 1000000u), lcd ? "pulpit (SDRAM OK)" : "brak");
    printf("wpisz help i Enter\n");
    lcd_console_mirror(false);          /* od teraz ekran rysuje tylko top */

    console_init(PORT_MAX_SYSCALL_PRIO);   /* UART: odbiór na przerwaniu, nadawanie przez DMA */
    i2c_init(PORT_MAX_SYSCALL_PRIO);       /* I2C3 + linia INT dotyku */
    os_sem_init(&button_sem, 0);
    os_mutex_init(&con_mutex);
    os_mutex_init(&res_mutex);

    os_task_create(&top_tcb,     "top",      top_task,     NULL, PRIO_TOP,     top_stack,     BIG_STACK_WORDS);
    os_task_create(&high_tcb,    "wysoki",   high_task,    NULL, PRIO_HIGH,    high_stack,    SMALL_STACK_WORDS);
    os_task_create(&console_tcb, "konsola",  console_task, NULL, PRIO_CONSOLE, console_stack, BIG_STACK_WORDS);
    os_task_create(&button_tcb,  "przycisk", button_task,  NULL, PRIO_BUTTON,  button_stack,  BIG_STACK_WORDS);
    os_task_create(&touch_tcb,   "dotyk",    touch_task,   NULL, PRIO_TOUCH,   touch_stack,   SMALL_STACK_WORDS);
    os_task_create(&mid_tcb,     "sredni",   mid_task,     NULL, PRIO_MID,     mid_stack,     SMALL_STACK_WORDS);
    os_task_create(&led_tcb,     "led",      led_task,     NULL, PRIO_LED,     led_stack,     SMALL_STACK_WORDS);
    os_task_create(&low_tcb,     "niski",    low_task,     NULL, PRIO_LOW,     low_stack,     SMALL_STACK_WORDS);

    /* Przerwania wołające API RTOS-a: priorytet nie pilniejszy niż granica z port_config.h. */
    bsp_button_irq_enable(PORT_MAX_SYSCALL_PRIO + 1u);

    os_start();                         /* nie wraca */
}
