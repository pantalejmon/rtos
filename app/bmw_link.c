/*
 * bmw_link.c — połączenie z autem i zlecenia aplikacji BMW (opis: bmw_link.h, docs/09).
 *
 * Kto co robi:
 *   zadanie bmw     — bmw_link_task(): łączy się, czyta VIN, potem w pętli co 100 ms:
 *                     skan (jeśli zlecony), odczyty (jeśli ekran widoczny), DB32, 3E 80 co 2 s,
 *   zadanie gui     — zlecenia (bmw_link_want_live, bmw_link_request_scan) i kopie wyników,
 *   zadanie konsola — bmw_link_command(): adres, rozłączenie, skan, wypisanie wyników.
 * Wspólne dane chroni mutex `lock`; zadanie bmw nigdy nie czeka na sieć, trzymając go.
 *
 * Bezpieczeństwo jest niżej (biblioteka bmw): do auta wysyła tylko send_to_car()
 * w transport_lwip.c i przepuszcza wyłącznie 0x22, 0x19, 0x3E.
 */
#include "bmw_link.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "app.h"
#include "diag.h"
#include "dtc.h"
#include "hsfz.h"
#include "lmv.h"
#include "net.h"
#include "os.h"
#include "transport.h"
#include "uds.h"
#include "xdrive_src.h"

#define PERIOD_MS      100u             /* takt pętli: DB32 co 100 ms */
#define KEEPALIVE_MS   2000u
#define RETRY_MS       2000u            /* odstęp między próbami połączenia */
#define LIVE_PER_TICK  2u               /* odczytów z listy na takt (gdy ekran Odczyty widoczny) */

static os_mutex_t lock;

/* Konfiguracja (konsola → zadanie). gen rośnie przy każdej zmianie: zadanie zaczyna od nowa. */
static bool     active;
static uint32_t gen;
static char     cfg_ip[16];             /* pusty = wykrywanie po UDP */
static uint16_t cfg_port = HSFZ_PORT_DIAG;

/* Stan łącza (zadanie → wszyscy). */
static bool     up;
static char     link_source[32] = "HSFZ";
static char     link_status[48] = "";

/* Zlecenia: zwykłe zmienne 32-bitowe — zapis jest niepodzielny, zadanie bmw je kasuje.
 * Odczyty na żywo to „dzierżawa”: ekran odnawia ją co 500 ms, a gdy przestanie (schowany,
 * usunięty, wygaszony wyświetlacz), po LIVE_LEASE_MS auto przestaje być pytane samo. */
#define LIVE_LEASE_MS  1500u
static volatile uint32_t live_until;
static volatile bool scan_req;
static volatile bool dump_req;          /* `bmw odczyty`: przeczytaj wszystko raz i wypisz */

/* Wyniki: robocze (tylko zadanie bmw) i wspólne (pod mutexem). Razem ~7 KB — w SRAM1, bo DTCM
 * (64 KB, tam domyślnie lądują zmienne) jest prawie pełny. Sekcja .sram jest NOLOAD: start jej
 * nie zeruje, więc robi to bmw_link_init(). */
#define IN_SRAM __attribute__((section(".sram")))
static live_t   live_work IN_SRAM, live_shared IN_SRAM;
static uint32_t live_seq;
static scan_t   scan_work IN_SRAM, scan_shared IN_SRAM;
static bmw_scan_state_t scan_st;

void bmw_link_init(void)
{
    memset(&live_work, 0, sizeof live_work);
    memset(&live_shared, 0, sizeof live_shared);
    memset(&scan_work, 0, sizeof scan_work);
    memset(&scan_shared, 0, sizeof scan_shared);
    os_mutex_init(&lock);
}

static void lock_take(void)    { os_mutex_lock(&lock, OS_WAIT_FOREVER); }
static void lock_give(void)    { os_mutex_unlock(&lock); }

/* Wypisanie z zadania bmw: przez app_print, pod blokadą konsoli — jak inne zadania. */
static void say(const char *fmt, ...)
{
    char buf[112];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    app_print(buf);
}

