/*
 * main.c — etap 7: interfejs graficzny (docs/08). Bazą są dema etapów 4–6.
 *
 * Zadania (większy priorytet = ważniejsze):
 *   tcpip     8  wątek lwIP: ARP, IP, ping, DHCP, TCP (tworzy go lwIP, net/sys_arch.c)
 *   eth       7  ramki z Ethernetu → lwIP, stan kabla (net/net.c)
 *   top       6  co sekundę zbiera statystyki do migawki (GUI, www, komenda `top`)
 *   wysoki    5  ┐ inwersja priorytetów: niski bierze mutex `zasob`, wysoki chce
 *   sredni    3  │ go chwilę później, a sredni w tym czasie liczy (domyślnie 200 ms). GUI
 *   niski     1  ┘ pokazuje, jak długo wysoki czekał — z dziedziczeniem i bez
 *   konsola   4  odbiera bajty (sterownik console: przerwanie → kolejka), składa linie, komendy
 *   przycisk  4  czeka na semafor od przerwania przycisku B1
 *   dotyk     4  czeka na przerwanie od kontrolera dotyku, czyta pozycję przez I2C
 *   www       4  serwer HTTP na porcie 80: ten sam pulpit w przeglądarce (app/www.c)
 *   gui       4  LVGL: ekran dotykowy z zakładkami (app/ui/, docs/08)
 *   led       2  miga LD1
 *   idle      0  (jądro)
 *
 * Obiekty synchronizacji:
 *   (w drivers/console.c: kolejka odbioru, semafor końca DMA, mutex nadawania)
 *   button_sem  semafor: przerwanie EXTI (przycisk) → zadanie przycisk
 *   con_mutex   mutex: UART (printf), ekran i migawka statystyk — jeden piszący naraz
 *   res_mutex   mutex: „wspólny zasób” w scenariuszu inwersji
 *
 * Ekran należy do zadania gui (LVGL), UART to konsola: wpisz `help`.
 * printf idzie przez DMA (drivers/console.c) — komenda `bench` pokazuje różnicę.
 * Ekran: bufor RGB565 w SDRAM, czyszczenie i przewijanie przez DMA2D
 * (drivers/display.c), kolory przez sekwencje ANSI — te same widać w terminalu.
 * Sieć: adres z DHCP, potem `ping <adres>` i http://<adres>/ (komenda `net`).
 */
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "app.h"
#include "bsp.h"
#include "console.h"
#include "display.h"
#include "i2c.h"
#include "lcd_console.h"
#include "net.h"
#include "syslog.h"
#include "os.h"
#include "port.h"
#include "touch.h"
#include "ui.h"
#include "www.h"
#include "xdrive_src.h"

#define SMALL_STACK_WORDS   256u        /* 1 KB */
#define BIG_STACK_WORDS     512u        /* 2 KB: zadania z printf/snprintf */

#define PRIO_ETH            7u          /* wątek tcpip ma 8 (TCPIP_THREAD_PRIO w lwipopts.h) */
#define PRIO_TOP            6u
#define PRIO_HIGH           5u
#define PRIO_XDRIVE         5u          /* klient HSFZ: zwykle śpi w netconn_recv; odczyt ważniejszy niż rysowanie */
#define XDRIVE_STACK_WORDS  1024u       /* 4 KB: snprintf, odpowiedź UDS (256 B), wywołania netconn */
#define PRIO_CONSOLE        4u
#define PRIO_BUTTON         4u
#define PRIO_TOUCH          4u
#define PRIO_WWW            4u
#define PRIO_GUI            4u          /* nad sredni: liczenie sredniego nie zamraża ekranu */
#define GUI_STACK_WORDS     4096u       /* 16 KB: LVGL rysuje rekurencyjnie (kontrolki w kontrolkach);
                                         * przy 8 KB zostawało < 1,5 KB zapasu (docs/08) */
#define GUI_HEAP_BYTES      (2u * 1024u * 1024u)   /* sterta LVGL w SDRAM: kontrolki, litery (docs/08) */
#define PRIO_MID            3u
#define PRIO_LED            2u
#define PRIO_LOW            1u

