/*
 * ui_game.c — aplikacja Rozszczepienie: reakcja łańcuchowa na kratce (docs/08, rozdz. 10).
 *
 *   ┌───────────────────────────────┬──────────────────┐
 *   │ ·  ●  ·  ·  ·  ·  ·  ·  ●●    │ Rozszczepienie   │
 *   │ ·  ·  ●● ·  ·  ·  ·  ·  ·     │ Ruch: Ty         │
 *   │ ...      plansza 9 × 6        │ ● Ty        7    │
 *   │                               │ ● Komputer  5    │
 *   │                               │ [Nowa gra][tryb] │
 *   └───────────────────────────────┴──────────────────┘
 *
 * Zasady i cała logika: app/game/fission.c (czyste C). Tu tylko:
 *   - rysowanie planszy jednym obiektem z własnym rysowaniem (jak Oscyloskop),
 *   - dotyk → pole → fis_place(),
 *   - timer LVGL, który co WAVE_MS woła fis_step(): reakcję widać fala po fali,
 *   - ruch komputera (gracz 2 w trybie „z komputerem”, obaj w „pokazie”).
 * Wszystko w zadaniu gui. Myślenie komputera to czyste liczenie przez kilka-
 * dziesiąt ms — zadania o tym samym priorytecie (konsola, dotyk, www) dzielą
 * się wtedy procesorem z gui kwantami po 10 ms (docs/04), wyższe nie czują nic.
 */
#include "ui_internal.h"

#include "bsp.h"
#include "game/fission.h"
#include "os.h"

#define CELL         31                 /* px: 9 × 31 = 279, 6 × 31 = 186 */
#define ORB_R        6                  /* promień kulki */
#define WAVE_MS      110u               /* odstęp między falami reakcji */
#define AI_DELAY_MS  350u               /* „namysł” komputera — żeby było widać, co zrobiłeś */
#define CPU_PLAYER   1u

typedef enum {
    ST_HUMAN,                           /* czekamy na dotyk */
    ST_CHAIN,                           /* trwa reakcja: fala co WAVE_MS */
    ST_CPU,                             /* za chwilę ruch komputera */
    ST_OVER,                            /* koniec: dotknięcie planszy = nowa gra */
} state_t;

/* Stan gry przeżywa przebudowę ekranu (zmiana motywu) — kontrolki nie. */
static fis_game_t game;
static state_t    state;
static uint32_t   state_t0;
static bool       started;
typedef enum {
    MODE_CPU,                           /* Ty kontra komputer */
    MODE_PEOPLE,                        /* 2..4 osób na jednym ekranie */
    MODE_DEMO,                          /* pokaz: komputer gra sam ze sobą */
} game_mode_t;

static game_mode_t mode = MODE_CPU;
static unsigned   n_players = 2;        /* w MODE_PEOPLE */
static volatile bool demo_request;      /* z innego zadania: ui_game_demo() */
static uint32_t   cpu_ms, cpu_positions;
static lv_timer_t *timer;

static lv_obj_t *board, *lbl_turn, *lbl_info, *lbl_mode;
static lv_obj_t *lbl_score[FIS_MAX_PLAYERS];

static lv_color_t player_color(unsigned p)
{
    static const lv_palette_t pal[FIS_MAX_PLAYERS] = {
        LV_PALETTE_RED, LV_PALETTE_LIGHT_BLUE, LV_PALETTE_AMBER, LV_PALETTE_LIGHT_GREEN,
    };
    return lv_palette_main(pal[p % FIS_MAX_PLAYERS]);
}

static const char *player_name(unsigned p)
{
    static const char *const names[FIS_MAX_PLAYERS] = { "Gracz 1", "Gracz 2", "Gracz 3", "Gracz 4" };
    if (mode == MODE_CPU)
        return p == CPU_PLAYER ? "Komputer" : "Ty";
    if (mode == MODE_DEMO)
        return p == 0u ? "Komputer 1" : "Komputer 2";
    return names[p % FIS_MAX_PLAYERS];
}

static bool is_cpu(unsigned p)
{
    return mode == MODE_DEMO || (mode == MODE_CPU && p == CPU_PLAYER);
}

/* ---- Panel z prawej --------------------------------------------------------- */