/* Status łącza dla ekranów i — przy zmianie — dla konsoli. */
static void set_status(const char *fmt, const char *arg)
{
    char s[sizeof link_status];
    snprintf(s, sizeof s, fmt, arg);
    lock_take();
    bool changed = strcmp(s, link_status) != 0;
    memcpy(link_status, s, sizeof link_status);
    lock_give();
    if (changed && s[0] != '\0')
        say("bmw: %s\n", s);
}

static bool want_live(void)
{
    return (int32_t)(live_until - os_ticks()) > 0;
}

static bool config_changed(uint32_t my_gen)
{
    return !active || gen != my_gen;
}

/* ---- Zlecenia w trakcie sesji ------------------------------------------------------------ */

/* VIN z bramki — pierwszy test połączenia. */
static bool read_vin(void)
{
    uint8_t req[3];
    diag_resp_t r;
    size_t len = uds_build_read_did(req, sizeof req, UDS_DID_VIN);
    diag_status_t st = diag_request(HSFZ_ADDR_GATEWAY, req, len, &r);
    const uint8_t *vin;
    size_t vin_len;
    if (st == DIAG_OK && uds_read_did_data(r.data, r.len, UDS_DID_VIN, &vin, &vin_len) == 0)
    {
        say("bmw: VIN %.*s\n", (int)vin_len, (const char *)vin);
        return true;
    }
    set_status("VIN: %s", diag_status_name(st));
    return false;
}

static void scan_progress(const char *msg, void *ctx)
{
    (void)ctx;
    lock_take();
    snprintf(scan_st.progress, sizeof scan_st.progress, "%s", msg);
    lock_give();
}

/* Skan pamięci błędów. Zlecenie przychodzi tylko od człowieka (przycisk „Auto stoi — skanuj”
 * albo komenda `bmw skan`), więc potwierdzenie = true; prędkość 0 sprawdza scan_run(). */
static bool do_scan(void)
{
    lock_take();
    scan_st.running = true;
    scan_st.progress[0] = '\0';
    lock_give();

    scan_result_t r = scan_run(true, &scan_work, scan_progress, NULL);

    lock_take();
    scan_shared = scan_work;
    scan_st.running = false;
    scan_st.have = true;
    scan_st.seq++;
    scan_st.done_at = os_ticks();
    lock_give();
    if (r == SCAN_OK)
        say("bmw: skan gotowy, sterownikow %u, %u %s\n", scan_work.n_ecu, scan_work.n_dtc,
            dtc_plural(scan_work.n_dtc));
    else
        say("bmw: skan: %s\n", scan_result_name(r));
    return r != SCAN_LINK;
}

static void live_publish(void)
{
    lock_take();
    live_shared = live_work;
    live_seq++;
    lock_give();
}

/* Jedna pozycja do konsoli (`bmw odczyty`). */
static void say_item(const live_item_t *it)
{
    char val[40], raw[3 * LIVE_RAW_MAX + 1];
    raw[0] = '\0';
    for (unsigned i = 0; i < it->raw_len; i++)
        snprintf(raw + 3 * i, sizeof raw - 3 * i, "%02X ", it->raw[i]);
    switch (it->state)
    {
    case LIVE_OK:
    {
        /* printf z newlib-nano nie formatuje float — liczymy części ręcznie */
        float a = it->value < 0.0f ? -it->value : it->value;
        if (a >= 1000.0f)                       /* float ma ~7 cyfr: tu groszy już nie ma */
        {
            snprintf(val, sizeof val, "%ld %s", (long)(it->value + (it->value >= 0.0f ? 0.5f : -0.5f)),
                     live_unit(it));
            break;
        }
        int32_t c = (int32_t)(it->value * 100.0f + (it->value >= 0.0f ? 0.5f : -0.5f));
        snprintf(val, sizeof val, "%s%ld.%02ld %s", c < 0 ? "-" : "", (long)((c < 0 ? -c : c) / 100),
                 (long)((c < 0 ? -c : c) % 100), live_unit(it));
        break;
    }
    case LIVE_RAW:   snprintf(val, sizeof val, "(bajty)"); break;
    case LIVE_RANGE: snprintf(val, sizeof val, "poza zakresem"); break;
    case LIVE_NRC:   snprintf(val, sizeof val, "7F %02X", it->nrc); break;
    default:         snprintf(val, sizeof val, "brak odp."); break;
    }
    say("  %-36s %-16s %s %02X:%04X %s\n", live_name(it), val, it->pid != NULL ? "OBD" : "hip",
        it->ecu, it->did, raw);
}

