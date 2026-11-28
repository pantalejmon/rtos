/*
 * syslog.h — dziennik systemu: wszystko, co idzie na konsolę UART, także w pamięci (docs/08, rozdz. 11).
 *
 *   printf → _write → console_output_write (UART, DMA)
 *                   → console_mirror_write → syslog_write → bufor linii
 *                                                             │
 *   aplikacja Dziennik (zadanie gui) ← syslog_get(nr) ────────┘  co 100 ms
 *
 * Bufor to pierścień SYSLOG_LINES linii. Każda linia dostaje kolejny numer
 * (seq) i czas powstania. Czytelnik pamięta numer ostatniej przeczytanej linii
 * i prosi o następne; najstarsze linie po prostu znikają, gdy pierścień się
 * zapełni — piszący nigdy nie czeka na czytającego.
 */
#ifndef SYSLOG_H
#define SYSLOG_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define SYSLOG_LINES     256u           /* tyle ostatnich linii pamiętamy */
#define SYSLOG_LINE_MAX  119u           /* znaków w linii (dłuższa = zawinięta w kolejną) */

typedef enum {
    SYSLOG_OUT,                         /* zwykłe wyjście printf */
    SYSLOG_IN,                          /* komenda wpisana w konsoli */
} syslog_kind_t;

typedef struct {
    uint32_t seq;                       /* numer linii od startu systemu */
    uint32_t ms;                        /* kiedy zaczęła się linia (ms od startu) */
    uint8_t  kind;                      /* syslog_kind_t */
    uint8_t  len;
    char     text[SYSLOG_LINE_MAX + 1u]; /* surowy tekst, z kodami kolorów ANSI */
} syslog_line_t;

/* Dopisz bajty (z printf). Linia trafia do dziennika po '\n'. Wolno z każdego
 * zadania; krótka sekcja krytyczna, więc nigdy nie czeka. */
void syslog_write(const char *buf, size_t len);

/* Dopisz wpisaną komendę jako osobną linię (UART jej nie powtarza — echo
 * robi konsola znak po znaku). */
void syslog_input(const char *line);

/* Numer następnej linii, która powstanie (= ile linii było od startu). */
uint32_t syslog_next(void);

/* Kopia linii nr `seq`. false: tej linii już nie ma (nadpisana) albo jeszcze nie ma. */
bool syslog_get(uint32_t seq, syslog_line_t *out);

#endif /* SYSLOG_H */
