/*
 * ui.c — szkielet interfejsu: pasek stanu, zakładki, pętla zadania gui (docs/08).
 *
 *   ┌──────────────────────────────────────────────┐
 *   │ JJ OS   ● 10.0.0.156        CPU 26%  01:23:45 │  pasek stanu (28 px)
 *   ├──────────────────────────────────────────────┤
 *   │                 treść zakładki                │  200 px
 *   ├───────┬───────┬───────┬──────┬───────┬───────┤
 *   │ Start │Zadania│Wykresy│ Oscyl│ Sieć  │Ustaw. │  pasek zakładek (44 px)
 *   └───────┴───────┴───────┴──────┴───────┴───────┘
 *
 * Pętla zadania gui:  lv_timer_handler() → śpij tyle, ile LVGL każe (≤ 30 ms).
 * LVGL rysuje tylko to, co się zmieniło. Gdy nic się nie dzieje, zadanie
 * gui prawie nie zużywa procesora.
 */
#include "ui.h"

#include <stdio.h>
#include <string.h>

#include "bsp.h"
#include "os.h"
#include "ui_internal.h"

bool     ui_dark = true;
uint32_t ui_screen_off_s = 60;
uint32_t ui_fps, ui_render_permille;      /* klatki/s i ile czasu procesora zjada rysowanie (‰) */

static app_snapshot_t snap;
static uint32_t       last_time_s = UINT32_MAX;
static lv_obj_t      *tabview;
static lv_obj_t      *st_ip, *st_cpu, *st_time;
static bool           screen_off, wake_pending;
static volatile int   tab_request = -1;    /* z innego zadania: ui_show_tab() */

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
        { "wysoki", LV_PALETTE_RED },    { "sredni", LV_PALETTE_ORANGE },
        { "niski",  LV_PALETTE_BLUE },   { "gui",    LV_PALETTE_PURPLE },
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

/* ---- Pasek stanu ------------------------------------------------------------- */

