/*
 * bmw_link.h — jedno połączenie z autem (HSFZ przez ENET) dla wszystkich aplikacji BMW.
 *
 * Zadanie `bmw` trzyma połączenie i po kolei wykonuje zlecenia ekranów (docs/09):
 *   xDrive  — 22 DB 32 do LMV co 100 ms (zawsze, gdy połączone),
 *   Odczyty — PID-y OBD z DME i hipotezy BMW, tylko gdy ekran jest widoczny,
 *   Błędy   — skan pamięci błędów na żądanie, tylko na postoju (0 km/h + potwierdzenie).
 * Protokół, biała lista i logika skanu/odczytów: biblioteka bmw (kod z ~/projekty/xdrive).
 *
 * Bez połączenia (domyślnie po starcie) xDrive bierze dane z symulatora na płytce.
 */
#ifndef BMW_LINK_H
#define BMW_LINK_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "live.h"
#include "scan.h"

void bmw_link_init(void);               /* przed startem zadań */
void bmw_link_task(void *arg);          /* funkcja zadania `bmw` */

/* Komenda konsoli `bmw …` (ip, szukaj, rozlacz, stan, skan, bledy, odczyty). Z zadania konsola. */
void bmw_link_command(const char *arg);

/* Czy łącze jest włączone (tryb HSFZ). false = xDrive z symulatora na płytce. */
bool bmw_link_active(void);
/* Czy jest połączenie z autem i VIN przeczytany. */
bool bmw_link_up(void);
/* Skąd dane („HSFZ 10.0.0.135”) i co robi łącze („łączę…”, pusty gdy działa). */
void bmw_link_info(char *source, size_t source_len, char *status, size_t status_len);

/* ---- Zlecenia z ekranów (zadanie gui) ---- */

void bmw_link_want_live(bool on);       /* ekran Odczyty widoczny — odnawiać co < 1,5 s */
void bmw_link_request_scan(void);       /* człowiek potwierdził postój przyciskiem */

/* ---- Wyniki (kopie pod mutexem) ---- */

/* Kopia listy odczytów; zwraca numer zmiany (rośnie po każdym nowym odczycie). */
uint32_t bmw_link_live(live_t *out);

typedef struct
{
    bool     running;
    bool     have;                      /* był choć jeden skan */
    uint32_t seq;                       /* rośnie po każdym zakończonym skanie */
    uint32_t done_at;                   /* os_ticks() końca skanu */
    char     progress[48];
} bmw_scan_state_t;

/* Stan skanu; gdy out != NULL — także kopia ostatniego wyniku. */
void bmw_link_scan_state(bmw_scan_state_t *st, scan_t *out);

#endif /* BMW_LINK_H */
