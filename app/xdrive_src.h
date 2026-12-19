/*
 * xdrive_src.h — źródło danych dla ekranu xDrive (projekt ~/projekty/xdrive).
 *
 * Ekran (app/ui/ui_xdrive.c) dostaje gotowy odczyt i nie wie, skąd on przyszedł
 * (docs/00-zalozenia.md w projekcie xdrive, „Architektura”). Teraz źródłem jest
 * symulator liczony na płytce — ten sam profil jazdy co sim/hsfz_sim.py.
 * Później w tym miejscu stanie klient HSFZ na lwIP (etap 5), a ekran się nie zmieni.
 */
#ifndef XDRIVE_SRC_H
#define XDRIVE_SRC_H

#include <stdbool.h>
#include <stdint.h>

typedef enum {
    XDRIVE_STATE_UNKNOWN,
    XDRIVE_STATE_AWD,                   /* LMV aktywny (kwalifikator 0x20/0x21) */
    XDRIVE_STATE_RWD,                   /* LMV wyłączony, sam tył (0xE8) */
} xdrive_state_t;

typedef struct {
    bool           valid;               /* był jakikolwiek odczyt */
    uint32_t       seq;                 /* numer odczytu: rośnie z każdym nowym */
    uint32_t       age_ms;              /* ile temu przyszedł ostatni odczyt */
    float          front_nm;            /* moment na przednią oś */
    xdrive_state_t state;
    const char    *source;              /* skąd dane — pokazujemy na ekranie */
} xdrive_sample_t;

#define XDRIVE_PERIOD_MS 100u           /* odczyt co 100 ms (etap 5 w założeniach) */
#define XDRIVE_STALE_MS  500u           /* starszy odczyt = „Brak danych” */

void xdrive_src_get(xdrive_sample_t *out);

/* Komenda konsoli `xdrive ...`: sym | brak | tyl | 4x4 | moment N. Wolno z innego zadania. */
void xdrive_src_command(const char *arg);

#endif /* XDRIVE_SRC_H */
