/*
 * xdrive_src.c — odczyty momentu na przednią oś: symulator albo HSFZ (opis: xdrive_src.h).
 *
 * Kto co robi:
 *   zadanie gui     — xdrive_src_get(): kopia ostatniego odczytu,
 *   zadanie konsola — xdrive_src_command(): zmiana trybu i adresu,
 *   zadanie xdrive  — xdrive_task(): klient HSFZ, wpisuje nowe odczyty.
 * Wspólne dane chroni mutex `lock` — trzymany tylko na czas kopiowania kilkudziesięciu bajtów.
 *
 * Protokół i bezpieczeństwo są w bibliotece bmw (kod z ~/projekty/xdrive):
 * diag_request() wysyła przez transport lwIP, a ten przepuszcza tylko 0x22/0x19/0x3E.
 */
#include "xdrive_src.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "app.h"
#include "diag.h"
#include "hsfz.h"
#include "lmv.h"
#include "net.h"
#include "os.h"
#include "transport.h"
#include "uds.h"

#define KEEPALIVE_MS   2000u
#define RETRY_MS       2000u            /* odstęp między próbami połączenia */

typedef enum { MODE_SYM, MODE_NET } xd_mode_t;

static os_mutex_t lock;

/* Konfiguracja (konsola → zadanie). gen rośnie przy każdej zmianie: zadanie zaczyna od nowa. */
static xd_mode_t mode = MODE_SYM;
static uint32_t gen;
static char     cfg_ip[16];             /* pusty = wykrywanie po UDP */
static uint16_t cfg_port = HSFZ_PORT_DIAG;

/* Ostatni odczyt z sieci (zadanie → gui). */
static bool           net_valid;
static uint32_t       net_seq, net_at;
static float          net_nm;
static xdrive_state_t net_state;
static char           net_source[32] = "HSFZ";
static char           net_status[48] = "";

/* Symulator na płytce: zwykłe zmienne 32-bitowe, zapis jest niepodzielny. */
static volatile bool    outage;         /* `xdrive brak`: odczyty przestają przychodzić */
static volatile bool    rwd;            /* `xdrive tyl`: LMV wyłączony */
static volatile bool    fixed;          /* `xdrive moment N` */
static volatile int32_t fixed_q;        /* stały moment w ćwiartkach Nm (raw jak w DB32) */
static uint32_t         last_seq;       /* ostatni odczyt przed awarią */

void xdrive_src_init(void)
{
    os_mutex_init(&lock);
}

/* Wypisanie z zadania xdrive: przez app_print, pod blokadą konsoli — jak inne zadania.
 * (Komendy konsoli używają printf: konsola trzyma już tę blokadę.) */
static void say(const char *fmt, ...)
{
    char buf[96];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    app_print(buf);
}

/* ---- Symulator na płytce ------------------------------------------------------------
 * Profil jak w sim/hsfz_sim.py, cykl 12 s: 0–1,5 s ruszanie (do 350 Nm), 1,5–4 s zanik,
 * 4–10 s jazda (15 ± 10 Nm), 10–12 s hamowanie silnikiem (−2 Nm). Bez biblioteki
 * matematycznej: zanik i falowanie przybliżone wielomianami. */

static float noise(uint32_t seq)        /* ±1,5 Nm, zawsze ten sam dla danego odczytu */
{
    uint32_t h = seq * 2654435761u;
    return (float)((h >> 16) & 1023u) * (3.0f / 1023.0f) - 1.5f;
}

static float wave(uint32_t ms)          /* trójkąt −1..1, okres 9 s — zamiast sinusa */
{
    float p = (float)(ms % 9000u) / 9000.0f;
    return p < 0.5f ? 4.0f * p - 1.0f : 3.0f - 4.0f * p;
}

static float profile_nm(uint32_t ms, uint32_t seq)
{
    if (rwd)
        return -2.0f + noise(seq) / 3.0f;
    float phase = (float)(ms % 12000u) / 1000.0f;
    float base;
    if (phase < 1.5f)
        base = 350.0f * phase / 1.5f;
    else if (phase < 4.0f)
    {
        float u = 1.0f - (phase - 1.5f) / 2.5f;
        base = 350.0f * u * u * u;
    }
    else if (phase < 10.0f)
        base = 15.0f + 10.0f * wave(ms);
    else
        base = -2.0f;
    return base + noise(seq);
}

