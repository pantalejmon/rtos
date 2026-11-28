/*
 * ui_log.c — aplikacja Dziennik systemu: konsola UART na ekranie (docs/08, rozdz. 11).
 *
 *   ┌───┬─────────────────────────────────────┬───────────┬───┐
 *   │ ‹ │ Dziennik systemu                    │ 214 linii │ 🗑 │
 *   ├───┴─────────────────────────────────────┴───────────┴───┤
 *   │ 00:00:01.204  siec: kabel podlaczony, 100 Mbit/s ...    │  terminal: czcionka 6×12,
 *   │ 00:00:03.517  siec: adres 10.0.0.156 od DHCP ...        │  kolory z kodów ANSI
 *   │▌00:00:12.880  > top                                     │  ▌ = komenda / błąd / uwaga
 *   │ 00:00:12.881  === JJ OS - etap 7: GUI ===               │
 *   │                                         [ ↓ 3 nowe ]    │  po przewinięciu w górę
 *   └─────────────────────────────────────────────────────────┘
 *
 * Skąd linie: app/syslog.c — kopia wszystkiego, co przechodzi przez printf.
 * Co 100 ms timer LVGL pyta syslog o linie nowsze niż ostatnio pokazana i
 * dokłada je jako etykiety. Na ekranie trzymamy najwyżej VIEW_MAX linii.
 */
#include "ui_internal.h"

#include <stdio.h>
#include <string.h>

#include "syslog.h"

#define VIEW_MAX      150u              /* etykiet na ekranie; starsze znikają */
#define PER_TICK      24u               /* linii na obieg timera — długi wydruk nie zamraża GUI */
#define C_TERM_BG     0x0b0f12
#define C_TEXT        "c8d0d6"          /* zwykły tekst */
#define C_TIME        "56707b"          /* znacznik czasu */

static lv_obj_t *list, *lbl_count, *pill;
static uint32_t  shown;                 /* numer następnej linii do pokazania */
static uint32_t  unseen;                /* nowych linii pod spodem, gdy przewinięto w górę */
static bool      follow = true;         /* przewijaj do końca przy każdej nowej linii */
static lv_timer_t *timer;

/* ---- Kolory ANSI → kolory LVGL ------------------------------------------------- */

/*
 * Konsola koloruje tekst sekwencjami ANSI: ESC [ 1 ; 3 1 m = pogrubiony czerwony,
 * ESC [ 0 m = koniec koloru. Etykieta LVGL z „recolor” rozumie inny zapis:
 * #ff6b6b tekst#. Tłumaczymy jedno na drugie; inne sekwencje (np. czyszczenie
 * ekranu) po prostu wyrzucamy. Znak '#' w tekście trzeba podwoić.
 */
static const char *ansi_color(int code, bool bold)
{
    static const char *const normal[8] = { "56707b", "e57373", "81c784", "ffd54f",
                                           "64b5f6", "ba68c8", "4dd0e1", "eceff1" };
    static const char *const bright[8] = { "78909c", "ff6b6b", "69f0ae", "ffe57f",
                                           "82b1ff", "ea80fc", "84ffff", "ffffff" };
    if (code >= 30 && code <= 37)
        return bold ? bright[code - 30] : normal[code - 30];
    if (code >= 90 && code <= 97)
        return bright[code - 90];
    return bold ? "ffffff" : NULL;
}

static size_t to_recolor(const char *in, char *out, size_t cap)
{
    size_t o = 0;
    bool open = false, bold = false;
    int color = 0;
#define PUT(c) do { if (o + 1 < cap) out[o++] = (c); } while (0)
    for (const char *p = in; *p != '\0'; p++)
    {
        if (*p == '\x1b' && p[1] == '[')
        {
            /* Parametry do pierwszej litery: liczby rozdzielone ';'. */
            p += 2;
            int params[4] = { 0 }, n = 0, v = 0;
            while (*p != '\0' && !(*p >= '@' && *p <= '~'))
            {
                if (*p >= '0' && *p <= '9')
                    v = v * 10 + (*p - '0');
                else if (*p == ';' && n < 3)
                {
                    params[n++] = v;
                    v = 0;
                }
                p++;
            }
            params[n++] = v;
            if (*p != 'm')
            {
                if (*p == '\0')
                    break;
                continue;                   /* nie kolor — pomiń */
            }
            for (int i = 0; i < n; i++)
            {
                if (params[i] == 0)
                {
                    bold = false;
                    color = 0;
                }
                else if (params[i] == 1)
                    bold = true;
                else
                    color = params[i];
            }
            if (open)
            {
                PUT('#');                   /* zamknij poprzedni kolor */
                open = false;
            }
            const char *hex = ansi_color(color, bold);
            if (hex != NULL && o + 9 < cap)
            {
                o += (size_t)snprintf(out + o, cap - o, "#%s ", hex);
                open = true;
            }
            continue;
        }
        if (*p == '#')
            PUT('#');                       /* „##” = zwykły znak # */
        PUT(*p);
    }
    if (open)
        PUT('#');
#undef PUT
    out[o] = '\0';
    return o;
}