/* Scenariusz inwersji: w każdej sekundzie, w ms od jej początku. */
/* Momenty scenariusza (INV_*) są w app.h — „oscyloskop” w GUI też ich używa. */
volatile uint32_t app_mid_busy_ms   = 0u;      /* 0 = sredni nic nie liczy; suwak w Ustawieniach */
volatile uint32_t app_led_toggle_ms = 500u;

/* ---- Zadania i obiekty ---------------------------------------------------- */

static tcb_t xdrive_tcb;
static tcb_t top_tcb, high_tcb, console_tcb, button_tcb, touch_tcb, www_tcb, gui_tcb, mid_tcb, led_tcb, low_tcb;

static uint32_t top_stack[BIG_STACK_WORDS] OS_STACK_ALIGN;
static uint32_t console_stack[BIG_STACK_WORDS] OS_STACK_ALIGN;
static uint32_t button_stack[BIG_STACK_WORDS] OS_STACK_ALIGN;
static uint32_t touch_stack[SMALL_STACK_WORDS] OS_STACK_ALIGN;
static uint32_t www_stack[BIG_STACK_WORDS] OS_STACK_ALIGN;
static uint32_t gui_stack[GUI_STACK_WORDS] OS_STACK_ALIGN;
static uint32_t high_stack[SMALL_STACK_WORDS] OS_STACK_ALIGN;
static uint32_t mid_stack[SMALL_STACK_WORDS] OS_STACK_ALIGN;
static uint32_t led_stack[SMALL_STACK_WORDS] OS_STACK_ALIGN;
static uint32_t low_stack[SMALL_STACK_WORDS] OS_STACK_ALIGN;
static uint32_t xdrive_stack[XDRIVE_STACK_WORDS] OS_STACK_ALIGN;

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

static tcb_t *const app_tasks[] = {
    &top_tcb, &high_tcb, &console_tcb, &button_tcb, &touch_tcb, &www_tcb, &gui_tcb, &mid_tcb, &led_tcb,
    &low_tcb,
};
enum {
    N_APP   = sizeof app_tasks / sizeof app_tasks[0],
    N_NET   = 2,                        /* eth, tcpip */
    N_TASKS = N_APP + N_NET + 1,        /* + idle */
};

/* SDRAM za buforem ramki: najpierw GUI_HEAP_BYTES na stertę LVGL, reszta wolna
 * (memtest, pulpit). NULL = brak SDRAM. */
static void *ext_ram_gui(size_t *size)
{
    size_t total;
    uint8_t *p = bsp_ext_ram(&total);
    *size = p != NULL && total > GUI_HEAP_BYTES ? GUI_HEAP_BYTES : 0u;
    return *size ? p : NULL;
}

static void *ext_ram_free(size_t *size)
{
    size_t total;
    uint8_t *p = bsp_ext_ram(&total);
    if (p == NULL || total <= GUI_HEAP_BYTES)
    {
        *size = 0;
        return NULL;
    }
    *size = total - GUI_HEAP_BYTES;
    return p + GUI_HEAP_BYTES;
}

/* i-ty wiersz tabeli zadań: najpierw sieć (najwyższe priorytety), potem
 * aplikacja, na końcu idle. NULL = zadanie jeszcze nie istnieje (np. tcpip
 * przed startem lwIP) albo nie powstanie (QEMU: brak sieci). */
static const tcb_t *task_row(unsigned i)
{
    if (i < N_NET)
        return net_task(N_NET - 1u - i);   /* tcpip (8) nad eth (7) */
    if (i < N_NET + N_APP)
        return app_tasks[i - N_NET];
    return os_idle_task();
}

_Static_assert(N_TASKS <= APP_MAX_TASKS, "migawka (app.h) ma za mało wierszy");

/* Migawka z ostatniej sekundy. Pisze ją top, czytają: GUI (app_snapshot),
 * www i konsola (komenda `top`). Chroni con_mutex. */
