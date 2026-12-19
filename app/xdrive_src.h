/*
 * xdrive_src.h — źródło danych dla ekranu xDrive (projekt ~/projekty/xdrive).
 *
 * Ekran (app/ui/ui_xdrive.c) dostaje gotowy odczyt i nie wie, skąd on przyszedł
 * (xdrive/docs/00-zalozenia.md, „Architektura”). Dwa tryby:
 *   SYM — symulator liczony na płytce (ten sam profil jazdy co sim/hsfz_sim.py),
 *   NET — zadanie `xdrive` czyta auto (albo symulator na laptopie) po HSFZ:
 *         VIN raz, potem 22 DB 32 do LMV co 100 ms, 3E 80 co 2 s.
 * Na starcie: SYM. Przełączanie komendą konsoli `xdrive ...`.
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
    char           source[32];          /* skąd dane: „symulator na płytce”, „HSFZ 10.0.0.5” */
    char           status[48];          /* co się dzieje, gdy danych brak („łączę…”, „LMV nie zna DB32”) */
} xdrive_sample_t;

#define XDRIVE_PERIOD_MS 100u           /* odczyt co 100 ms (etap 5 w założeniach) */
#define XDRIVE_STALE_MS  500u           /* starszy odczyt = „Brak danych” */

void xdrive_src_init(void);             /* przed startem zadań */
void xdrive_src_get(xdrive_sample_t *out);

/*
 * Komenda konsoli `xdrive ...`. Wolno z innego zadania.
 *   sym | brak | tyl | 4x4 | moment N   symulator na płytce
 *   ip A.B.C.D [port]                    HSFZ pod wskazany adres (np. laptop z sim/hsfz_sim.py)
 *   szukaj                               HSFZ: wykrywanie po UDP (broadcast na 6811)
 *   stan                                 co robi zadanie xdrive
 */
void xdrive_src_command(const char *arg);

/* Funkcja zadania `xdrive` (klient HSFZ). arg nieużywany. */
void xdrive_task(void *arg);

#endif /* XDRIVE_SRC_H */