/* ---- Linie --------------------------------------------------------------------- */

typedef enum { MARK_NONE, MARK_INPUT, MARK_WARN, MARK_ERROR } mark_t;

/* Znacznik po lewej: komenda, uwaga, błąd — po słowach w tekście (bez kolorów). */
static mark_t classify(const syslog_line_t *l)
{
    if (l->kind == SYSLOG_IN)
        return MARK_INPUT;
    static const char *const err[] = { "***", "blad", "error", "Error", "assert" };
    /* Tylko słowa jednoznaczne: „zgubione 0/0” w statystykach to nie ostrzeżenie. */
    static const char *const warn[] = { "[Warn]", "uwaga", "odlaczony", "nikt nie odpowiada" };
    for (unsigned i = 0; i < sizeof err / sizeof err[0]; i++)
        if (strstr(l->text, err[i]) != NULL)
            return MARK_ERROR;
    for (unsigned i = 0; i < sizeof warn / sizeof warn[0]; i++)
        if (strstr(l->text, warn[i]) != NULL)
            return MARK_WARN;
    return MARK_NONE;
}

static void add_label(const char *recolored, mark_t mark)
{
    lv_obj_t *l = lv_label_create(list);
    lv_obj_set_width(l, LV_PCT(100));
    lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_WRAP);
    lv_label_set_recolor(l, true);
    lv_label_set_text(l, recolored);
    lv_obj_set_style_pad_left(l, 6, 0);
    if (mark != MARK_NONE)
    {
        lv_color_t c = mark == MARK_INPUT ? UI_C_ACCENT : mark == MARK_WARN ? UI_C_READY : UI_C_EXIT;
        lv_obj_set_style_border_side(l, LV_BORDER_SIDE_LEFT, 0);
        lv_obj_set_style_border_width(l, 2, 0);
        lv_obj_set_style_border_color(l, c, 0);
        if (mark != MARK_INPUT)
        {
            lv_obj_set_style_bg_color(l, c, 0);
            lv_obj_set_style_bg_opa(l, LV_OPA_10, 0);   /* delikatne podświetlenie całej linii */
        }
    }

    while (lv_obj_get_child_count(list) > VIEW_MAX)
        lv_obj_delete(lv_obj_get_child(list, 0));
}

static void add_line(const syslog_line_t *l)
{
    char body[SYSLOG_LINE_MAX * 3u];
    to_recolor(l->text, body, sizeof body);

    uint32_t ms = l->ms;
    char text[sizeof body + 48];
    if (l->kind == SYSLOG_IN)
        snprintf(text, sizeof text, "#" C_TIME " %02lu:%02lu:%02lu.%03lu#  #%06lx > %s#",
                 (unsigned long)(ms / 3600000u), (unsigned long)(ms / 60000u % 60u),
                 (unsigned long)(ms / 1000u % 60u), (unsigned long)(ms % 1000u),
                 (unsigned long)(lv_color_to_u32(UI_C_ACCENT) & 0xFFFFFFu), body);
    else
        snprintf(text, sizeof text, "#" C_TIME " %02lu:%02lu:%02lu.%03lu#  %s",
                 (unsigned long)(ms / 3600000u), (unsigned long)(ms / 60000u % 60u),
                 (unsigned long)(ms / 1000u % 60u), (unsigned long)(ms % 1000u), body);
    add_label(text, classify(l));
}

static void show_count(void)
{
    uint32_t n = syslog_next();
    lv_label_set_text_fmt(lbl_count, "%lu %s", (unsigned long)n,
                          n == 1u ? "linia" : (n % 10u >= 2u && n % 10u <= 4u && (n % 100u < 12u || n % 100u > 14u))
                                                ? "linie" : "linii");
}

static void show_pill(void)
{
    if (follow || unseen == 0u)
    {
        lv_obj_set_hidden(pill, true);
        return;
    }
    lv_label_set_text_fmt(lv_obj_get_child(pill, 0), LV_SYMBOL_DOWN " %lu nowych", (unsigned long)unseen);
    lv_obj_set_hidden(pill, false);
}

static void scroll_to_end(void)
{
    lv_obj_update_layout(list);
    lv_obj_scroll_to_y(list, LV_COORD_MAX, LV_ANIM_OFF);
}

