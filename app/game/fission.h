/*
 * fission.h — logika gry „Rozszczepienie”: reakcja łańcuchowa na kratce (docs/08, rozdz. 10).
 *
 * Zasady:
 *   - gracze na zmianę kładą kulkę na pustym polu albo na swoim,
 *   - pole ma „masę krytyczną” = liczba sąsiadów (róg 2, brzeg 3, środek 4),
 *   - pole, które ją osiągnie, rozpada się: oddaje po kulce każdemu sąsiadowi,
 *     a sąsiedzi (także cudzy!) przechodzą na stronę wybuchającego,
 *   - to może przepełnić sąsiadów — i tak dalej: reakcja łańcuchowa,
 *   - kto po swoim pierwszym ruchu straci wszystkie kulki, odpada; wygrywa ostatni.
 *
 * Czyste C — bez LVGL i bez RTOS-a. Ekran (app/ui/ui_game.c) tylko rysuje stan
 * i woła fis_step() co ~0,1 s, żeby reakcję było widać fala po fali.
 */
#ifndef FISSION_H
#define FISSION_H

#include <stdbool.h>
#include <stdint.h>

#define FIS_COLS        9
#define FIS_ROWS        6
#define FIS_CELLS       (FIS_COLS * FIS_ROWS)   /* 54 — mieści się w masce uint64_t */
#define FIS_MAX_PLAYERS 4
#define FIS_NOBODY      (-1)
#define FIS_MAX_WAVES   500u    /* bezpiecznik: dłuższa reakcja = wygrywa ten, kto ją wywołał */

typedef struct {
    uint8_t  count[FIS_CELLS];  /* kulki na polu (pole i = wiersz * FIS_COLS + kolumna) */
    int8_t   owner[FIS_CELLS];  /* czyje pole, FIS_NOBODY = puste */
    uint8_t  players;           /* 2..FIS_MAX_PLAYERS */
    uint8_t  turn;              /* czyj ruch (w trakcie reakcji: kto ją wywołał) */
    uint8_t  moved;             /* bitmapa: kto wykonał już pierwszy ruch */
    int8_t   winner;            /* FIS_NOBODY = gra trwa */
    int8_t   last;              /* ostatnio zajęte pole (do podświetlenia), -1 = brak */
    uint16_t waves;             /* fale w bieżącej reakcji */
    uint16_t moves;             /* ruchy od początku gry */
    uint64_t exploded;          /* pola, które rozpadły się w ostatniej fali (bit = pole) */
} fis_game_t;

void fis_new(fis_game_t *g, unsigned players);

/* Masa krytyczna pola: tyle kulek je rozsadza. */
unsigned fis_critical(unsigned cell);

/* Czy gracz `turn` może teraz położyć kulkę na `cell`. */
bool fis_can_place(const fis_game_t *g, unsigned cell);

/* Kładzie kulkę gracza `turn`. Nie rozpoczyna reakcji — do tego fis_step(). */
bool fis_place(fis_game_t *g, unsigned cell);

/* Jedna fala reakcji: wszystkie przepełnione pola rozpadają się naraz.
 * Zwraca liczbę rozpadów (0 = plansza stabilna albo koniec gry). */
unsigned fis_step(fis_game_t *g);

/* Cała reakcja od razu, bez animacji (komputer liczy tak warianty). */
void fis_resolve(fis_game_t *g);

/* Po reakcji: ruch przechodzi do następnego gracza, który jeszcze gra. */
void fis_end_turn(fis_game_t *g);

unsigned fis_orbs(const fis_game_t *g, unsigned player);     /* kulki gracza */
bool     fis_alive(const fis_game_t *g, unsigned player);    /* jeszcze w grze? */

/* Ruch komputera za gracza `turn`: sprawdza każdy swój ruch i każdą odpowiedź
 * przeciwnika (2 posunięcia w przód). `seed` losuje kolejność — przy równych
 * ocenach komputer nie gra zawsze tak samo. `positions` (może być NULL):
 * ile pozycji ocenił. Zwraca pole, -1 = brak ruchu. */
int fis_ai_move(const fis_game_t *g, uint32_t seed, uint32_t *positions);

#endif /* FISSION_H */