static app_task_row_t snap[N_TASKS];
static uint32_t snap_time_s, snap_switches, snap_late;
static net_info_t snap_net;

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
    outf(out, C_TITLE "=== " OS_NAME " - etap 7: GUI ===                         t = %lu s" C_OFF "\n",
         (unsigned long)snap_time_s);
    outf(out, C_HEAD "%-10s %4s  %-6s %7s  %-9s %10s" C_OFF "\n",
         "zadanie", "prio", "stan", "CPU", "stos [B]", "uruchomien");
    for (unsigned i = 0; i < N_TASKS; i++)
    {
        const app_task_row_t *r = &snap[i];
        if (r->name == NULL)
            continue;
        char cpu[24];
        if (r->permille == UINT32_MAX)
            snprintf(cpu, sizeof cpu, "-");          /* QEMU: brak licznika cykli */
        else
            snprintf(cpu, sizeof cpu, "%lu.%lu%%",
                     (unsigned long)(r->permille / 10u), (unsigned long)(r->permille % 10u));
        bool hot = r->permille != UINT32_MAX && r->permille >= 100u && i != N_TASKS - 1u;  /* >= 10%, nie idle */
        bool run = r->state == OS_TASK_RUNNING;
        outf(out, "%-10s %4u  %s%-6s%s %s%7s%s  %4lu/%-4lu %10lu\n", r->name, r->prio,
             run ? C_RUN : "", r->state_name, run ? C_OFF : "",
             hot ? C_HOT : "", cpu, hot ? C_OFF : "",
             (unsigned long)r->stack_used, (unsigned long)r->stack_size, (unsigned long)r->runs);
    }
    outf(out, "przelaczen/s: %lu   spoznienie top: %lu ms\n",
         (unsigned long)snap_switches, (unsigned long)snap_late);
    outf(out, C_SECT "inwersja" C_OFF " (dziedziczenie %s): wysoki czekal na mutex %lu ms (max %lu)\n",
         os_mutex_inheritance() ? "wl." : "WYL.",
         (unsigned long)high_wait_last, (unsigned long)high_wait_max);
    outf(out, C_SECT "uart" C_OFF ": %lu B, zgubione %lu/%lu, ostatnia linia \"%.24s\"\n",
         (unsigned long)rx_bytes, (unsigned long)console_rx_dropped(),
         (unsigned long)bsp_console_rx_overruns(), last_line);
    outf(out, C_SECT "przycisk" C_OFF ": %lu nacisniec (drgania styku: %lu przerwan)\n",
         (unsigned long)button_presses, (unsigned long)button_bounces);
    outf(out, C_SECT "dotyk" C_OFF ": %s, x=%u y=%u palcow %u, dotkniec %lu, przerwan INT %lu, bledow I2C %lu\n",
         touch_status, touch_x, touch_y, touch_points, (unsigned long)touch_presses,
         (unsigned long)touch_irq_count(), (unsigned long)touch_errors);
    size_t ext;
    ext_ram_free(&ext);
    uint32_t fps, rp;
    ui_perf(&fps, &rp);
    outf(out, C_SECT "ekran" C_OFF ": LVGL %lu kl./s, rysowanie %lu.%lu%% CPU, DMA2D %lu op., wolna SDRAM %lu KB\n",
         (unsigned long)fps, (unsigned long)(rp / 10u), (unsigned long)(rp % 10u),
         (unsigned long)display_hw_ops(), (unsigned long)(ext / 1024u));

    const net_info_t *n = &snap_net;
    if (!n->hw)
        outf(out, C_SECT "siec" C_OFF ": brak Ethernetu\n");
    else if (!n->link)
        outf(out, C_SECT "siec" C_OFF ": " C_HOT "kabel odlaczony" C_OFF "\n");
    else if (n->ip[0] == 0u)
        outf(out, C_SECT "siec" C_OFF ": %u Mbit/s, czekam na adres z DHCP...\n", n->mbps);
    else
        outf(out, C_SECT "siec" C_OFF ": " C_RUN "%u.%u.%u.%u" C_OFF " (%s), %u Mbit/s %s, www: %lu stron\n",
             n->ip[0], n->ip[1], n->ip[2], n->ip[3], n->dhcp_bound ? "DHCP" : "staly",
             n->mbps, n->full_duplex ? "FD" : "HD", (unsigned long)www_requests());
    if (n->hw)
        outf(out, "  ramki rx/tx %lu/%lu, bledy %lu, zgubione %lu; ICMP %lu/%lu, TCP %lu/%lu\n",
             (unsigned long)n->rx_frames, (unsigned long)n->tx_frames, (unsigned long)n->rx_errors,
             (unsigned long)(n->rx_missed + n->rx_no_pbuf), (unsigned long)n->icmp_rx,
             (unsigned long)n->icmp_tx, (unsigned long)n->tcp_rx, (unsigned long)n->tcp_tx);
}