static void timer_cb(lv_timer_t *t)
{
    (void)t;
    if (list == NULL)
        return;
    uint32_t next = syslog_next();
    if (shown == next)
        return;
    if (next - shown > SYSLOG_LINES)
    {
        /* Nie nadążyliśmy (np. `bench` wypisał setki linii): reszta już nadpisana. */
        char note[48];
        snprintf(note, sizeof note, "#" C_TIME " ... pominięto %lu linii#",
                 (unsigned long)(next - SYSLOG_LINES - shown));
        add_label(note, MARK_WARN);
        shown = next - SYSLOG_LINES;
    }

    unsigned n = 0;
    syslog_line_t l;
    while (shown != next && n < PER_TICK)
    {
        /* Puste linie (np. echo Entera z konsoli) tylko zajmowałyby miejsce. */
        if (syslog_get(shown, &l) && l.len > 0u)
            add_line(&l);
        shown++;
        n++;
    }
    if (follow)
        scroll_to_end();
    else
        unseen += n;
    show_count();
    show_pill();
}

/* ---- Dotyk ---------------------------------------------------------------------- */

/* Palec przewinął w górę → przestań śledzić koniec; wrócił na dół → śledź znowu. */
static void scroll_cb(lv_event_t *e)
{
    (void)e;
    bool at_end = lv_obj_get_scroll_bottom(list) <= 4;
    if (at_end != follow)
    {
        follow = at_end;
        if (follow)
            unseen = 0;
        show_pill();
    }
}

static void pill_cb(lv_event_t *e)
{
    (void)e;
    follow = true;
    unseen = 0;
    scroll_to_end();
    show_pill();
}

static void clear_cb(lv_event_t *e)
{
    (void)e;
    lv_obj_clean(list);
    unseen = 0;
    follow = true;
    show_pill();
}

/* ---- Budowa ------------------------------------------------------------------------ */

lv_obj_t *ui_log_create(void)
{
    lv_obj_t *content;
    lv_obj_t *scr = ui_app_screen(ui_app_name(UI_APP_LOG), &content);
    lv_obj_set_style_pad_all(content, 4, 0);

    /* Pasek aplikacji: z prawej licznik linii i „wyczyść”. */
    lv_obj_t *head = lv_obj_get_child(scr, 0);
    lv_obj_t *clr = lv_button_create(head);
    lv_obj_set_size(clr, 40, 30);
    lv_obj_align(clr, LV_ALIGN_RIGHT_MID, -4, 0);
    lv_obj_set_style_bg_opa(clr, LV_OPA_TRANSP, 0);
    lv_obj_set_style_shadow_width(clr, 0, 0);
    lv_obj_set_style_text_color(clr, UI_C_SLEEP, 0);
    lv_obj_add_event_cb(clr, clear_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *cl = lv_label_create(clr);
    lv_label_set_text(cl, LV_SYMBOL_TRASH);
    lv_obj_center(cl);
    lbl_count = ui_label(head, 12, "");
    lv_obj_set_style_text_color(lbl_count, UI_C_SLEEP, 0);
    lv_obj_align(lbl_count, LV_ALIGN_RIGHT_MID, -52, 0);

    /* Terminal: ciemny także w jasnym motywie — jak każda konsola. */
    list = lv_obj_create(content);
    lv_obj_remove_style_all(list);
    lv_obj_set_size(list, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_bg_color(list, lv_color_hex(C_TERM_BG), 0);
    lv_obj_set_style_bg_opa(list, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(list, 10, 0);
    lv_obj_set_style_pad_all(list, 6, 0);
    lv_obj_set_style_pad_row(list, 1, 0);
    lv_obj_set_style_text_font(list, gui_font_mono(), 0);
    lv_obj_set_style_text_color(list, lv_color_hex(0xc8d0d6), 0);
    lv_obj_set_style_text_line_space(list, 1, 0);
    lv_obj_set_flex_flow(list, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_scroll_dir(list, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(list, LV_SCROLLBAR_MODE_ACTIVE);
    lv_obj_add_event_cb(list, scroll_cb, LV_EVENT_SCROLL, NULL);

    /* „↓ N nowych”: unosi się nad terminalem, gdy przewinięto w górę. */
    pill = lv_button_create(content);
    lv_obj_set_height(pill, 26);
    lv_obj_set_style_radius(pill, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_pad_hor(pill, 12, 0);
    lv_obj_align(pill, LV_ALIGN_BOTTOM_RIGHT, -10, -8);
    lv_obj_add_event_cb(pill, pill_cb, LV_EVENT_CLICKED, NULL);
    ui_label(pill, 12, "");
    lv_obj_center(lv_obj_get_child(pill, 0));
    lv_obj_set_hidden(pill, true);

    /* Od najstarszej linii, jaką syslog jeszcze pamięta (po przebudowie ekranu
     * — np. zmiana motywu — dziennik wypełnia się od nowa). */
    uint32_t next = syslog_next();
    shown = next > VIEW_MAX ? next - VIEW_MAX : 0u;
    unseen = 0;
    follow = true;
    if (timer == NULL)
        timer = lv_timer_create(timer_cb, 100, NULL);
    show_count();
    return scr;
}