static bool do_dump(void)
{
    if (!live_work.discovered && live_discover(&live_work) == DIAG_LINK_LOST)
        return false;
    for (unsigned i = 0; i < live_work.n; i++)
        if (live_read(&live_work, i) == DIAG_LINK_LOST)
            return false;
    live_publish();
    say("bmw: odczyty (DME: %u PID-ow OBD; hip = hipoteza BMW)\n", live_work.obd_count);
    for (unsigned i = 0; i < live_work.n; i++)
        say_item(&live_work.item[i]);
    return true;
}

/* DB32 dla xDrive. false = połączenie zerwane. *db32_on → false, gdy auto odmawia na stałe. */
static bool do_db32(bool *db32_on)
{
    uint8_t req[3];
    size_t req_len = uds_build_read_did(req, sizeof req, LMV_DID_MOMENT);
    diag_resp_t r;
    diag_status_t st = diag_request(HSFZ_ADDR_LMV, req, req_len, &r);
    const uint8_t *data;
    size_t data_len;
    lmv_db32_t m;
    if (st == DIAG_OK && uds_read_did_data(r.data, r.len, LMV_DID_MOMENT, &data, &data_len) == 0
        && lmv_decode_db32(data, data_len, &m) == 0)
    {
        xdrive_state_t s = m.state == LMV_STATE_AWD ? XDRIVE_STATE_AWD
                         : m.state == LMV_STATE_RWD ? XDRIVE_STATE_RWD : XDRIVE_STATE_UNKNOWN;
        xdrive_src_publish(m.actual_nm, s);
        return true;
    }
    if (st == DIAG_LINK_LOST)
        return false;
    if (st == DIAG_NEGATIVE && r.nrc == UDS_NRC_REQUEST_OUT_OF_RANGE)
    {
        xdrive_src_note("LMV nie zna DB32 (7F 22 31)");
        *db32_on = false;               /* inne aplikacje działają dalej */
    }
    else if (st == DIAG_NEGATIVE && uds_nrc_needs_other_session(r.nrc))
    {
        /* Zasada projektu: nie przełączamy sesji (0x10 zakazane) — decyzja właściciela. */
        xdrive_src_note("STOP: odczyt wymaga innej sesji");
        *db32_on = false;
    }
    else
        xdrive_src_note(st == DIAG_NEGATIVE ? uds_nrc_name(r.nrc) : diag_status_name(st));
    return true;
}

/* Pętla połączonej sesji. Wraca, gdy połączenie padło albo zmieniła się konfiguracja. */
static void session(uint32_t my_gen)
{
    uint32_t wake = os_ticks(), last_keepalive = wake;
    unsigned next_live = 0;
    bool db32_on = true;

    while (!config_changed(my_gen))
    {
        if (os_ticks() - last_keepalive >= KEEPALIVE_MS)
        {
            if (diag_tester_present() == DIAG_LINK_LOST)
                return;
            last_keepalive = os_ticks();
        }

        if (scan_req)
        {
            scan_req = false;
            if (!do_scan())
                return;
            wake = os_ticks();          /* skan trwał sekundy — nie nadrabiamy taktów */
            continue;
        }
        if (dump_req)
        {
            dump_req = false;
            if (!do_dump())
                return;
        }
        if (want_live())
        {
            if (!live_work.discovered)
            {
                if (live_discover(&live_work) == DIAG_LINK_LOST)
                    return;
                say("bmw: DME obsluguje %u PID-ow z tabeli, pozycji na liscie: %u\n",
                    live_work.obd_count, live_work.n);
                live_publish();
            }
            else if (live_work.n > 0)
            {
                for (unsigned k = 0; k < LIVE_PER_TICK; k++)
                {
                    if (live_read(&live_work, next_live) == DIAG_LINK_LOST)
                        return;
                    next_live = (next_live + 1u) % live_work.n;
                }
                live_publish();
            }
        }
        if (db32_on && !do_db32(&db32_on))
            return;

        if (os_ticks() - wake >= PERIOD_MS)
            wake = os_ticks();          /* takt się przeciągnął — bez nadrabiania */
        else
            os_delay_until(&wake, PERIOD_MS);
    }
}