static void status_bar_create(lv_obj_t *scr)
{
    lv_obj_t *bar = lv_obj_create(scr);
    lv_obj_remove_style_all(bar);
    lv_obj_set_size(bar, LV_PCT(100), 28);
    lv_obj_set_style_bg_opa(bar, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(bar, ui_dark ? lv_color_hex(0x101418) : lv_color_hex(0xdfe6ea), 0);
    lv_obj_set_style_pad_hor(bar, 10, 0);
    lv_obj_set_flex_flow(bar, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(bar, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(bar, 12, 0);
    lv_obj_set_scrollable(bar, false);

    lv_obj_t *t = ui_label(bar, 16, OS_NAME);
    lv_obj_set_style_text_color(t, UI_C_ACCENT, 0);
    st_ip = ui_label(bar, 14, LV_SYMBOL_WIFI " ...");
    lv_obj_set_flex_grow(st_ip, 1);          /* rozpycha: reszta ląduje po prawej */
    st_cpu = ui_label(bar, 14, "CPU -");
    st_time = ui_label(bar, 14, "00:00:00");
}

static void status_bar_update(const app_snapshot_t *s)
{
    const net_info_t *n = &s->net;
    if (!n->hw)
        lv_label_set_text(st_ip, "bez sieci");
    else if (!n->link)
        lv_label_set_text(st_ip, LV_SYMBOL_CLOSE " kabel odłączony");
    else if (n->ip[0] == 0u)
        lv_label_set_text(st_ip, LV_SYMBOL_REFRESH " DHCP...");
    else
        lv_label_set_text_fmt(st_ip, LV_SYMBOL_WIFI " %u.%u.%u.%u", n->ip[0], n->ip[1], n->ip[2], n->ip[3]);
    lv_obj_set_style_text_color(st_ip, n->link && n->ip[0] ? UI_C_RUN : UI_C_SLEEP, 0);

    uint32_t cpu = ui_cpu_permille(s);
    lv_label_set_text_fmt(st_cpu, "CPU %lu%%", (unsigned long)((cpu + 5u) / 10u));
    uint32_t t = s->time_s;
    lv_label_set_text_fmt(st_time, "%02lu:%02lu:%02lu", (unsigned long)(t / 3600u),
                          (unsigned long)(t / 60u % 60u), (unsigned long)(t % 60u));
}

/* ---- Budowa całości ---------------------------------------------------------- */

/* fade_ms > 0: nowy ekran wyłania się płynnie (po ekranie startowym). */
static void build_ex(uint32_t active_tab, uint32_t fade_ms)
{
    lv_display_t *d = lv_display_get_default();
    lv_theme_t *th = lv_theme_default_init(d, UI_C_ACCENT, lv_palette_main(LV_PALETTE_ORANGE),
                                           ui_dark, gui_font(14));
    lv_display_set_theme(d, th);

    lv_obj_t *old = lv_screen_active();
    lv_obj_t *scr = lv_obj_create(NULL);
    lv_obj_set_flex_flow(scr, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(scr, 0, 0);
    lv_obj_set_style_pad_row(scr, 0, 0);
    lv_obj_set_scrollable(scr, false);

    status_bar_create(scr);

    tabview = lv_tabview_create(scr);
    lv_obj_set_width(tabview, LV_PCT(100));
    lv_obj_set_flex_grow(tabview, 1);
    lv_tabview_set_tab_bar_position(tabview, LV_DIR_BOTTOM);
    lv_tabview_set_tab_bar_size(tabview, 44);
    lv_obj_t *tab_bar = lv_tabview_get_tab_bar(tabview);
    lv_obj_set_style_text_font(tab_bar, gui_font(12), 0);
    /* Ikona i podpis to dwie linie jednej etykiety: wyśrodkuj obie (domyślnie
     * do lewej — ikona „uciekała” w bok względem podpisu). */
    lv_obj_set_style_text_align(tab_bar, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_line_space(tab_bar, 2, 0);
    /* Przewijanie zakładek palcem wyłączone: kolidowałoby z suwakami i listą. */
    lv_obj_set_scrollable(lv_tabview_get_content(tabview), false);

    static const struct {
        const char *name;
        void (*create)(lv_obj_t *);
    } tabs[] = {
        { LV_SYMBOL_HOME     "\nStart",      ui_home_create },
        { LV_SYMBOL_LIST     "\nZadania",    ui_tasks_create },
        { LV_SYMBOL_IMAGE    "\nWykresy",    ui_charts_create },
        { LV_SYMBOL_EYE_OPEN "\nOscyloskop", ui_scope_create },
        { LV_SYMBOL_WIFI     "\nSieć",       ui_net_create },
        { LV_SYMBOL_SETTINGS "\nUstawienia", ui_settings_create },
    };
    for (unsigned i = 0; i < sizeof tabs / sizeof tabs[0]; i++)
    {
        lv_obj_t *tab = lv_tabview_add_tab(tabview, tabs[i].name);
        lv_obj_set_style_pad_all(tab, 8, 0);
        tabs[i].create(tab);
    }
    lv_tabview_set_active(tabview, active_tab, LV_ANIM_OFF);

    if (fade_ms > 0u)
        lv_screen_load_anim(scr, LV_SCREEN_LOAD_ANIM_FADE_IN, fade_ms, 0, true);   /* stary usunie sam */
    else
    {
        lv_screen_load(scr);
        if (old != NULL)
            lv_obj_delete(old);
    }
    last_time_s = UINT32_MAX;               /* wypełnij nowe kontrolki od razu */
}

static void build(uint32_t active_tab)
{
    build_ex(active_tab, 0);
}

/* ---- Ekran startowy -------------------------------------------------------------- */

/*
 * Zamiast białego ekranu po resecie (docs/08): podświetlenie jest zgaszone od
 * pierwszej instrukcji (bsp_init), a zapalamy je dopiero, gdy na ekranie jest
 * logo. Pasek „ładuje się” przez ~1,5 s — w tym czasie sieć bierze adres z DHCP,
 * a my w tle budujemy pulpit.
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
    build(lv_tabview_get_tab_active(tabview));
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
    ui_home_update(&snap);
    ui_tasks_update(&snap);
    ui_charts_update(&snap);
    ui_scope_update(&snap);
    ui_net_update(&snap);
    ui_settings_update(&snap);
}

/* ---- Dotyk i wygaszanie ekranu -------------------------------------------------- */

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
        screen_off = false;
        bsp_display_backlight(true);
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

void ui_show_tab(unsigned n)
{
    tab_request = (int)n;               /* zapis 32 bitów: atomowy; LVGL dotknie tylko zadanie gui */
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
    build_ex(0, 400);                       /* pulpit wyłania się z ekranu startowego */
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
        int req = tab_request;
        if (req >= 0)
        {
            tab_request = -1;
            if ((uint32_t)req < lv_tabview_get_tab_count(tabview))
                lv_tabview_set_active(tabview, (uint32_t)req, LV_ANIM_ON);
            lv_display_trigger_activity(lv_display_get_default());
            if (screen_off)
            {
                screen_off = false;
                bsp_display_backlight(true);
            }
        }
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