static void panel_update(void)
{
    if (lbl_turn == NULL)
        return;

    if (game.winner != FIS_NOBODY)
    {
        lv_label_set_text_fmt(lbl_turn, LV_SYMBOL_OK " Wygrywa: %s!", player_name((unsigned)game.winner));
        lv_obj_set_style_text_color(lbl_turn, player_color((unsigned)game.winner), 0);
    }
    else if (state == ST_CPU)
    {
        lv_label_set_text_fmt(lbl_turn, "%s myśli...", player_name(game.turn));
        lv_obj_set_style_text_color(lbl_turn, player_color(game.turn), 0);
    }
    else
    {
        lv_label_set_text_fmt(lbl_turn, "Ruch: %s", player_name(game.turn));
        lv_obj_set_style_text_color(lbl_turn, player_color(game.turn), 0);
    }

    for (unsigned p = 0; p < FIS_MAX_PLAYERS; p++)
    {
        lv_obj_set_hidden(lbl_score[p], p >= game.players);
        if (p >= game.players)
            continue;
        if (fis_alive(&game, p))
            lv_label_set_text_fmt(lbl_score[p], LV_SYMBOL_STOP " %s: %u", player_name(p), fis_orbs(&game, p));
        else
            lv_label_set_text_fmt(lbl_score[p], LV_SYMBOL_CLOSE " %s: odpada", player_name(p));
        lv_obj_set_style_text_color(lbl_score[p], player_color(p), 0);
    }

    if (game.winner != FIS_NOBODY)
        lv_label_set_text_fmt(lbl_info, "%u ruchów. Dotknij planszy: nowa gra.", game.moves);
    else if (state == ST_CHAIN && game.waves > 1u)
        lv_label_set_text_fmt(lbl_info, "Reakcja łańcuchowa: fala %u", game.waves);
    else if (mode != MODE_PEOPLE && cpu_positions > 0u)
        lv_label_set_text_fmt(lbl_info, "Komputer: %lu pozycji w %lu ms",
                              (unsigned long)cpu_positions, (unsigned long)cpu_ms);
    else
        lv_label_set_text(lbl_info, "Pole wybucha, gdy ma tyle kulek, ilu sąsiadów.");

    if (mode == MODE_CPU)
        lv_label_set_text(lbl_mode, "z komputerem");
    else if (mode == MODE_DEMO)
        lv_label_set_text(lbl_mode, "pokaz");
    else
        lv_label_set_text_fmt(lbl_mode, "%u graczy", n_players);
}

/* ---- Przebieg gry ------------------------------------------------------------ */

static void set_state(state_t s)
{
    state = s;
    state_t0 = lv_tick_get();
}

static void new_game(void)
{
    fis_new(&game, mode == MODE_PEOPLE ? n_players : 2u);
    cpu_positions = 0;
    set_state(is_cpu(0) ? ST_CPU : ST_HUMAN);
    started = true;
    if (board != NULL)
        lv_obj_invalidate(board);
    panel_update();
}

/* Plansza znów stabilna: koniec gry albo następny gracz. */
static void move_done(void)
{
    game.exploded = 0;
    if (game.winner != FIS_NOBODY)
        set_state(ST_OVER);
    else
    {
        fis_end_turn(&game);
        set_state(is_cpu(game.turn) ? ST_CPU : ST_HUMAN);
    }
    lv_obj_invalidate(board);
    panel_update();
}

/* Kulka już leży: jeśli coś się przepełniło, ruszy reakcja (pierwsza fala
 * po WAVE_MS — najpierw widać samą położoną kulkę). */
static void placed(void)
{
    lv_obj_invalidate(board);
    bool full = false;
    for (unsigned i = 0; i < FIS_CELLS && !full; i++)
        full = game.count[i] >= fis_critical(i);
    if (full)
    {
        set_state(ST_CHAIN);
        panel_update();
    }
    else
        move_done();
}

static void cpu_move(void)
{
    uint32_t c0 = os_cycles();
    int cell = fis_ai_move(&game, bsp_random(), &cpu_positions);
    cpu_ms = (os_cycles() - c0) / (bsp_core_clock_hz() / 1000u);
    if (cell >= 0 && fis_place(&game, (unsigned)cell))
        placed();
    else
        move_done();                        /* nie powinno się zdarzyć */
}

static void timer_cb(lv_timer_t *t)
{
    (void)t;
    if (board == NULL)
        return;
    if (demo_request)
    {
        demo_request = false;
        mode = MODE_DEMO;
        new_game();
    }
    /* Aplikacja w tle (inny ekran): gra stoi — jak w telefonie. */
    if (lv_obj_get_screen(board) != lv_screen_active())
    {
        state_t0 = lv_tick_get();
        return;
    }
    uint32_t dt = lv_tick_elaps(state_t0);
    switch (state)
    {
    case ST_CHAIN:
        if (dt < WAVE_MS)
            break;
        state_t0 = lv_tick_get();
        if (fis_step(&game) > 0u)
        {
            lv_obj_invalidate(board);       /* rysujemy tylko, gdy coś wybuchło */
            panel_update();
        }
        else
            move_done();
        break;
    case ST_CPU:
        if (dt >= AI_DELAY_MS)
            cpu_move();
        break;
    case ST_OVER:
        if (mode == MODE_DEMO && dt >= 5000u)
            new_game();                     /* pokaz: po 5 s następna partia */
        break;
    default:
        break;
    }
}