void bmw_link_task(void *arg)
{
    (void)arg;
    for (;;)
    {
        if (!active)
        {
            os_delay(200);
            continue;
        }

        lock_take();
        uint32_t my_gen = gen;
        char ip[16];
        memcpy(ip, cfg_ip, sizeof ip);
        uint16_t port = cfg_port;
        lock_give();
        xdrive_src_reset();

        net_info_t ni;
        net_info(&ni);
        if (!ni.link || !ni.dhcp_bound)
        {
            set_status("%s", ni.link ? "czekam na adres z DHCP" : "brak sieci (kabel?)");
            os_delay(500);
            continue;
        }

        if (ip[0] == '\0')
        {
            set_status("%s", "szukam auta (UDP 6811)");
            tr_vehicle_t car;
            if (transport_discover("255.255.255.255", HSFZ_PORT_DISCOVERY, 2000, &car) != TR_OK)
            {
                os_delay(RETRY_MS);
                continue;
            }
            say("bmw: auto %s VIN %s\n", car.ip, car.ident.vin);
            memcpy(ip, car.ip, sizeof ip);
        }

        lock_take();
        snprintf(link_source, sizeof link_source, "HSFZ %s", ip);
        lock_give();
        set_status("łączę z %s", ip);

        if (transport_connect(ip, port, 2000) != TR_OK)
            set_status("brak połączenia z %s", ip);
        else if (read_vin())
        {
            set_status("%s", "");
            lock_take();
            up = true;
            lock_give();
            session(my_gen);
            if (!config_changed(my_gen))
                set_status("%s", "połączenie zerwane");
        }
        lock_take();
        up = false;
        lock_give();
        transport_close();

        if (!config_changed(my_gen))
            os_delay(RETRY_MS);
    }
}

/* ---- Dla ekranów ------------------------------------------------------------------------------ */

bool bmw_link_active(void) { return active; }
bool bmw_link_up(void)     { return up; }

void bmw_link_info(char *source, size_t source_len, char *status, size_t status_len)
{
    lock_take();
    if (source != NULL)
        snprintf(source, source_len, "%s", link_source);
    if (status != NULL)
        snprintf(status, status_len, "%s", active ? link_status : "nie połączono (konsola: bmw ip …)");
    lock_give();
}

void bmw_link_want_live(bool on) { live_until = on ? os_ticks() + LIVE_LEASE_MS : os_ticks(); }
void bmw_link_request_scan(void) { scan_req = true; }

uint32_t bmw_link_live(live_t *out)
{
    lock_take();
    if (out != NULL)
        *out = live_shared;
    uint32_t s = live_seq;
    lock_give();
    return s;
}

void bmw_link_scan_state(bmw_scan_state_t *st, scan_t *out)
{
    lock_take();
    *st = scan_st;
    st->running = st->running || scan_req;   /* zlecony, ale jeszcze nie zaczęty — też „trwa” */
    if (out != NULL)
        *out = scan_shared;
    lock_give();
}

/* ---- Konsola (zadanie konsola trzyma blokadę konsoli — printf wolno) ------------------------------ */