static void top_task(void *arg)
{
    (void)arg;
    uint32_t prev_cycles[N_TASKS];
    uint32_t prev_total = os_cycles();
    uint32_t prev_sw = os_context_switches();
    uint32_t wake = os_ticks();

    for (unsigned i = 0; i < N_TASKS; i++)
    {
        const tcb_t *t = task_row(i);
        prev_cycles[i] = t ? t->run_cycles : 0u;
    }

    for (;;)
    {
        os_delay_until(&wake, 1000);
        uint32_t late  = os_ticks() - wake;
        uint32_t total = os_cycles() - prev_total;
        uint32_t sw    = os_context_switches();
        prev_total += total;

        net_info_t ni;
        net_info(&ni);                  /* przed con_lock: bierze blokadę lwIP (docs/07) */

        con_lock();
        snap_net = ni;
        for (unsigned i = 0; i < N_TASKS; i++)
        {
            const tcb_t *t = task_row(i);
            app_task_row_t *r = &snap[i];
            if (t == NULL)
            {
                r->tcb  = NULL;
                r->name = NULL;
                continue;
            }
            uint32_t cyc = t->run_cycles - prev_cycles[i];
            prev_cycles[i] = t->run_cycles;

            r->tcb        = t;
            r->name       = t->name;
            r->prio       = t->prio;
            r->base_prio  = t->base_prio;
            r->state      = t->state;
            r->state_name = state_name(t);
            r->permille   = total ? (uint32_t)((uint64_t)cyc * 1000u / total) : UINT32_MAX;
            r->stack_used = (t->stack_words - os_task_stack_unused(t)) * 4u;
            r->stack_size = t->stack_words * 4u;
            r->runs       = t->run_count;
        }
        snap_time_s   = os_ticks() / 1000u;
        snap_switches = sw - prev_sw;
        snap_late     = late;
        prev_sw = sw;
        con_unlock();
    }
}

void app_snapshot(app_snapshot_t *s)
{
    con_lock();
    s->time_s   = snap_time_s;
    s->n_tasks  = N_TASKS;
    memcpy(s->task, snap, sizeof snap);
    s->switches = snap_switches;
    s->late_ms  = snap_late;
    s->high_wait_last = high_wait_last;
    s->high_wait_max  = high_wait_max;
    s->net      = snap_net;
    s->www_requests   = www_requests();
    s->touch_presses  = touch_presses;
    s->button_presses = button_presses;
    con_unlock();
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
        busy_ms(app_mid_busy_ms);       /* nie potrzebuje mutexu, ale ma priorytet wyższy niż niski */
        os_delay_until(&wake, 1000);
    }
}

/* ---- Konsola, przycisk, dioda --------------------------------------------- */

/* Zapis i odczyt całej wolnej SDRAM. Bez con_mutex — trwa kilkaset ms, a pulpit
 * w tym czasie ma się odświeżać. */
