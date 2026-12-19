/*
 * xdrive_src.c — odczyty momentu na przednią oś: symulator na płytce albo auto (opis: xdrive_src.h).
 *
 * Kto co robi:
 *   zadanie gui     — xdrive_src_get(): kopia ostatniego odczytu,
 *   zadanie bmw     — xdrive_src_publish() / _note() / _reset(): odczyty DB32 z auta (app/bmw_link.c),
 *   zadanie konsola — xdrive_src_command(): polecenia symulatora.
 * Wspólne dane chroni mutex `lock` — trzymany tylko na czas kopiowania kilkudziesięciu bajtów.
 */
#include "xdrive_src.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "bmw_link.h"
#include "os.h"

static os_mutex_t lock;

/* Ostatni odczyt z auta (zadanie bmw → gui). */
static bool           net_valid;
static uint32_t       net_seq, net_at;
static float          net_nm;
static xdrive_state_t net_state;
static char           net_note[48] = "";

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
    if (!bmw_link_active())
    {
        sim_get(out, now);
        return;
    }
    bmw_link_info(out->source, sizeof out->source, out->status, sizeof out->status);
    os_mutex_lock(&lock, OS_WAIT_FOREVER);
    out->valid = net_valid;
    out->seq = net_seq;
    out->age_ms = net_valid ? now - net_at : UINT32_MAX;
    out->front_nm = net_nm;
    out->state = net_state;
    if (net_note[0] != '\0' && out->status[0] == '\0')
        memcpy(out->status, net_note, sizeof out->status);   /* łącze działa, ale DB32 nie */
    os_mutex_unlock(&lock);
}

void xdrive_src_publish(float front_nm, xdrive_state_t state)
{
    os_mutex_lock(&lock, OS_WAIT_FOREVER);
    net_valid = true;
    net_seq++;
    net_at = os_ticks();
    net_nm = front_nm;
    net_state = state;
    net_note[0] = '\0';
    os_mutex_unlock(&lock);
}

void xdrive_src_note(const char *status)
{
    os_mutex_lock(&lock, OS_WAIT_FOREVER);
    snprintf(net_note, sizeof net_note, "%s", status);
    os_mutex_unlock(&lock);
}

void xdrive_src_reset(void)
{
    os_mutex_lock(&lock, OS_WAIT_FOREVER);
    net_valid = false;
    net_note[0] = '\0';
    os_mutex_unlock(&lock);
}

/* ---- Konsola ----------------------------------------------------------------------------- */

void xdrive_src_command(const char *arg)
{
    /* Polecenia łącza z czasów, gdy było tylko xDrive — teraz `bmw …`. */
    if (strncmp(arg, "ip ", 3) == 0 || strcmp(arg, "szukaj") == 0 || strcmp(arg, "stan") == 0)
    {
        bmw_link_command(arg);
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
    if (bmw_link_active())
        bmw_link_command("rozlacz");    /* polecenie symulatora = wracamy do symulatora */
    printf("xdrive: symulator na plytce, %s%s%s\n", outage ? "BRAK DANYCH " : "", rwd ? "sam tyl " : "4x4 ",
           fixed ? "staly moment" : "profil jazdy");
}