static void connect_to(const char *ip, uint16_t port)
{
    lock_take();
    snprintf(cfg_ip, sizeof cfg_ip, "%s", ip);
    cfg_port = port;
    active = true;
    gen++;
    link_status[0] = '\0';
    snprintf(link_source, sizeof link_source, "HSFZ %s", ip[0] ? ip : "(szukam)");
    live_work.discovered = false;       /* inne auto (albo symulator) — mapy PID-ów od nowa */
    lock_give();
}

static void print_scan(void)
{
    static scan_t s IN_SRAM;            /* ~1,5 KB — nie na stosie konsoli; zapisany przed odczytem */
    bmw_scan_state_t st;
    bmw_link_scan_state(&st, &s);
    if (!st.have)
    {
        printf("bmw: jeszcze nie bylo skanu (bmw skan)\n");
        return;
    }
    if (s.result != SCAN_OK)
    {
        printf("bmw: ostatni skan: %s\n", scan_result_name(s.result));
        return;
    }
    printf("bmw: sterownikow %u (%s), %u %s\n", s.n_ecu, s.functional ? "adres 0xDF" : "po kolei",
           s.n_dtc, dtc_plural(s.n_dtc));
    for (unsigned e = 0; e < s.n_ecu; e++)
    {
        const char *name = dtc_ecu_name(s.ecu[e].addr);
        if (s.ecu[e].nrc)
        {
            printf("  0x%02X %s: odmowa 7F 19 %02X\n", s.ecu[e].addr, name ? name : "?", s.ecu[e].nrc);
            continue;
        }
        printf("  0x%02X %s: %u %s\n", s.ecu[e].addr, name ? name : "?", s.ecu[e].n_dtc,
               dtc_plural(s.ecu[e].n_dtc));
        for (unsigned i = 0; i < s.n_dtc; i++)
            if (s.dtc[i].ecu == s.ecu[e].addr)
                printf("      %06lX  %s (status %02X)\n", (unsigned long)s.dtc[i].dtc.code,
                       dtc_status_label(s.dtc[i].dtc.status), s.dtc[i].dtc.status);
    }
}

void bmw_link_command(const char *arg)
{
    if (strncmp(arg, "ip ", 3) == 0)
    {
        char ip[16];
        unsigned port = HSFZ_PORT_DIAG;
        if (sscanf(arg + 3, "%15s %u", ip, &port) >= 1)
        {
            connect_to(ip, (uint16_t)port);
            printf("bmw: HSFZ %s:%u\n", ip, port);
        }
    }
    else if (strcmp(arg, "szukaj") == 0)
    {
        connect_to("", HSFZ_PORT_DIAG);
        printf("bmw: HSFZ, wykrywanie po UDP\n");
    }
    else if (strcmp(arg, "rozlacz") == 0)
    {
        lock_take();
        active = false;
        gen++;
        lock_give();
        printf("bmw: rozlaczono, xDrive z symulatora na plytce\n");
    }
    else if (strcmp(arg, "stan") == 0)
    {
        char src[32], status[48];
        bmw_link_info(src, sizeof src, status, sizeof status);
        printf("bmw: %s, %s%s%s; odczyty na zywo: %s\n", active ? src : "wylaczone",
               up ? "polaczono" : "brak polaczenia", status[0] ? ", " : "", status, want_live() ? "tak" : "nie");
    }
    else if (strcmp(arg, "skan") == 0)
    {
        if (!up)
        {
            printf("bmw: brak polaczenia z autem\n");
            return;
        }
        /* Komendę wpisuje człowiek — to jest potwierdzenie postoju. Prędkość sprawdzi skan. */
        scan_req = true;
        printf("bmw: skan zlecony (najpierw predkosc z DME, tylko 0 km/h)\n");
    }
    else if (strcmp(arg, "bledy") == 0)
        print_scan();
    else if (strcmp(arg, "odczyty") == 0)
    {
        if (!up)
        {
            printf("bmw: brak polaczenia z autem\n");
            return;
        }
        dump_req = true;
        printf("bmw: czytam wszystkie odczyty...\n");
    }
    else
        printf("bmw: ip A.B.C.D [port] | szukaj | rozlacz | stan | skan | bledy | odczyty\n");
}