/* ---- Dotyk -------------------------------------------------------------------- */

static void board_click_cb(lv_event_t *e)
{
    (void)e;
    if (state == ST_OVER)
    {
        new_game();
        return;
    }
    if (state != ST_HUMAN)
        return;                             /* reakcja albo ruch komputera — poczekaj */

    lv_point_t p;
    lv_indev_get_point(lv_indev_active(), &p);
    lv_area_t a;
    lv_obj_get_content_coords(board, &a);
    int32_t c = (p.x - a.x1) / CELL, r = (p.y - a.y1) / CELL;
    if (p.x < a.x1 || p.y < a.y1 || c >= (int32_t)FIS_COLS || r >= (int32_t)FIS_ROWS)
        return;
    if (fis_place(&game, (unsigned)(r * (int32_t)FIS_COLS + c)))
        placed();
}

static void new_cb(lv_event_t *e)
{
    (void)e;
    new_game();
}

/* Tryb: z komputerem → 2 → 3 → 4 graczy → pokaz → z komputerem… Zmiana = nowa gra. */
static void mode_cb(lv_event_t *e)
{
    (void)e;
    if (mode == MODE_CPU)
    {
        mode = MODE_PEOPLE;
        n_players = 2;
    }
    else if (mode == MODE_PEOPLE && n_players < FIS_MAX_PLAYERS)
        n_players++;
    else if (mode == MODE_PEOPLE)
        mode = MODE_DEMO;
    else
        mode = MODE_CPU;
    new_game();
}

void ui_game_demo(void)
{
    demo_request = true;                    /* zapis bool: atomowy; resztę zrobi zadanie gui */
}

/* ---- Rysowanie ------------------------------------------------------------------- */

static void draw_orb(lv_layer_t *layer, int32_t x, int32_t y, lv_color_t color)
{
    lv_draw_rect_dsc_t d;
    lv_draw_rect_dsc_init(&d);
    d.radius = LV_RADIUS_CIRCLE;
    d.bg_color = color;
    lv_area_t o = { x - ORB_R, y - ORB_R, x + ORB_R, y + ORB_R };
    lv_draw_rect(layer, &d, &o);

    /* Odblask w lewym górnym rogu: płaskie kółko wygląda jak kulka. */
    d.bg_color = lv_color_white();
    d.bg_opa = LV_OPA_50;
    lv_area_t h = { x - 3, y - 3, x - 1, y - 1 };
    lv_draw_rect(layer, &d, &h);
}

static void draw_cb(lv_event_t *e)
{
    lv_layer_t *layer = lv_event_get_layer(e);
    lv_area_t a;
    lv_obj_get_content_coords(board, &a);

    /* Kolor kratki = czyj ruch. Od razu widać, kto teraz gra. */
    unsigned who = game.winner != FIS_NOBODY ? (unsigned)game.winner : game.turn;
    lv_color_t pc = player_color(who);

    lv_draw_rect_dsc_t rd;
    lv_draw_rect_dsc_init(&rd);
    for (unsigned i = 0; i < FIS_CELLS; i++)
    {
        int32_t x = a.x1 + (int32_t)(i % FIS_COLS) * CELL, y = a.y1 + (int32_t)(i / FIS_COLS) * CELL;
        lv_area_t cell = { x + 1, y + 1, x + CELL - 1, y + CELL - 1 };
        unsigned crit = fis_critical(i);

        if (game.exploded & (1ull << i))
        {
            /* Rozpad w tej fali: błysk w kolorze gracza. */
            rd.radius = 4;
            rd.bg_color = pc;
            rd.bg_opa = LV_OPA_60;
            rd.border_width = 0;
            lv_draw_rect(layer, &rd, &cell);
        }
        else if (game.owner[i] != FIS_NOBODY && game.count[i] + 1u == crit)
        {
            /* O krok od wybuchu: obwódka — tu warto (albo nie warto) położyć kulkę. */
            rd.radius = 4;
            rd.bg_opa = LV_OPA_TRANSP;
            rd.border_color = player_color((unsigned)game.owner[i]);
            rd.border_opa = LV_OPA_50;
            rd.border_width = 1;
            lv_area_t in = { cell.x1 + 2, cell.y1 + 2, cell.x2 - 2, cell.y2 - 2 };
            lv_draw_rect(layer, &rd, &in);
        }
        if (game.last == (int8_t)i && state != ST_CHAIN)
        {
            /* Ostatni ruch (np. komputera): jasny róg. */
            rd.radius = 2;
            rd.bg_color = lv_color_white();
            rd.bg_opa = LV_OPA_40;
            rd.border_width = 0;
            lv_area_t m = { cell.x1 + 2, cell.y1 + 2, cell.x1 + 5, cell.y1 + 5 };
            lv_draw_rect(layer, &rd, &m);
        }

        unsigned n = game.count[i];
        if (n == 0u)
            continue;
        lv_color_t oc = player_color((unsigned)game.owner[i]);
        int32_t cx = x + CELL / 2, cy = y + CELL / 2;
        /* Układ kulek: 1 na środku, 2 obok siebie, 3 w trójkąt, 4+ w kwadrat
         * (więcej niż masa krytyczna bywa tylko na chwilę, w trakcie reakcji). */
        static const int8_t pos[4][4][2] = {
            { { 0, 0 } },
            { { -5, 0 }, { 5, 0 } },
            { { 0, -5 }, { -5, 4 }, { 5, 4 } },
            { { -5, -5 }, { 5, -5 }, { -5, 5 }, { 5, 5 } },
        };
        unsigned k = n > 4u ? 4u : n;
        for (unsigned j = 0; j < k; j++)
            draw_orb(layer, cx + pos[k - 1u][j][0], cy + pos[k - 1u][j][1], oc);
    }

    /* Kratka na wierzchu. */
    lv_draw_line_dsc_t ld;
    lv_draw_line_dsc_init(&ld);
    ld.color = pc;
    ld.opa = LV_OPA_70;
    ld.width = 1;
    for (int32_t c = 0; c <= (int32_t)FIS_COLS; c++)
    {
        ld.p1.x = ld.p2.x = a.x1 + c * CELL;
        ld.p1.y = a.y1;
        ld.p2.y = a.y1 + (int32_t)FIS_ROWS * CELL;
        lv_draw_line(layer, &ld);
    }
    for (int32_t r = 0; r <= (int32_t)FIS_ROWS; r++)
    {
        ld.p1.y = ld.p2.y = a.y1 + r * CELL;
        ld.p1.x = a.x1;
        ld.p2.x = a.x1 + (int32_t)FIS_COLS * CELL;
        lv_draw_line(layer, &ld);
    }
}

