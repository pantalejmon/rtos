/*
 * fission.c — logika gry „Rozszczepienie” (opis zasad w fission.h, docs/08 rozdz. 10).
 */
#include "fission.h"

#include <limits.h>
#include <string.h>

/* ---- Plansza ------------------------------------------------------------- */

static unsigned neighbors(unsigned cell, uint8_t out[4])
{
    unsigned r = cell / FIS_COLS, c = cell % FIS_COLS, n = 0;
    if (r > 0u)
        out[n++] = (uint8_t)(cell - FIS_COLS);
    if (r < FIS_ROWS - 1u)
        out[n++] = (uint8_t)(cell + FIS_COLS);
    if (c > 0u)
        out[n++] = (uint8_t)(cell - 1u);
    if (c < FIS_COLS - 1u)
        out[n++] = (uint8_t)(cell + 1u);
    return n;
}

unsigned fis_critical(unsigned cell)
{
    uint8_t nb[4];
    return neighbors(cell, nb);
}

void fis_new(fis_game_t *g, unsigned players)
{
    memset(g, 0, sizeof *g);
    memset(g->owner, FIS_NOBODY, sizeof g->owner);
    g->players = (uint8_t)(players < 2u ? 2u : players > FIS_MAX_PLAYERS ? FIS_MAX_PLAYERS : players);
    g->winner  = FIS_NOBODY;
    g->last    = -1;
}

unsigned fis_orbs(const fis_game_t *g, unsigned player)
{
    unsigned n = 0;
    for (unsigned i = 0; i < FIS_CELLS; i++)
        if (g->owner[i] == (int8_t)player)
            n += g->count[i];
    return n;
}

/* Przed pierwszym ruchem gracz nie ma kulek, a mimo to gra — inaczej drugi
 * gracz „odpadałby”, zanim w ogóle dotknie planszy. */
bool fis_alive(const fis_game_t *g, unsigned player)
{
    if (!(g->moved & (1u << player)))
        return true;
    return fis_orbs(g, player) > 0u;
}

bool fis_can_place(const fis_game_t *g, unsigned cell)
{
    return g->winner == FIS_NOBODY && cell < FIS_CELLS
        && (g->owner[cell] == FIS_NOBODY || g->owner[cell] == (int8_t)g->turn);
}

bool fis_place(fis_game_t *g, unsigned cell)
{
    if (!fis_can_place(g, cell))
        return false;
    g->count[cell]++;
    g->owner[cell] = (int8_t)g->turn;
    g->moved |= (uint8_t)(1u << g->turn);
    g->last = (int8_t)cell;
    g->waves = 0;
    g->exploded = 0;
    g->moves++;
    return true;
}

/* Został jeden gracz w grze? Sprawdzamy po każdej fali — bez tego reakcja na
 * planszy pełnej kulek jednego koloru krążyłaby w nieskończoność. */
static void check_winner(fis_game_t *g)
{
    int alive = FIS_NOBODY;
    for (unsigned p = 0; p < g->players; p++)
    {
        if (!fis_alive(g, p))
            continue;
        if (alive != FIS_NOBODY)
            return;                     /* co najmniej dwóch — gramy dalej */
        alive = (int)p;
    }
    g->winner = (int8_t)alive;
}

unsigned fis_step(fis_game_t *g)
{
    if (g->winner != FIS_NOBODY)
        return 0;

    /* Najpierw spis wszystkich przepełnionych, potem rozpady — „naraz”.
     * Gdybyśmy rozkładali pole po polu, kulka z pierwszego wybuchu mogłaby
     * rozsadzić sąsiada jeszcze w tej samej fali i animacja byłaby nieczytelna. */
    uint64_t full = 0;
    for (unsigned i = 0; i < FIS_CELLS; i++)
        if (g->count[i] >= fis_critical(i))
            full |= 1ull << i;
    g->exploded = full;
    if (full == 0u)
        return 0;

    unsigned n = 0;
    for (unsigned i = 0; i < FIS_CELLS; i++)
    {
        if (!(full & (1ull << i)))
            continue;
        uint8_t nb[4];
        unsigned k = neighbors(i, nb);
        g->count[i] = (uint8_t)(g->count[i] - k);
        if (g->count[i] == 0u)
            g->owner[i] = FIS_NOBODY;
        for (unsigned j = 0; j < k; j++)
        {
            g->count[nb[j]]++;
            g->owner[nb[j]] = (int8_t)g->turn;   /* rozszczepienie przejmuje sąsiada */
        }
        n++;
    }
    g->waves++;
    check_winner(g);
    if (g->winner == FIS_NOBODY && g->waves >= FIS_MAX_WAVES)
        g->winner = (int8_t)g->turn;
    return n;
}