static void memtest(void)
{
    size_t size;
    volatile uint32_t *m = ext_ram_free(&size);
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

/* ---- Sieć ------------------------------------------------------------------ */

static void print_net(const net_info_t *n)
{
    if (!n->hw)
    {
        printf("siec: brak Ethernetu na tej plytce\n");
        return;
    }
    printf("siec: MAC %02x:%02x:%02x:%02x:%02x:%02x, ", n->mac[0], n->mac[1], n->mac[2],
           n->mac[3], n->mac[4], n->mac[5]);
    if (n->link)
        printf("lacze %u Mbit/s %s duplex\n", n->mbps, n->full_duplex ? "full" : "half");
    else
        printf("kabel odlaczony\n");
    printf("  IP %u.%u.%u.%u  maska %u.%u.%u.%u  brama %u.%u.%u.%u  (%s)\n",
           n->ip[0], n->ip[1], n->ip[2], n->ip[3], n->mask[0], n->mask[1], n->mask[2], n->mask[3],
           n->gw[0], n->gw[1], n->gw[2], n->gw[3], n->dhcp_bound ? "z DHCP" : "brak adresu");
    printf("  ramki: odebrane %lu (z bledem %lu, brak bufora DMA %lu, brak pbuf %lu), wyslane %lu\n",
           (unsigned long)n->rx_frames, (unsigned long)n->rx_errors, (unsigned long)n->rx_missed,
           (unsigned long)n->rx_no_pbuf, (unsigned long)n->tx_frames);
    printf("  ICMP: odebrane %lu, wyslane %lu;  TCP: segmenty odebrane %lu, wyslane %lu\n",
           (unsigned long)n->icmp_rx, (unsigned long)n->icmp_tx,
           (unsigned long)n->tcp_rx, (unsigned long)n->tcp_tx);
    if (n->ip[0] != 0u)
        printf("  sprobuj: ping %u.%u.%u.%u   albo w przegladarce: http://%u.%u.%u.%u/\n",
               n->ip[0], n->ip[1], n->ip[2], n->ip[3], n->ip[0], n->ip[1], n->ip[2], n->ip[3]);
}

/* Z zadania eth (net/net.c), poza blokadą lwIP — wolno czekać na con_mutex. */
static void on_net_event(net_event_t ev)
{
    net_info_t n;
    net_info(&n);
    con_lock();
    switch (ev)
    {
    case NET_EV_NO_HW:
        printf("siec: brak Ethernetu (albo PHY nie odpowiada)\n");
        break;
    case NET_EV_LINK_UP:
        printf("siec: kabel podlaczony, %u Mbit/s %s duplex, pytam DHCP o adres...\n",
               n.mbps, n.full_duplex ? "full" : "half");
        break;
    case NET_EV_LINK_DOWN:
        printf("siec: kabel odlaczony\n");
        break;
    case NET_EV_GOT_IP:
        printf("siec: adres %u.%u.%u.%u od DHCP -> ping %u.%u.%u.%u albo http://%u.%u.%u.%u/\n",
               n.ip[0], n.ip[1], n.ip[2], n.ip[3], n.ip[0], n.ip[1], n.ip[2], n.ip[3],
               n.ip[0], n.ip[1], n.ip[2], n.ip[3]);
        break;
    }
    con_unlock();
}

/* Strona dla www: pulpit z ostatniej sekundy (ten sam co na ekranie), do bufora. */
static char  *page_buf;
static size_t page_len, page_cap;

static void out_page(const char *s)
{
    size_t n = strlen(s);
    if (page_len + n >= page_cap)
        n = page_cap - page_len - 1u;
    memcpy(page_buf + page_len, s, n);
    page_len += n;
    page_buf[page_len] = '\0';
}

static size_t www_page(char *buf, size_t cap)
{
    con_lock();
    page_buf = buf;
    page_cap = cap;
    page_len = 0;
    buf[0] = '\0';
    render(out_page);
    size_t len = page_len;
    con_unlock();
    return len;
}

static void handle_line(const char *line, uint32_t chars)
{
    if (line[0] != '\0')
        syslog_input(line);             /* w Dzienniku widać, jaka komenda dała ten wynik */
    con_lock();
    snprintf(last_line, sizeof last_line, "%.47s", line);   /* celowo obcięte do bufora */
    if (strcmp(line, "help") == 0)
    {
        printf("komendy:\n"
               "  top    pulpit z ostatniej sekundy (to samo, co na ekranie)\n"
               "  reset  zeruj max czasu czekania w inwersji\n"
               "  bench  wyslij 1,5 KB przez DMA i zmierz zajetosc procesora\n"
               "  bench poll  to samo, znak po znaku (odpytywanie)\n"
               "  memtest  zapisz i sprawdz wolna SDRAM (bez sterty GUI)\n"
               "  i2cscan  ktore adresy odpowiadaja na magistrali I2C\n"
               "  net    stan sieci: adres IP, lacze, liczniki ramek\n"
               "  home   pulpit (to samo robi przycisk B1)\n"
               "  menu   menu aplikacji\n"
               "  wstecz  jak przycisk <: tam, skad otwarto aplikacje\n"
               "  app N  otworz aplikacje: 0 Monitor, 1 Dziennik, 2 Rozszczepienie, 3 Ustawienia, 4 O systemie, 5 xDrive\n"
               "  tab N  Monitor, zakladka N: 0 Przeglad, 1 Zadania, 2 Wykresy, 3 Oscyloskop, 4 Siec\n"
               "  nagraj  oscyloskop: nagraj 480-800 ms najblizszej sekundy\n"
               "  gra    Rozszczepienie: pokaz, komputer gra sam ze soba\n"
               "  xdrive sym|brak|tyl|4x4|moment N  ekran xDrive: symulator na plytce\n"
               "  xdrive ip A.B.C.D [port] | szukaj | stan  ekran xDrive: odczyt po HSFZ (auto / symulator na PC)\n"
               "  sredni N  zadanie sredni liczy N ms na sekunde (0-800; inwersja)\n"
               "  dziedziczenie 0|1  wylacz / wlacz dziedziczenie priorytetu\n"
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
    else if (strncmp(line, "tab ", 4) == 0 && line[4] >= '0' && line[4] <= '9')
    {
        ui_show_tab((unsigned)(line[4] - '0'));
        printf("ekran: Monitor, zakladka %c\n", line[4]);
    }
    else if (strncmp(line, "app ", 4) == 0 && line[4] >= '0' && line[4] <= '9')
    {
        ui_show_app((unsigned)(line[4] - '0'));
        printf("ekran: aplikacja %c\n", line[4]);
    }
    else if (strcmp(line, "home") == 0)
    {
        ui_show_home();
        printf("ekran: pulpit\n");
    }
    else if (strcmp(line, "wstecz") == 0)
    {
        ui_show_back();
        printf("ekran: wstecz\n");
    }
    else if (strcmp(line, "menu") == 0)
    {
        ui_show_menu();
        printf("ekran: menu aplikacji\n");
    }
    else if (strcmp(line, "nagraj") == 0)
    {
        ui_show_tab(3);
        ui_scope_record();
        printf("oscyloskop: nagrywam\n");
    }
    else if (strcmp(line, "gra") == 0)
    {
        ui_show_app(UI_APP_GAME);
        ui_game_demo();
        printf("gra: pokaz (komputer kontra komputer)\n");
    }
    else if (strncmp(line, "xdrive", 6) == 0)
    {
        ui_show_app(UI_APP_XDRIVE);
        xdrive_src_command(line[6] == ' ' ? line + 7 : "");
    }
    else if (strncmp(line, "sredni ", 7) == 0)
    {
        unsigned long ms = strtoul(line + 7, NULL, 10);
        app_mid_busy_ms = ms > 800u ? 800u : (uint32_t)ms;
        printf("sredni: %lu ms na sekunde\n", (unsigned long)app_mid_busy_ms);
    }
    else if (strcmp(line, "dziedziczenie 0") == 0 || strcmp(line, "dziedziczenie 1") == 0)
    {
        os_mutex_set_inheritance(line[14] == '1');
        printf("dziedziczenie priorytetu: %s\n", os_mutex_inheritance() ? "wlaczone" : "WYLACZONE");
    }
    else if (strcmp(line, "net") == 0)
    {
        con_unlock();
        net_info_t n;
        net_info(&n);                   /* bez con_mutex: bierze blokadę lwIP */
        con_lock();
        print_net(&n);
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

        ui_show_home();                 /* B1 = „home” jak w telefonie */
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
        touch_wait(prev ? 10u : 200u);  /* palec na ekranie: 100 odczytów/s — płynne przewijanie */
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
    }
}

void app_print(const char *s)
{
    con_lock();
    fputs(s, stdout);
    con_unlock();
}

/* Dla GUI (wołane z zadania gui): ostatni stan odczytany przez zadanie dotyk. */
bool app_touch(int32_t *x, int32_t *y)
{
    if (touch_points == 0u)
        return false;
    /* Kontroler zgłasza przy samej krawędzi trochę za dużo (np. y = 279 przy
     * 272 liniach), a LVGL takie punkty odrzuca — dotyk paska zakładek
     * by ginął. Obcinamy do ekranu. */
    *x = touch_x < 480u ? touch_x : 479;
    *y = touch_y < 272u ? touch_y : 271;
    return true;
}

static void led_task(void *arg)
{
    (void)arg;
    for (;;)
    {
        bsp_led_toggle();
        os_delay(app_led_toggle_ms);    /* zmienia się z ekranu Ustawienia */
    }
}

/* ---- Start ------------------------------------------------------------------ */

int main(void)
{
    bsp_init();
    display_init(PORT_MAX_SYSCALL_PRIO);   /* DMA2D: przed pierwszym rysowaniem */
    bool lcd = lcd_console_init();      /* także SDRAM — bufor ramki leży w niej */
    port_init(bsp_core_clock_hz(), OS_TICK_HZ);

    printf("\n=== " OS_NAME " - etap 7: interfejs graficzny (LVGL) ===\n");
    printf("plytka: %s, rdzen: %lu MHz, ekran: %s\n", bsp_board_name(),
           (unsigned long)(bsp_core_clock_hz() / 1000000u), lcd ? "pulpit (SDRAM OK)" : "brak");
    printf("wpisz help i Enter\n");
    lcd_console_mirror(false);          /* od teraz ekran należy do zadania gui */

    console_init(PORT_MAX_SYSCALL_PRIO);   /* UART: odbiór na przerwaniu, nadawanie przez DMA */
    i2c_init(PORT_MAX_SYSCALL_PRIO);       /* I2C3 + linia INT dotyku */
    os_sem_init(&button_sem, 0);
    os_mutex_init(&con_mutex);
    os_mutex_init(&res_mutex);
    xdrive_src_init();

    os_task_create(&top_tcb,     "top",      top_task,     NULL, PRIO_TOP,     top_stack,     BIG_STACK_WORDS);
    os_task_create(&high_tcb,    "wysoki",   high_task,    NULL, PRIO_HIGH,    high_stack,    SMALL_STACK_WORDS);
    os_task_create(&console_tcb, "konsola",  console_task, NULL, PRIO_CONSOLE, console_stack, BIG_STACK_WORDS);
    os_task_create(&button_tcb,  "przycisk", button_task,  NULL, PRIO_BUTTON,  button_stack,  BIG_STACK_WORDS);
    os_task_create(&touch_tcb,   "dotyk",    touch_task,   NULL, PRIO_TOUCH,   touch_stack,   SMALL_STACK_WORDS);
    os_task_create(&www_tcb,     "www",      www_task,     (void *)www_page, PRIO_WWW, www_stack, BIG_STACK_WORDS);
    static ui_config_t ui_cfg;
    ui_cfg.disp = lcd_console_display();
    ui_cfg.heap = ext_ram_gui(&ui_cfg.heap_size);
    os_task_create(&gui_tcb,     "gui",      ui_task,      &ui_cfg,      PRIO_GUI,     gui_stack,     GUI_STACK_WORDS);
    os_task_create(&mid_tcb,     "sredni",   mid_task,     NULL, PRIO_MID,     mid_stack,     SMALL_STACK_WORDS);
    os_task_create(&led_tcb,     "led",      led_task,     NULL, PRIO_LED,     led_stack,     SMALL_STACK_WORDS);
    os_task_create(&low_tcb,     "niski",    low_task,     NULL, PRIO_LOW,     low_stack,     SMALL_STACK_WORDS);
    os_task_create(&xdrive_tcb,  "xdrive",   xdrive_task,  NULL, PRIO_XDRIVE,  xdrive_stack,  XDRIVE_STACK_WORDS);
    net_start(PRIO_ETH, PORT_MAX_SYSCALL_PRIO, on_net_event);   /* zadanie eth: sprzęt, lwIP, DHCP */

    /* Przerwania wołające API RTOS-a: priorytet nie pilniejszy niż granica z port_config.h. */
    bsp_button_irq_enable(PORT_MAX_SYSCALL_PRIO + 1u);

    os_start();                         /* nie wraca */
}
