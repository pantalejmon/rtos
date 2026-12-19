/*
 * xdrive_src.c — symulowane odczyty momentu na przednią oś (opis: xdrive_src.h).
 *
 * Profil jak w symulatorze PC (sim/hsfz_sim.py w projekcie xdrive), cykl 12 s:
 *   0–1,5 s ruszanie (moment rośnie do 350 Nm), 1,5–4 s zanik,
 *   4–10 s jazda ze stałą prędkością (15 ± 10 Nm), 10–12 s hamowanie silnikiem (−2 Nm).
 * Bez biblioteki matematycznej: zanik i falowanie przybliżone wielomianami.
 *
 * Komendy z konsoli zmieniają zwykłe zmienne 32-bitowe (zapis jest niepodzielny),
 * a odczyt robi zadanie gui — mutex nie jest potrzebny.
 */
#include "xdrive_src.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "os.h"

static volatile bool    outage;         /* `xdrive brak`: odczyty przestają przychodzić */
static volatile bool    rwd;            /* `xdrive tyl`: LMV wyłączony */
static volatile bool    fixed;          /* `xdrive moment N` */
static volatile int32_t fixed_q;        /* stały moment w ćwiartkach Nm (raw jak w DB32) */
static uint32_t         last_seq;       /* ostatni odczyt przed awarią */

/* Szum ±1,5 Nm, zawsze ten sam dla danego numeru odczytu. */
static float noise(uint32_t seq)
{
    uint32_t h = seq * 2654435761u;
    return (float)((h >> 16) & 1023u) * (3.0f / 1023.0f) - 1.5f;
}

/* Fala trójkątna w zakresie −1..1 o okresie 9 s — zamiast sinusa. */
static float wave(uint32_t ms)
{
    float p = (float)(ms % 9000u) / 9000.0f;          /* 0..1 */
    return p < 0.5f ? 4.0f * p - 1.0f : 3.0f - 4.0f * p;
}

static float profile_nm(uint32_t ms, uint32_t seq)
{
    if (rwd)
        return -2.0f + noise(seq) / 3.0f;
    float phase = (float)(ms % 12000u) / 1000.0f;     /* s */
    float base;
    if (phase < 1.5f)
        base = 350.0f * phase / 1.5f;
    else if (phase < 4.0f)
    {
        float u = 1.0f - (phase - 1.5f) / 2.5f;       /* 1 → 0 */
        base = 350.0f * u * u * u;                    /* szybki zanik, jak exp */
    }
    else if (phase < 10.0f)
        base = 15.0f + 10.0f * wave(ms);
    else
        base = -2.0f;
    return base + noise(seq);
}

void xdrive_src_get(xdrive_sample_t *out)
{
    uint32_t now = os_ticks();                        /* 1 tick = 1 ms */
    uint32_t seq = now / XDRIVE_PERIOD_MS;            /* odczyt co 100 ms */

    if (outage)
        seq = last_seq;                               /* nic nowego nie przychodzi */
    else
        last_seq = seq;

    uint32_t at = seq * XDRIVE_PERIOD_MS;             /* kiedy przyszedł ten odczyt */
    out->valid = true;
    out->seq = seq;
    out->age_ms = now - at;
    out->front_nm = fixed ? (float)fixed_q * 0.25f : profile_nm(at, seq);
    out->state = rwd ? XDRIVE_STATE_RWD : XDRIVE_STATE_AWD;
    out->source = "symulator na płytce";
}

void xdrive_src_command(const char *arg)
{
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
        printf("xdrive: sym | brak | tyl | 4x4 | moment N\n");
        return;
    }
    printf("xdrive: %s%s%s\n", outage ? "BRAK DANYCH " : "", rwd ? "sam tyl " : "4x4 ",
           fixed ? "staly moment" : "profil jazdy");
}
