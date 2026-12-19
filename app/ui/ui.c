/*
 * ui.c — powłoka interfejsu: pasek stanu, ekrany aplikacji, nawigacja, pętla zadania gui (docs/08).
 *
 * Układ jak w telefonie: pulpit z widżetami i dokiem, menu z siatką aplikacji,
 * aplikacje na pełnym ekranie (rysunek pulpitu i menu: ui_launcher.c).
 *
 *   ┌──────────────────────────────────────────────┐
 *   │ 01:23:45                  ● 10.0.0.156 CPU 9%│  pasek stanu (28 px, lv_layer_top)
 *   ├──────────────────────────────────────────────┤
 *   │ ╭ JJ OS ─────────╮ ╭ CPU ─╮ ╭ Sieć ─╮        │
 *   │ │ 01:23:45       │ │  9%  │ │ 10.0. │        │  pulpit: widżety
 *   │ ╰────────────────╯ ╰──────╯ ╰───────╯        │
 *   │       ╭ [▂▅] [>_] [⠿] [●●] [≡] ╮             │  dok: ulubione + menu ⠿
 *   └──────────────────────────────────────────────┘
 *
 *   Dotknięcie ikony → ekran aplikacji wjeżdża od dołu. U góry ma pasek
 *   „‹ tytuł” (36 px); ‹ wraca tam, skąd aplikację otwarto (pulpit albo
 *   menu), a przycisk B1 na płytce zawsze na pulpit.
 *
 * Wszystkie ekrany powstają raz, przy starcie, i czekają w pamięci (sterta
 * LVGL ma 2 MB). Ukryty ekran nic nie kosztuje: LVGL rysuje tylko aktywny,
 * a zmiana etykiety na niewidocznym ekranie niczego nie unieważnia.
 *
 * Pasek stanu leży na warstwie lv_layer_top — nad każdym ekranem — więc nie
 * znika, kiedy w trakcie animacji przesuwają się ekrany pod nim.
 *
 * Pętla zadania gui:  lv_timer_handler() → śpij tyle, ile LVGL każe (≤ 10 ms).
 */
#include "ui.h"

#include <stdio.h>
#include <string.h>

#include "bsp.h"
#include "os.h"
#include "ui_internal.h"

#define OPEN_ANIM_MS  220u              /* aplikacja wjeżdża od dołu */
#define CLOSE_ANIM_MS 200u              /* … i zjeżdża w dół, odsłaniając ekran główny */

bool     ui_dark = true;
uint32_t ui_screen_off_s = 60;
uint32_t ui_fps, ui_render_permille;      /* klatki/s i ile czasu procesora zjada rysowanie (‰) */

static app_snapshot_t snap;
static uint32_t       last_time_s = UINT32_MAX;
static lv_obj_t      *scr_home, *scr_menu, *scr_app[UI_APP_COUNT];
static int            current = UI_HOME;   /* aktywny ekran: ui_app_t, UI_HOME albo UI_MENU */
static int            back_to[UI_APP_COUNT];   /* skąd otwarto aplikację: tam wraca „‹” */
static lv_obj_t      *status_bar, *st_time, *st_ip, *st_cpu;
static bool           screen_off, wake_pending;

/* Prośby z innych zadań (konsola, przycisk B1). Zapis 32 bitów jest atomowy;
 * wykonuje je zadanie gui w swojej pętli — tylko ono dotyka LVGL. */
#define NAV_NONE      (-100)
#define NAV_BACK      (-50)
#define NAV_TAB_BASE  100                  /* 100 + N = Monitor, zakładka N */
static volatile int nav_request = NAV_NONE;

/* ---- Pomocnicze --------------------------------------------------------------- */

lv_obj_t *ui_label(lv_obj_t *parent, int32_t px, const char *text)
{
    lv_obj_t *l = lv_label_create(parent);
    lv_obj_set_style_text_font(l, gui_font(px), 0);
    lv_label_set_text(l, text);
    return l;
}

lv_obj_t *ui_bar(lv_obj_t *parent, int32_t w, int32_t h, lv_color_t color)
{
    lv_obj_t *b = lv_bar_create(parent);
    lv_obj_set_size(b, w, h);
    lv_bar_set_range(b, 0, 100);
    lv_obj_set_style_bg_color(b, color, LV_PART_INDICATOR);
    return b;
}

