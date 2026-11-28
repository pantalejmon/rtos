/*
 * syslog.c — dziennik systemu w pamięci (opis w syslog.h, docs/08 rozdz. 11).
 *
 * Kto pisze: każde zadanie, które woła printf (większość pod con_mutex, ale nie
 * wszystkie — np. assert lwIP), więc bufor chroni sekcja krytyczna z port.h
 * (BASEPRI). Jest krótka: kopiowanie kilkudziesięciu bajtów, bez czekania.
 * Kto czyta: zadanie gui — kopiuje linię pod tą samą sekcją krytyczną.
 */
#include "syslog.h"

#include <string.h>

#include "os.h"
#include "port.h"

/* 256 × 128 B = 32 KB: do SRAM1, nie do zapchanego DTCM. Sekcja .sram nie jest
 * zerowana przy starcie — nie szkodzi: liczy się tylko to, co zapisaliśmy
 * (linie o numerach od next − SYSLOG_LINES do next − 1). */
static syslog_line_t lines[SYSLOG_LINES] __attribute__((section(".sram")));
static uint32_t      next;              /* numer następnej linii */

/* Linia w budowie (printf często przychodzi kawałkami, np. "%s" po "%d"). */
static char     cur[SYSLOG_LINE_MAX + 1u];
static uint8_t  cur_len;
static uint32_t cur_ms;

static void commit(const char *text, uint8_t len, uint32_t ms, uint8_t kind)
{
    syslog_line_t *l = &lines[next % SYSLOG_LINES];
    l->seq = next;
    l->ms = ms;
    l->kind = kind;
    l->len = len;
    memcpy(l->text, text, len);
    l->text[len] = '\0';
    next++;
}

void syslog_write(const char *buf, size_t len)
{
    uint32_t s = port_enter_critical();
    for (size_t i = 0; i < len; i++)
    {
        char c = buf[i];
        if (c == '\r')
            continue;                   /* „\r\n” z terminala: wystarczy '\n' */
        if (c == '\n')
        {
            commit(cur, cur_len, cur_ms, SYSLOG_OUT);
            cur_len = 0;
            continue;
        }
        if (cur_len == 0u)
            cur_ms = os_ticks() * (1000u / OS_TICK_HZ);   /* czas pierwszego znaku linii */
        if (c == '\t')
            c = ' ';
        cur[cur_len++] = c;
        if (cur_len == SYSLOG_LINE_MAX)
        {
            commit(cur, cur_len, cur_ms, SYSLOG_OUT);   /* za długa: reszta w następnej */
            cur_len = 0;
        }
    }
    port_exit_critical(s);
}

void syslog_input(const char *line)
{
    size_t n = strlen(line);
    if (n > SYSLOG_LINE_MAX)
        n = SYSLOG_LINE_MAX;
    uint32_t s = port_enter_critical();
    commit(line, (uint8_t)n, os_ticks() * (1000u / OS_TICK_HZ), SYSLOG_IN);
    port_exit_critical(s);
}

uint32_t syslog_next(void)
{
    return next;                        /* odczyt 32 bitów: atomowy */
}

bool syslog_get(uint32_t seq, syslog_line_t *out)
{
    bool ok = false;
    uint32_t s = port_enter_critical();
    if (seq < next && next - seq <= SYSLOG_LINES)
    {
        *out = lines[seq % SYSLOG_LINES];
        ok = true;
    }
    port_exit_critical(s);
    return ok;
}