static void sim_get(xdrive_sample_t *out, uint32_t now)
{
    uint32_t seq = now / XDRIVE_PERIOD_MS;
    if (outage)
        seq = last_seq;                 /* nic nowego nie przychodzi */
    else
        last_seq = seq;
    uint32_t at = seq * XDRIVE_PERIOD_MS;
    out->valid = true;
    out->seq = seq;
    out->age_ms = now - at;
    out->front_nm = fixed ? (float)fixed_q * 0.25f : profile_nm(at, seq);
    out->state = rwd ? XDRIVE_STATE_RWD : XDRIVE_STATE_AWD;
    strcpy(out->source, "symulator na płytce");
    out->status[0] = '\0';
}

void xdrive_src_get(xdrive_sample_t *out)
{
    uint32_t now = os_ticks();
    os_mutex_lock(&lock, OS_WAIT_FOREVER);
    if (mode == MODE_SYM)
        sim_get(out, now);
    else
    {
        out->valid = net_valid;
        out->seq = net_seq;
        out->age_ms = net_valid ? now - net_at : UINT32_MAX;
        out->front_nm = net_nm;
        out->state = net_state;
        memcpy(out->source, net_source, sizeof(out->source));
        memcpy(out->status, net_status, sizeof(out->status));
    }
    os_mutex_unlock(&lock);
}

/* ---- Zadanie xdrive: klient HSFZ ----------------------------------------------------- */

/* Status dla ekranu i — przy zmianie — dla konsoli. */
static void set_status(const char *fmt, const char *arg)
{
    char s[sizeof net_status];
    snprintf(s, sizeof s, fmt, arg);
    os_mutex_lock(&lock, OS_WAIT_FOREVER);
    bool changed = strcmp(s, net_status) != 0;
    memcpy(net_status, s, sizeof net_status);
    os_mutex_unlock(&lock);
    if (changed)
        say("xdrive: %s\n", s);
}

static bool config_changed(uint32_t my_gen)
{
    return mode != MODE_NET || gen != my_gen;
}

static xdrive_state_t state_of(lmv_state_t s)
{
    return s == LMV_STATE_AWD ? XDRIVE_STATE_AWD : s == LMV_STATE_RWD ? XDRIVE_STATE_RWD
                                                                      : XDRIVE_STATE_UNKNOWN;
}

/* VIN z bramki — pierwszy test połączenia. false = trzeba połączyć się od nowa. */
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
        say("xdrive: VIN %.*s\n", (int)vin_len, (const char *)vin);
        return true;
    }
    set_status("VIN: %s", diag_status_name(st));
    return false;
}

/*
 * Odczyty DB32 co 100 ms, dopóki konfiguracja się nie zmieni.
 * Zwraca true, gdy warto połączyć się ponownie, false — gdy trzeba czekać na decyzję
 * (auto nie zna DB32 albo odczyt wymaga innej sesji).
 */
static bool poll_db32(uint32_t my_gen)
{
    uint8_t req[3];
    size_t req_len = uds_build_read_did(req, sizeof req, LMV_DID_MOMENT);
    uint32_t wake = os_ticks(), last_keepalive = wake;
    uint32_t ok_count = 0;

    while (!config_changed(my_gen))
    {
        if (os_ticks() - last_keepalive >= KEEPALIVE_MS)
        {
            if (diag_tester_present() == DIAG_LINK_LOST)
                return true;
            last_keepalive = os_ticks();
        }

        diag_resp_t r;
        diag_status_t st = diag_request(HSFZ_ADDR_LMV, req, req_len, &r);
        if (st == DIAG_OK)
        {
            const uint8_t *data;
            size_t data_len;
            lmv_db32_t m;
            if (uds_read_did_data(r.data, r.len, LMV_DID_MOMENT, &data, &data_len) == 0
                && lmv_decode_db32(data, data_len, &m) == 0)
            {
                os_mutex_lock(&lock, OS_WAIT_FOREVER);
                net_valid = true;
                net_seq++;
                net_at = os_ticks();
                net_nm = m.actual_nm;
                net_state = state_of(m.state);
                net_status[0] = '\0';
                os_mutex_unlock(&lock);
                if (ok_count++ == 0)
                    say("xdrive: pierwszy odczyt DB32, surowo %d (x 0,25 Nm)\n", (int)m.actual_raw);
            }
            else
                set_status("%s", "DB32: za krótka odpowiedź");
        }
        else if (st == DIAG_NEGATIVE && r.nrc == UDS_NRC_REQUEST_OUT_OF_RANGE)
        {
            set_status("%s", "LMV nie zna DB32 (7F 22 31)");
            return false;
        }
        else if (st == DIAG_NEGATIVE && uds_nrc_needs_other_session(r.nrc))
        {
            /* Zasada projektu: nie przełączamy sesji (0x10 zakazane) — decyzja właściciela. */
            set_status("%s", "STOP: odczyt wymaga innej sesji");
            return false;
        }
        else if (st == DIAG_LINK_LOST)
        {
            set_status("%s", "połączenie zerwane");
            return true;
        }
        else
            set_status("DB32: %s", st == DIAG_NEGATIVE ? uds_nrc_name(r.nrc) : diag_status_name(st));

        /* Stały okres 100 ms; gdy odczyt trwał dłużej (np. 7F 78), nie nadrabiamy zaległości. */
        if (os_ticks() - wake >= XDRIVE_PERIOD_MS)
            wake = os_ticks();
        else
            os_delay_until(&wake, XDRIVE_PERIOD_MS);
    }
    return true;
}