static lv_obj_t *flex_box(lv_obj_t *parent, lv_flex_flow_t flow)
{
    lv_obj_t *o = lv_obj_create(parent);
    lv_obj_remove_style_all(o);              /* bez tła, ramki i odstępów motywu */
    lv_obj_set_size(o, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(o, flow);
    lv_obj_set_flex_align(o, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(o, 8, 0);
    lv_obj_set_style_pad_row(o, 4, 0);
    lv_obj_set_scrollable(o, false);
    return o;
}

lv_obj_t *ui_row(lv_obj_t *parent)    { return flex_box(parent, LV_FLEX_FLOW_ROW); }
lv_obj_t *ui_column(lv_obj_t *parent) { return flex_box(parent, LV_FLEX_FLOW_COLUMN); }

lv_color_t ui_state_color(const app_task_row_t *r)
{
    switch (r->state)
    {
    case OS_TASK_RUNNING: return UI_C_RUN;
    case OS_TASK_READY:   return UI_C_READY;
    case OS_TASK_BLOCKED: return strcmp(r->state_name, "czeka") == 0 ? UI_C_WAIT : UI_C_SLEEP;
    default:              return UI_C_EXIT;
    }
}

const char *ui_state_text(const app_task_row_t *r)
{
    switch (r->state)
    {
    case OS_TASK_RUNNING: return "działa";
    case OS_TASK_READY:   return "gotowe";
    case OS_TASK_BLOCKED: return strcmp(r->state_name, "czeka") == 0 ? "czeka" : "śpi";
    default:              return "koniec";
    }
}

lv_color_t ui_task_color(const char *name)
{
    static const struct { const char *name; lv_palette_t p; } map[] = {
        { "bmw",    LV_PALETTE_ORANGE }, { "gui",    LV_PALETTE_PURPLE },
        { "tcpip",  LV_PALETTE_GREEN },  { "eth",    LV_PALETTE_LIGHT_GREEN },
        { "top",    LV_PALETTE_CYAN },   { "www",    LV_PALETTE_LIME },
        { "dotyk",  LV_PALETTE_PINK },   { "konsola", LV_PALETTE_YELLOW },
        { "idle",   LV_PALETTE_GREY },
    };
    for (unsigned i = 0; i < sizeof map / sizeof map[0]; i++)
        if (name != NULL && strcmp(name, map[i].name) == 0)
            return lv_palette_main(map[i].p);
    return lv_palette_main(LV_PALETTE_BLUE_GREY);
}

const app_task_row_t *ui_find_task(const app_snapshot_t *s, const char *name)
{
    for (unsigned i = 0; i < s->n_tasks; i++)
        if (s->task[i].name != NULL && strcmp(s->task[i].name, name) == 0)
            return &s->task[i];
    return NULL;
}

uint32_t ui_cpu_permille(const app_snapshot_t *s)
{
    const app_task_row_t *idle = &s->task[s->n_tasks - 1u];
    if (idle->permille == UINT32_MAX)
        return 0;
    return idle->permille >= 1000u ? 0u : 1000u - idle->permille;
}

const char *ui_app_name(int app)
{
    switch (app)
    {
    case UI_APP_MONITOR:  return "Monitor systemu";
    case UI_APP_LOG:      return "Dziennik systemu";
    case UI_APP_GAME:     return "Rozszczepienie";
    case UI_APP_SETTINGS: return "Ustawienia";
    case UI_APP_ABOUT:    return "O systemie";
    case UI_APP_XDRIVE:   return "xDrive";
    case UI_APP_DTC:      return "Błędy";
    case UI_APP_LIVE:     return "Odczyty";
    default:              return OS_NAME;
    }
}

/* ---- Pasek stanu ------------------------------------------------------------- */

static void status_bar_create(void)
{
    status_bar = lv_obj_create(lv_layer_top());
    lv_obj_remove_style_all(status_bar);
    lv_obj_set_size(status_bar, LV_PCT(100), UI_STATUS_H);
    lv_obj_set_style_bg_color(status_bar, ui_dark ? lv_color_hex(0x101418) : lv_color_hex(0xdfe6ea), 0);
    lv_obj_set_style_text_color(status_bar, ui_dark ? lv_color_hex(0xe0e6ea) : lv_color_hex(0x263238), 0);
    lv_obj_set_style_pad_hor(status_bar, 12, 0);
    lv_obj_set_flex_flow(status_bar, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(status_bar, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(status_bar, 12, 0);
    lv_obj_set_scrollable(status_bar, false);
    /* Nie łapie dotyku: kliknięcie w pasek trafia w ekran pod nim. */
    lv_obj_set_clickable(status_bar, false);

    st_time = ui_label(status_bar, 14, "00:00:00");
    lv_obj_set_flex_grow(st_time, 1);        /* rozpycha: reszta ląduje po prawej */
    st_ip = ui_label(status_bar, 14, "");
    st_cpu = ui_label(status_bar, 14, "CPU -");
}

/* Na pulpicie i w menu pasek jest przezroczysty — widać tapetę. */
static void status_bar_style(void)
{
    lv_obj_set_style_bg_opa(status_bar, current < 0 ? LV_OPA_TRANSP : LV_OPA_COVER, 0);
}

static void status_bar_update(const app_snapshot_t *s)
{
    const net_info_t *n = &s->net;
    if (!n->hw)
        lv_label_set_text(st_ip, "bez sieci");
    else if (!n->link)
        lv_label_set_text(st_ip, LV_SYMBOL_CLOSE " kabel");
    else if (n->ip[0] == 0u)
        lv_label_set_text(st_ip, LV_SYMBOL_REFRESH " DHCP...");
    else
        lv_label_set_text_fmt(st_ip, LV_SYMBOL_WIFI " %u.%u.%u.%u", n->ip[0], n->ip[1], n->ip[2], n->ip[3]);
    lv_obj_set_style_text_color(st_ip, n->link && n->ip[0] ? UI_C_RUN : UI_C_SLEEP, 0);

    uint32_t cpu = ui_cpu_permille(s);
    lv_label_set_text_fmt(st_cpu, "CPU %lu%%", (unsigned long)((cpu + 5u) / 10u));
    lv_obj_set_style_text_color(st_cpu, cpu >= 800u ? UI_C_EXIT : cpu >= 500u ? UI_C_READY : UI_C_SLEEP, 0);

    uint32_t t = s->time_s;
    lv_label_set_text_fmt(st_time, "%02lu:%02lu:%02lu", (unsigned long)(t / 3600u),
                          (unsigned long)(t / 60u % 60u), (unsigned long)(t % 60u));
}

/* ---- Ekrany aplikacji ----------------------------------------------------------- */

lv_obj_t *ui_screen_base(void)
{
    lv_obj_t *scr = lv_obj_create(NULL);
    lv_obj_set_style_pad_all(scr, 0, 0);
    lv_obj_set_style_pad_top(scr, UI_STATUS_H, 0);   /* miejsce pod paskiem stanu */
    lv_obj_set_scrollable(scr, false);
    return scr;
}

static void back_cb(lv_event_t *e)
{
    (void)e;
    ui_back();
}

lv_obj_t *ui_back_button(lv_obj_t *parent)
{
    lv_obj_t *b = lv_button_create(parent);
    lv_obj_set_size(b, 40, 30);
    lv_obj_set_style_bg_opa(b, LV_OPA_TRANSP, 0);
    lv_obj_set_style_bg_opa(b, LV_OPA_20, LV_STATE_PRESSED);
    lv_obj_set_style_bg_color(b, UI_C_ACCENT, LV_STATE_PRESSED);
    lv_obj_set_style_shadow_width(b, 0, 0);
    lv_obj_set_style_text_color(b, UI_C_ACCENT, 0);
    lv_obj_add_event_cb(b, back_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *l = lv_label_create(b);
    lv_obj_set_style_text_font(l, &lv_font_montserrat_20, 0);   /* symbole: tylko 14 i 20 px */
    lv_label_set_text(l, LV_SYMBOL_LEFT);
    lv_obj_center(l);
    return b;
}

lv_obj_t *ui_app_screen(const char *title, lv_obj_t **content)
{
    lv_obj_t *scr = ui_screen_base();

    lv_obj_t *head = lv_obj_create(scr);
    lv_obj_remove_style_all(head);
    lv_obj_set_size(head, LV_PCT(100), UI_HEADER_H);
    lv_obj_set_style_bg_opa(head, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(head, ui_dark ? lv_color_hex(0x182026) : lv_color_hex(0xeef2f4), 0);
    lv_obj_set_scrollable(head, false);
    lv_obj_t *back = ui_back_button(head);
    lv_obj_align(back, LV_ALIGN_LEFT_MID, 4, 0);
    lv_obj_t *t = ui_label(head, 16, title);
    lv_obj_align(t, LV_ALIGN_LEFT_MID, 50, 0);

    lv_obj_t *c = lv_obj_create(scr);
    lv_obj_remove_style_all(c);
    lv_obj_set_size(c, LV_PCT(100), UI_CONTENT_H);
    lv_obj_set_pos(c, 0, UI_HEADER_H);
    lv_obj_set_style_pad_all(c, 8, 0);
    lv_obj_set_scrollable(c, false);
    *content = c;
    return scr;
}

static lv_obj_t *app_screen_create(int app)
{
    if (app == UI_APP_MONITOR)
        return ui_monitor_create(0);        /* własny układ: zakładki zamiast tytułu */
    if (app == UI_APP_LOG)
        return ui_log_create();             /* własne przyciski w pasku */

    lv_obj_t *content;
    lv_obj_t *scr = ui_app_screen(ui_app_name(app), &content);
    if (app == UI_APP_GAME)
        ui_game_create(content);
    else if (app == UI_APP_SETTINGS)
        ui_settings_create(content);
    else if (app == UI_APP_XDRIVE)
        ui_xdrive_create(content);
    else if (app == UI_APP_DTC)
        ui_dtc_create(content);
    else if (app == UI_APP_LIVE)
        ui_live_create(content);
    else
        ui_about_create(content);
    return scr;
}

static lv_obj_t *screen_of(int app)
{
    return app == UI_HOME ? scr_home : app == UI_MENU ? scr_menu : scr_app[app];
}

/*
 * Animacje jak w telefonie: coś „nowego” (menu, aplikacja) wjeżdża od dołu
 * nad bieżący ekran, a przy powrocie bieżący ekran zjeżdża w dół i odsłania
 * ten pod spodem.
 */
void ui_open(int app)
{
    if (app < UI_MENU || app >= UI_APP_COUNT || app == current)
        return;
    bool closing = app == UI_HOME || (app == UI_MENU && current >= 0);
    if (app >= 0)
        back_to[app] = current >= 0 ? UI_HOME : current;   /* z aplikacji do aplikacji: „‹” na pulpit */
    lv_screen_load_anim(screen_of(app), closing ? LV_SCREEN_LOAD_ANIM_OUT_BOTTOM : LV_SCREEN_LOAD_ANIM_OVER_TOP,
                        closing ? CLOSE_ANIM_MS : OPEN_ANIM_MS, 0, false);
    current = app;
    status_bar_style();
}

void ui_back(void)
{
    ui_open(current >= 0 ? back_to[current] : UI_HOME);
}

/* ---- Budowa całości ---------------------------------------------------------- */

/* Tworzy wszystkie ekrany i pokazuje `show`. fade_ms > 0: ekran wyłania się
 * płynnie z poprzedniego (ekranu startowego — LVGL sam go potem usunie). */
static void build_all(int show, unsigned monitor_tab, uint32_t fade_ms)
{
    lv_display_t *d = lv_display_get_default();
    lv_theme_t *th = lv_theme_default_init(d, UI_C_ACCENT, lv_palette_main(LV_PALETTE_ORANGE),
                                           ui_dark, gui_font(14));
    lv_display_set_theme(d, th);

    /* Stare ekrany usuwamy dopiero, gdy nowe są gotowe i jeden z nich jest
     * aktywny — aktywnego ekranu nie wolno usunąć. */
    lv_obj_t *old_home = scr_home, *old_menu = scr_menu, *old_app[UI_APP_COUNT];
    memcpy(old_app, scr_app, sizeof old_app);
    if (status_bar != NULL)
        lv_obj_delete(status_bar);

    scr_home = ui_desktop_create();
    scr_menu = ui_menu_create();
    for (int a = 0; a < UI_APP_COUNT; a++)
        scr_app[a] = app_screen_create(a);
    ui_monitor_show_tab(monitor_tab);
    status_bar_create();

    for (int a = 0; a < UI_APP_COUNT; a++)
        if (back_to[a] >= 0)
            back_to[a] = UI_HOME;           /* zero w tablicy znaczyłoby „wróć do Monitora” */
    current = show;
    lv_obj_t *scr = screen_of(show);
    if (fade_ms > 0u)
        lv_screen_load_anim(scr, LV_SCREEN_LOAD_ANIM_FADE_IN, fade_ms, 0, true);
    else
        lv_screen_load(scr);
    status_bar_style();

    if (old_home != NULL)
        lv_obj_delete(old_home);
    if (old_menu != NULL)
        lv_obj_delete(old_menu);
    for (int a = 0; a < UI_APP_COUNT; a++)
        if (old_app[a] != NULL)
            lv_obj_delete(old_app[a]);
    last_time_s = UINT32_MAX;               /* wypełnij nowe kontrolki od razu */
}

/* ---- Ekran startowy -------------------------------------------------------------- */

/*
 * Zamiast białego ekranu po resecie (docs/08): podświetlenie jest zgaszone od
 * pierwszej instrukcji (bsp_init), a zapalamy je dopiero, gdy na ekranie jest
 * logo. Pasek „ładuje się” przez ~1,5 s — w tym czasie sieć bierze adres z DHCP,
 * a my w tle budujemy ekrany.
 */
static lv_obj_t *splash_create(void)
{
    lv_obj_t *scr = lv_obj_create(NULL);
    lv_obj_set_style_bg_color(scr, lv_color_hex(0x0b0f12), 0);
    lv_obj_set_scrollable(scr, false);

    lv_obj_t *logo = ui_label(scr, 56, OS_NAME);
    lv_obj_set_style_text_color(logo, UI_C_ACCENT, 0);
    lv_obj_align(logo, LV_ALIGN_CENTER, 0, -40);

    lv_obj_t *sub = ui_label(scr, 16, "własny system czasu rzeczywistego");
    lv_obj_set_style_text_color(sub, lv_color_hex(0xc8d0d6), 0);
    lv_obj_align(sub, LV_ALIGN_CENTER, 0, 8);

    lv_obj_t *bar = lv_bar_create(scr);
    lv_obj_set_size(bar, 220, 6);
    lv_obj_align(bar, LV_ALIGN_CENTER, 0, 44);
    lv_obj_set_style_bg_color(bar, lv_color_hex(0x263238), 0);
    lv_obj_set_style_bg_color(bar, UI_C_ACCENT, LV_PART_INDICATOR);
    lv_bar_set_range(bar, 0, 100);
    lv_bar_set_value(bar, 0, LV_ANIM_OFF);
    lv_obj_set_style_anim_duration(bar, 1400, 0);   /* płynne „ładowanie” */
    lv_bar_set_value(bar, 100, LV_ANIM_ON);

    lv_obj_t *info = ui_label(scr, 12, "");
    lv_label_set_text_fmt(info, "Cortex-M7 %lu MHz · LVGL %d.%d · lwIP 2.2",
                          (unsigned long)(bsp_core_clock_hz() / 1000000u), LVGL_VERSION_MAJOR,
                          LVGL_VERSION_MINOR);
    lv_obj_set_style_text_color(info, lv_color_hex(0x607d8b), 0);
    lv_obj_align(info, LV_ALIGN_BOTTOM_MID, 0, -14);
    return scr;
}

static void splash(void)
{
    lv_display_t *d = lv_display_get_default();
    lv_display_set_theme(d, lv_theme_default_init(d, UI_C_ACCENT, lv_palette_main(LV_PALETTE_ORANGE),
                                                  true, gui_font(14)));
    lv_screen_load(splash_create());
    lv_refr_now(d);                         /* narysuj od razu, nie czekając na timer LVGL */
    os_delay(20);                           /* ostatni fragment: DMA2D kończy kopiowanie */
    bsp_display_backlight(true);            /* dopiero teraz zapal — zamiast białego ekranu logo */

    /* Pasek jedzie sam (animacja LVGL); niech dojedzie do końca. */
    uint32_t t0 = os_ticks();
    while (os_ticks() - t0 < 1500u)
        os_delay(lv_timer_handler() > 10u ? 10u : 1u);
}

static void rebuild_async(void *arg)
{
    (void)arg;
    build_all(current, ui_monitor_tab(), 0);
}

void ui_rebuild(void)
{
    /* Nie wolno usuwać kontrolki we wnętrzu jej własnego zdarzenia (przełącznik
     * motywu) — przebudowa ruszy przy następnym obiegu lv_timer_handler. */
    lv_async_call(rebuild_async, NULL);
}

/* ---- Co sekundę: nowa migawka -------------------------------------------------- */

static void update_timer_cb(lv_timer_t *t)
{
    (void)t;
    app_snapshot(&snap);
    if (snap.time_s == last_time_s)
        return;                             /* top jeszcze nie zrobił nowej migawki */
    last_time_s = snap.time_s;

    status_bar_update(&snap);
    ui_desktop_update(&snap);
    ui_monitor_update(&snap);
    ui_settings_update(&snap);
    ui_about_update(&snap);
}

/* ---- Dotyk i wygaszanie ekranu -------------------------------------------------- */

static void screen_wake(void)
{
    if (!screen_off)
        return;
    screen_off = false;
    bsp_display_backlight(true);
}

/* Gdy ekran zgaszony, pierwszy dotyk tylko go budzi — nie klika w to, co pod palcem. */
static bool ui_touch(int32_t *x, int32_t *y)
{
    bool pressed = app_touch(x, y);
    if (!screen_off)
        return pressed;
    if (pressed)
        wake_pending = true;
    else if (wake_pending)
    {
        wake_pending = false;
        screen_wake();
        lv_display_trigger_activity(lv_display_get_default());   /* licznik bezczynności od zera */
    }
    return false;
}

static void screen_off_check(void)
{
    if (screen_off || ui_screen_off_s == 0u)
        return;
    if (lv_display_get_inactive_time(lv_display_get_default()) > ui_screen_off_s * 1000u)
    {
        screen_off = true;
        bsp_display_backlight(false);
    }
}

static void ui_log(lv_log_level_t level, const char *buf)
{
    (void)level;
    app_print(buf);
}

void ui_perf(uint32_t *fps, uint32_t *render_permille)
{
    *fps = ui_fps;
    *render_permille = ui_render_permille;
}

/* ---- Prośby z innych zadań ----------------------------------------------------- */

void ui_show_home(void)          { nav_request = UI_HOME; }
void ui_show_menu(void)          { nav_request = UI_MENU; }
void ui_show_back(void)          { nav_request = NAV_BACK; }
void ui_show_app(unsigned app)   { nav_request = app < UI_APP_COUNT ? (int)app : NAV_NONE; }
void ui_show_tab(unsigned n)     { nav_request = NAV_TAB_BASE + (int)n; }

static void nav_poll(void)
{
    int req = nav_request;
    if (req == NAV_NONE)
        return;
    nav_request = NAV_NONE;
    lv_display_trigger_activity(lv_display_get_default());
    screen_wake();
    if (req == NAV_BACK)
    {
        ui_back();
        return;
    }
    if (req >= NAV_TAB_BASE)
    {
        ui_monitor_show_tab((unsigned)(req - NAV_TAB_BASE));
        req = UI_APP_MONITOR;
    }
    ui_open(req);
}

/* ---- Zadanie gui ------------------------------------------------------------------ */

void ui_task(void *arg)
{
    const ui_config_t *cfg = arg;
    if (cfg->disp == NULL)
        return;                             /* QEMU: nie ma ekranu */

    gui_init(cfg->disp, ui_touch, cfg->heap, cfg->heap_size);
    lv_log_register_print_cb(ui_log);       /* ostrzeżenia LVGL na konsolę, pod con_mutex */
    splash();
    build_all(UI_HOME, 0, 400);             /* ekran główny wyłania się z ekranu startowego */
    lv_timer_create(update_timer_cb, 200, NULL);

    uint32_t sec_start = os_ticks(), render_cyc = 0, frames0 = 0;
    for (;;)
    {
        /* Pomiar płynności: klatki na sekundę i czas spędzony w LVGL. */
        if (os_ticks() - sec_start >= 1000u)
        {
            gui_stats_t st;
            gui_stats(&st);
            ui_fps = st.frames - frames0;
            frames0 = st.frames;
            uint32_t cyc_per_s = bsp_core_clock_hz();
            ui_render_permille = cyc_per_s ? (uint32_t)((uint64_t)render_cyc * 1000u / cyc_per_s) : 0u;
            render_cyc = 0;
            sec_start += 1000u;
        }
        nav_poll();
        uint32_t c0 = os_cycles();
        uint32_t next = lv_timer_handler();     /* animacje, dotyk, rysowanie */
        render_cyc += os_cycles() - c0;
        ui_scope_poll();
        screen_off_check();
        if (next > 10u)
            next = 10u;                     /* dotyk sprawdzamy ~100 razy/s */
        os_delay(next > 0u ? next : 1u);
    }
}