void fis_resolve(fis_game_t *g)
{
    while (fis_step(g) > 0u)
    {
    }
}

void fis_end_turn(fis_game_t *g)
{
    if (g->winner != FIS_NOBODY)
        return;
    for (unsigned k = 0; k < g->players; k++)
    {
        g->turn = (uint8_t)((g->turn + 1u) % g->players);
        if (fis_alive(g, g->turn))
            return;
    }
}

/* ---- Komputer ------------------------------------------------------------- */

#define SCORE_WIN 100000

/*
 * Ocena pozycji z punktu widzenia gracza `me` (więcej = lepiej). Na każdym
 * polu liczą się kulki i to, czy pole jest „bezpieczne”:
 *   - pole obok cudzego pola o krok od wybuchu jest zagrożone — przy następnej
 *     okazji zostanie przejęte, więc kulki na nim są mało warte,
 *   - bezpieczne rogi i brzegi są cenne (mała masa krytyczna = szybki wybuch),
 *   - bezpieczne pole o krok od wybuchu to „naładowana broń”.
 */
static int evaluate(const fis_game_t *g, unsigned me)
{
    if (g->winner != FIS_NOBODY)
        return g->winner == (int8_t)me ? SCORE_WIN : -SCORE_WIN;

    int score = 0;
    for (unsigned i = 0; i < FIS_CELLS; i++)
    {
        int8_t o = g->owner[i];
        if (o == FIS_NOBODY)
            continue;
        uint8_t nb[4];
        unsigned k = neighbors(i, nb);
        bool danger = false;
        for (unsigned j = 0; j < k; j++)
        {
            int8_t on = g->owner[nb[j]];
            if (on != FIS_NOBODY && on != o && g->count[nb[j]] + 1u == fis_critical(nb[j]))
                danger = true;
        }
        int v = g->count[i];
        if (danger)
            v -= 5 - (int)k;
        else
        {
            if (k == 2u)
                v += 3;
            else if (k == 3u)
                v += 2;
            if (g->count[i] + 1u == k)
                v += 2;
        }
        score += o == (int8_t)me ? v : -v;
    }
    return score;
}

static uint32_t xorshift(uint32_t *s)
{
    uint32_t x = *s;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    return *s = x;
}

/*
 * Minimax na 2 posunięcia: dla każdego mojego ruchu zakładamy, że przeciwnik
 * odpowie najgroźniej, jak może, i wybieramy ruch z najlepszym „najgorszym
 * przypadkiem”. Cięcie alfa: gdy jakaś odpowiedź przeciwnika już spycha ruch
 * poniżej najlepszego znalezionego, reszty odpowiedzi nie trzeba sprawdzać.
 * Na pustawej planszy to ~2900 pozycji, każda z całą reakcją łańcuchową.
 */
int fis_ai_move(const fis_game_t *g, uint32_t seed, uint32_t *positions)
{
    uint32_t rnd = seed != 0u ? seed : 0x9E3779B9u;
    unsigned me = g->turn;
    unsigned start = xorshift(&rnd) % FIS_CELLS;   /* losowy start: różne gry */
    int best = -1, best_v = INT_MIN;
    uint32_t n = 0;

    for (unsigned a = 0; a < FIS_CELLS; a++)
    {
        unsigned i = (start + a) % FIS_CELLS;
        if (!fis_can_place(g, i))
            continue;
        fis_game_t g1 = *g;
        fis_place(&g1, i);
        fis_resolve(&g1);
        n++;
        if (g1.winner == (int8_t)me)
        {
            best = (int)i;                  /* ten ruch wygrywa — nie ma czego szukać */
            break;
        }
        fis_end_turn(&g1);

        int worst = INT_MAX;
        for (unsigned j = 0; j < FIS_CELLS; j++)
        {
            if (!fis_can_place(&g1, j))
                continue;
            fis_game_t g2 = g1;
            fis_place(&g2, j);
            fis_resolve(&g2);
            n++;
            int v = evaluate(&g2, me);
            if (v < worst)
                worst = v;
            if (worst <= best_v)
                break;                      /* cięcie alfa */
        }
        if (worst == INT_MAX)
            worst = evaluate(&g1, me);      /* przeciwnik nie ma ruchu */
        if (best < 0 || worst > best_v)
        {
            best_v = worst;
            best = (int)i;
        }
    }
    if (positions != NULL)
        *positions = n;
    return best;
}