/* ---- Kontrolki ------------------------------------------------------------------ */

static lv_obj_t *small_button(lv_obj_t *parent, int32_t w, const char *text, lv_event_cb_t cb, lv_obj_t **lbl)
{
    lv_obj_t *b = lv_button_create(parent);
    lv_obj_set_size(b, w, 32);
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *l = ui_label(b, 12, text);
    lv_obj_center(l);
    if (lbl != NULL)
        *lbl = l;
    return b;
}

void ui_game_create(lv_obj_t *tab)       /* tab = obszar treści aplikacji */
{
    lv_obj_set_scrollable(tab, false);
    lv_obj_set_style_pad_all(tab, 3, 0);

    /* Plansza: zwykły obiekt bez stylu motywu, wszystko rysuje draw_cb. */
    board = lv_obj_create(tab);
    lv_obj_remove_style_all(board);
    lv_obj_set_size(board, FIS_COLS * CELL + 1, FIS_ROWS * CELL + 1);
    lv_obj_align(board, LV_ALIGN_LEFT_MID, 0, 0);
    lv_obj_set_clickable(board, true);
    lv_obj_set_scrollable(board, false);
    lv_obj_add_event_cb(board, draw_cb, LV_EVENT_DRAW_MAIN_END, NULL);
    lv_obj_add_event_cb(board, board_click_cb, LV_EVENT_CLICKED, NULL);

    lv_obj_t *col = ui_column(tab);
    lv_obj_set_size(col, 190, LV_PCT(100));
    lv_obj_align(col, LV_ALIGN_TOP_RIGHT, 0, 0);
    lv_obj_set_flex_align(col, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    lv_obj_set_style_pad_row(col, 3, 0);

    lbl_turn = ui_label(col, 14, "");
    for (unsigned p = 0; p < FIS_MAX_PLAYERS; p++)
        lbl_score[p] = ui_label(col, 12, "");
    lbl_info = ui_label(col, 12, "");
    lv_obj_set_width(lbl_info, 190);
    lv_label_set_long_mode(lbl_info, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_style_text_color(lbl_info, UI_C_SLEEP, 0);

    lv_obj_t *row = ui_row(tab);
    lv_obj_align(row, LV_ALIGN_BOTTOM_RIGHT, 0, 0);
    small_button(row, 88, LV_SYMBOL_REFRESH " Nowa gra", new_cb, NULL);
    small_button(row, 98, "", mode_cb, &lbl_mode);

    if (timer == NULL)
        timer = lv_timer_create(timer_cb, 20, NULL);   /* raz — przeżywa przebudowę ekranu */
    if (!started)
        new_game();
    else
        panel_update();
}