/* Czeka, aż zmieni się konfiguracja (np. po „STOP”). */
static void wait_for_change(uint32_t my_gen)
{
    while (!config_changed(my_gen))
        os_delay(200);
}

void xdrive_task(void *arg)
{
    (void)arg;
    for (;;)
    {
        if (mode != MODE_NET)
        {
            os_delay(200);
            continue;
        }

        os_mutex_lock(&lock, OS_WAIT_FOREVER);
        uint32_t my_gen = gen;
        char ip[16];
        memcpy(ip, cfg_ip, sizeof ip);
        uint16_t port = cfg_port;
        net_valid = false;
        os_mutex_unlock(&lock);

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
            say("xdrive: auto %s VIN %s\n", car.ip, car.ident.vin);
            memcpy(ip, car.ip, sizeof ip);
        }

        os_mutex_lock(&lock, OS_WAIT_FOREVER);
        snprintf(net_source, sizeof net_source, "HSFZ %s", ip);
        os_mutex_unlock(&lock);
        set_status("łączę z %s", ip);

        bool again = true;
        if (transport_connect(ip, port, 2000) != TR_OK)
            set_status("brak połączenia z %s", ip);
        else if (read_vin())
            again = poll_db32(my_gen);
        transport_close();

        if (!again)
            wait_for_change(my_gen);
        else if (!config_changed(my_gen))
            os_delay(RETRY_MS);
    }
}

/* ---- Konsola ----------------------------------------------------------------------------- */

static void net_mode(const char *ip, uint16_t port)
{
    os_mutex_lock(&lock, OS_WAIT_FOREVER);
    snprintf(cfg_ip, sizeof cfg_ip, "%s", ip);
    cfg_port = port;
    mode = MODE_NET;
    gen++;
    net_valid = false;
    net_status[0] = '\0';
    snprintf(net_source, sizeof net_source, "HSFZ %s", ip[0] ? ip : "(szukam)");
    os_mutex_unlock(&lock);
}

void xdrive_src_command(const char *arg)
{
    if (strncmp(arg, "ip ", 3) == 0)
    {
        char ip[16];
        unsigned port = HSFZ_PORT_DIAG;
        if (sscanf(arg + 3, "%15s %u", ip, &port) >= 1)
        {
            net_mode(ip, (uint16_t)port);
            printf("xdrive: HSFZ %s:%u\n", ip, port);
        }
        return;
    }
    if (strcmp(arg, "szukaj") == 0)
    {
        net_mode("", HSFZ_PORT_DIAG);
        printf("xdrive: HSFZ, wykrywanie po UDP\n");
        return;
    }
    if (strcmp(arg, "stan") == 0)
    {
        xdrive_sample_t s;
        xdrive_src_get(&s);
        printf("xdrive: %s, %s, odczyt %lu ms temu %s\n", s.source, s.valid ? "sa dane" : "brak danych",
               (unsigned long)(s.valid ? s.age_ms : 0), s.status);
        return;
    }

    /* Reszta: symulator na płytce. */
    if (strcmp(arg, "brak") == 0)
        outage = true;
    else if (strcmp(arg, "sym") == 0)
        outage = fixed = rwd = false;
    else if (strcmp(arg, "tyl") == 0)
        rwd = true;
    else if (strcmp(arg, "4x4") == 0)
        rwd = false;
    else if (strncmp(arg, "moment ", 7) == 0)
    {
        fixed_q = (int32_t)strtol(arg + 7, NULL, 10) * 4;
        fixed = true;
    }
    else
    {
        printf("xdrive: sym | brak | tyl | 4x4 | moment N | ip A.B.C.D [port] | szukaj | stan\n");
        return;
    }
    os_mutex_lock(&lock, OS_WAIT_FOREVER);
    mode = MODE_SYM;
    gen++;
    os_mutex_unlock(&lock);
    printf("xdrive: symulator na plytce, %s%s%s\n", outage ? "BRAK DANYCH " : "", rwd ? "sam tyl " : "4x4 ",
           fixed ? "staly moment" : "profil jazdy");
}
