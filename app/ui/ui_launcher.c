/*
 * ui_launcher.c — pulpit z widżetami i menu aplikacji, jak w telefonie (docs/08).
 *
 * Pulpit (UI_HOME):
 *   ╭──────────────────────────╮ ╭──────────╮ ╭──────────╮
 *   │ JJ OS                    │ │   ╭──╮   │ │ Sieć     │
 *   │ 01:23:45                 │ │   │9%│   │ │ 10.0.0.  │   widżety: czas działania,
 *   │ czas działania           │ │   ╰──╯   │ │ 156      │   CPU (łuk), sieć
 *   │ ▁▂▃▂▅▃▂▁  CPU, minuta    │ │   CPU    │ │ 100 Mb/s │
 *   ╰──────────────────────────╯ ╰──────────╯ ╰──────────╯
 *              ╭─────────────────────────────────╮
 *              │  [▂▅]  [>_]  [⠿]  [●●]  [≡]     │   dok: ulubione + przycisk menu
 *              ╰─────────────────────────────────╯
 *
 * Menu aplikacji (UI_MENU): siatka wszystkich ikon z podpisami. Otwiera je
 * przycisk ⠿ w doku albo przesunięcie palcem w górę; w dół — powrót na pulpit.
 *
 * Ikony nie są obrazkami: każda to zaokrąglony kafelek z gradientem, a znak
 * w środku rysujemy prostymi figurami (prostokąty, koła, linie) w draw_cb.
 * Rysunek jest zaprojektowany na kafelek 72 px i skalowany (P()), więc ta
 * sama ikona jest duża w menu i mała w doku.
 */
#include "ui_internal.h"

#define TILE_MENU 72                        /* kafelek w menu */
#define TILE_DOCK 46                        /* kafelek w doku */
#define HISTORY   60u                       /* punkty wykresu CPU: ostatnia minuta */

static lv_obj_t *w_uptime, *w_info, *w_chart, *w_arc, *w_cpu, *w_ip, *w_net2, *w_net_icon;
static lv_chart_series_t *w_ser;

static const struct {
    const char *name;                       /* podpis pod ikoną (krótki) */
    uint32_t    top, bottom;                /* gradient kafelka */
} apps[UI_APP_COUNT] = {
    [UI_APP_MONITOR]  = { "Monitor",        0x4db6ac, 0x00695c },
    [UI_APP_LOG]      = { "Dziennik",       0x546e7a, 0x1c262b },
    [UI_APP_GAME]     = { "Rozszczepienie", 0x7e57c2, 0x311b92 },
    [UI_APP_SETTINGS] = { "Ustawienia",     0x78909c, 0x37474f },
    [UI_APP_ABOUT]    = { "O systemie",     0x42a5f5, 0x0d47a1 },
    [UI_APP_XDRIVE]   = { "xDrive",         0xffa726, 0xbf360c },
    [UI_APP_DTC]      = { "Błędy",          0xef5350, 0x8e0000 },
    [UI_APP_LIVE]     = { "Odczyty",        0x26c6da, 0x00606f },
};

#define ICON_MENU UI_APP_COUNT              /* „aplikacja” z doku: przycisk menu */

/* ---- Rysowanie ikon ---------------------------------------------------------------- */

static int32_t ix, iy, isz;                 /* kafelek, który teraz rysujemy */

/* Współrzędna z projektu 72 px → piksele tego kafelka. */
static int32_t P(int32_t v)
{
    return v * isz / 72;
}

static void fill(lv_layer_t *layer, int32_t x1, int32_t y1, int32_t x2, int32_t y2,
                 lv_color_t c, lv_opa_t opa, int32_t radius)
{
    lv_draw_rect_dsc_t d;
    lv_draw_rect_dsc_init(&d);
    d.bg_color = c;
    d.bg_opa = opa;
    d.radius = radius;
    lv_area_t a = { ix + P(x1), iy + P(y1), ix + P(x2), iy + P(y2) };
    lv_draw_rect(layer, &d, &a);
}

static void circle(lv_layer_t *layer, int32_t cx, int32_t cy, int32_t r, lv_color_t c, lv_opa_t opa)
{
    lv_draw_rect_dsc_t d;
    lv_draw_rect_dsc_init(&d);
    d.bg_color = c;
    d.bg_opa = opa;
    d.radius = LV_RADIUS_CIRCLE;
    int32_t pr = P(r) > 1 ? P(r) : 1;
    lv_area_t a = { ix + P(cx) - pr, iy + P(cy) - pr, ix + P(cx) + pr, iy + P(cy) + pr };
    lv_draw_rect(layer, &d, &a);
}

static void line(lv_layer_t *layer, int32_t x1, int32_t y1, int32_t x2, int32_t y2,
                 int32_t w, lv_color_t c, lv_opa_t opa)
{
    lv_draw_line_dsc_t d;
    lv_draw_line_dsc_init(&d);
    d.color = c;
    d.opa = opa;
    d.width = P(w) > 1 ? P(w) : 1;
    d.round_start = d.round_end = 1;
    d.p1.x = ix + P(x1); d.p1.y = iy + P(y1);
    d.p2.x = ix + P(x2); d.p2.y = iy + P(y2);
    lv_draw_line(layer, &d);
}

static void icon_draw_cb(lv_event_t *e)
{
    lv_obj_t *tile = lv_event_get_target_obj(e);
    lv_layer_t *layer = lv_event_get_layer(e);
    int app = (int)(intptr_t)lv_event_get_user_data(e);
    lv_area_t a;
    lv_obj_get_coords(tile, &a);
    ix = a.x1;
    iy = a.y1;
    isz = lv_area_get_width(&a);
    lv_color_t w = lv_color_white();

    switch (app)
    {
    case UI_APP_MONITOR:
    {
        /* Słupki „obciążenia” i linia bazowa. */
        static const int8_t h[4] = { 16, 30, 22, 38 };
        for (int i = 0; i < 4; i++)
            fill(layer, 15 + i * 11, 54 - h[i], 22 + i * 11, 54, w, LV_OPA_90, 2);
        line(layer, 12, 58, 60, 58, 2, w, LV_OPA_60);
        break;
    }
    case UI_APP_LOG:
        /* Znak zachęty terminala „>_” i dwie linie „tekstu” nad nim. */
        line(layer, 14, 18, 46, 18, 3, w, LV_OPA_40);
        line(layer, 14, 26, 56, 26, 3, w, LV_OPA_40);
        line(layer, 16, 36, 28, 45, 4, w, LV_OPA_COVER);
        line(layer, 28, 45, 16, 54, 4, w, LV_OPA_COVER);
        fill(layer, 34, 51, 54, 55, lv_palette_main(LV_PALETTE_GREEN), LV_OPA_COVER, 1);
        break;
    case UI_APP_GAME:
    {
        /* Kratka 3 × 3 z kulkami dwóch graczy. */
        for (int i = 1; i < 3; i++)
        {
            line(layer, 12 + i * 16, 12, 12 + i * 16, 60, 1, w, LV_OPA_40);
            line(layer, 12, 12 + i * 16, 60, 12 + i * 16, 1, w, LV_OPA_40);
        }
        lv_color_t red = lv_palette_main(LV_PALETTE_RED), blue = lv_palette_main(LV_PALETTE_LIGHT_BLUE);
        circle(layer, 20, 20, 5, red, LV_OPA_COVER);
        circle(layer, 31, 36, 5, red, LV_OPA_COVER);
        circle(layer, 41, 36, 5, red, LV_OPA_COVER);
        circle(layer, 52, 52, 5, blue, LV_OPA_COVER);
        circle(layer, 52, 20, 5, blue, LV_OPA_COVER);
        break;
    }
    case UI_APP_SETTINGS:
    {
        /* Trzy suwaki z gałkami w różnych miejscach. */
        static const int8_t knob[3] = { 22, 46, 32 };
        for (int i = 0; i < 3; i++)
        {
            line(layer, 14, 22 + i * 14, 58, 22 + i * 14, 3, w, LV_OPA_60);
            circle(layer, knob[i], 22 + i * 14, 5, w, LV_OPA_COVER);
        }
        break;
    }
    case UI_APP_ABOUT:
    {
        /* „i” w okręgu. */
        lv_draw_arc_dsc_t d;
        lv_draw_arc_dsc_init(&d);
        d.color = w;
        d.width = P(4);
        d.center.x = ix + P(36);
        d.center.y = iy + P(36);
        d.radius = (uint16_t)P(22);
        d.start_angle = 0;
        d.end_angle = 360;
        lv_draw_arc(layer, &d);
        circle(layer, 36, 26, 3, w, LV_OPA_COVER);
        fill(layer, 33, 33, 39, 49, w, LV_OPA_COVER, 2);
        break;
    }
    case UI_APP_XDRIVE:
    {
        /* Napęd z góry: dwie osie z kołami, wał tylny i jaśniejszy wał przedni. */
        for (int i = 0; i < 2; i++)
        {
            int32_t x = i ? 54 : 18;
            line(layer, x, 16, x, 56, 3, w, LV_OPA_COVER);
            fill(layer, x - 6, 10, x + 6, 20, w, LV_OPA_COVER, 2);
            fill(layer, x - 6, 52, x + 6, 62, w, LV_OPA_COVER, 2);
        }
        fill(layer, 30, 30, 42, 42, w, LV_OPA_90, 2);   /* LMV */
        line(layer, 42, 36, 54, 36, 3, w, LV_OPA_COVER);
        line(layer, 18, 36, 30, 36, 5, lv_color_hex(0xfff3e0), LV_OPA_COVER);
        break;
    }
    case UI_APP_DTC:
    {
        /* Trójkąt ostrzegawczy z wykrzyknikiem — jak kontrolka. */
        lv_color_t y = lv_color_hex(0xffeb3b);
        line(layer, 36, 14, 60, 56, 5, y, LV_OPA_COVER);
        line(layer, 60, 56, 12, 56, 5, y, LV_OPA_COVER);
        line(layer, 12, 56, 36, 14, 5, y, LV_OPA_COVER);
        line(layer, 36, 28, 36, 42, 5, w, LV_OPA_COVER);
        circle(layer, 36, 50, 3, w, LV_OPA_COVER);
        break;
    }
    case UI_APP_LIVE:
    {
        /* Zegar: łuk ze wskazówką. */
        lv_draw_arc_dsc_t d;
        lv_draw_arc_dsc_init(&d);
        d.color = w;
        d.width = P(5);
        d.center.x = ix + P(36);
        d.center.y = iy + P(42);
        d.radius = (uint16_t)P(24);
        d.start_angle = 150;
        d.end_angle = 30;
        lv_draw_arc(layer, &d);
        line(layer, 36, 42, 50, 26, 4, lv_color_hex(0xffeb3b), LV_OPA_COVER);
        circle(layer, 36, 42, 4, w, LV_OPA_COVER);
        break;
    }
    default:
        /* Przycisk menu: siatka 3 × 3 kropek. */
        for (int r = 0; r < 3; r++)
            for (int c = 0; c < 3; c++)
                circle(layer, 22 + c * 14, 22 + r * 14, 4, w, LV_OPA_COVER);
        break;
    }
}

static void icon_click_cb(lv_event_t *e)
{
    int app = (int)(intptr_t)lv_event_get_user_data(e);
    ui_open(app == ICON_MENU ? UI_MENU : app);
}

static lv_obj_t *tile_create(lv_obj_t *parent, int app, int32_t size)
{
    uint32_t top = app == ICON_MENU ? 0x90a4ae : apps[app].top;
    uint32_t bottom = app == ICON_MENU ? 0x546e7a : apps[app].bottom;

    lv_obj_t *tile = lv_obj_create(parent);
    lv_obj_remove_style_all(tile);
    lv_obj_set_size(tile, size, size);
    lv_obj_set_style_radius(tile, size / 4, 0);
    lv_obj_set_style_bg_opa(tile, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(tile, lv_color_hex(top), 0);
    lv_obj_set_style_bg_grad_color(tile, lv_color_hex(bottom), 0);
    lv_obj_set_style_bg_grad_dir(tile, LV_GRAD_DIR_VER, 0);
    /* Wciśnięty: ciemniejszy — palec „wgniata” ikonę. */
    lv_obj_set_style_bg_color(tile, lv_color_mix(lv_color_black(), lv_color_hex(top), 70), LV_STATE_PRESSED);
    lv_obj_set_style_bg_grad_color(tile, lv_color_mix(lv_color_black(), lv_color_hex(bottom), 70), LV_STATE_PRESSED);
    lv_obj_set_clickable(tile, true);
    lv_obj_set_scrollable(tile, false);
    lv_obj_add_event_cb(tile, icon_draw_cb, LV_EVENT_DRAW_MAIN_END, (void *)(intptr_t)app);
    lv_obj_add_event_cb(tile, icon_click_cb, LV_EVENT_CLICKED, (void *)(intptr_t)app);
    return tile;
}

static lv_color_t text_color(void)
{
    return ui_dark ? lv_color_hex(0xe0e6ea) : lv_color_hex(0x263238);
}

/* Tapeta: pionowy gradient od morskiego do prawie czarnego (jasna w jasnym motywie). */
static void wallpaper(lv_obj_t *scr, bool darker)
{
    uint32_t top = ui_dark ? (darker ? 0x0b2629 : 0x0f3a3d) : (darker ? 0xb9d9d5 : 0xcde7e4);
    lv_obj_set_style_bg_color(scr, lv_color_hex(top), 0);
    lv_obj_set_style_bg_grad_color(scr, ui_dark ? lv_color_hex(0x0a0d10) : lv_color_hex(0xf5f8f9), 0);
    lv_obj_set_style_bg_grad_dir(scr, LV_GRAD_DIR_VER, 0);
}

/* Przesunięcie palcem: na pulpicie w górę = menu, w menu w dół = pulpit. */
static void gesture_cb(lv_event_t *e)
{
    int target = (int)(intptr_t)lv_event_get_user_data(e);
    lv_dir_t dir = lv_indev_get_gesture_dir(lv_indev_active());
    if ((target == UI_MENU && dir == LV_DIR_TOP) || (target == UI_HOME && dir == LV_DIR_BOTTOM))
        ui_open(target);
}

/* ---- Pulpit: widżety ------------------------------------------------------------------ */

static lv_obj_t *card(lv_obj_t *parent, int32_t x, int32_t w, int32_t h)
{
    lv_obj_t *c = lv_obj_create(parent);
    lv_obj_remove_style_all(c);
    lv_obj_set_size(c, w, h);
    lv_obj_set_pos(c, x, 8);
    lv_obj_set_style_radius(c, 18, 0);
    lv_obj_set_style_bg_color(c, lv_color_white(), 0);
    lv_obj_set_style_bg_opa(c, ui_dark ? LV_OPA_10 : LV_OPA_70, 0);
    lv_obj_set_style_pad_all(c, 12, 0);
    lv_obj_set_scrollable(c, false);
    lv_obj_set_style_text_color(c, text_color(), 0);
    return c;
}

static lv_obj_t *caption(lv_obj_t *parent, const char *text)
{
    lv_obj_t *l = ui_label(parent, 12, text);
    lv_obj_set_style_text_color(l, UI_C_SLEEP, 0);
    return l;
}

static void widgets_create(lv_obj_t *scr)
{
    /* Zegar: czas działania i minuta historii CPU. */
    lv_obj_t *c = card(scr, 12, 232, 160);
    lv_obj_t *name = ui_label(c, 14, OS_NAME);
    lv_obj_set_style_text_color(name, UI_C_ACCENT, 0);
    w_uptime = ui_label(c, 44, "00:00:00");
    lv_obj_align(w_uptime, LV_ALIGN_TOP_LEFT, 0, 16);
    lv_obj_t *cap = caption(c, "czas działania");
    lv_obj_align(cap, LV_ALIGN_TOP_LEFT, 2, 66);
    w_info = ui_label(c, 12, "");
    lv_obj_align(w_info, LV_ALIGN_TOP_LEFT, 2, 84);

    w_chart = lv_chart_create(c);
    lv_obj_set_size(w_chart, 208, 34);
    lv_obj_align(w_chart, LV_ALIGN_BOTTOM_LEFT, 0, 0);
    lv_chart_set_type(w_chart, LV_CHART_TYPE_LINE);
    lv_chart_set_point_count(w_chart, HISTORY);
    lv_chart_set_axis_range(w_chart, LV_CHART_AXIS_PRIMARY_Y, 0, 100);
    lv_chart_set_update_mode(w_chart, LV_CHART_UPDATE_MODE_SHIFT);
    lv_chart_set_div_line_count(w_chart, 0, 0);
    lv_obj_set_style_size(w_chart, 0, 0, LV_PART_INDICATOR);   /* bez kropek na punktach */
    lv_obj_set_style_bg_opa(w_chart, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(w_chart, 0, 0);
    lv_obj_set_style_pad_all(w_chart, 0, 0);
    w_ser = lv_chart_add_series(w_chart, UI_C_ACCENT, LV_CHART_AXIS_PRIMARY_Y);
    lv_chart_set_all_values(w_chart, w_ser, LV_CHART_POINT_NONE);

    /* CPU: łuk jak wskaźnik w samochodzie. */
    c = card(scr, 252, 104, 160);
    w_arc = lv_arc_create(c);
    lv_obj_set_size(w_arc, 80, 80);
    lv_obj_align(w_arc, LV_ALIGN_TOP_MID, 0, 6);
    lv_arc_set_rotation(w_arc, 135);
    lv_arc_set_bg_angles(w_arc, 0, 270);
    lv_arc_set_range(w_arc, 0, 100);
    lv_arc_set_value(w_arc, 0);
    lv_obj_remove_style(w_arc, NULL, LV_PART_KNOB);
    lv_obj_set_clickable(w_arc, false);
    lv_obj_set_style_arc_width(w_arc, 8, LV_PART_MAIN);
    lv_obj_set_style_arc_width(w_arc, 8, LV_PART_INDICATOR);
    w_cpu = ui_label(w_arc, 20, "-");
    lv_obj_center(w_cpu);
    lv_obj_t *t = ui_label(c, 14, "CPU");
    lv_obj_align(t, LV_ALIGN_BOTTOM_MID, 0, -18);
    caption(c, "ostatnia sekunda");
    lv_obj_align(lv_obj_get_child(c, -1), LV_ALIGN_BOTTOM_MID, 0, 0);

    /* Sieć. */
    c = card(scr, 364, 104, 160);
    w_net_icon = lv_label_create(c);
    lv_obj_set_style_text_font(w_net_icon, &lv_font_montserrat_20, 0);
    lv_label_set_text(w_net_icon, LV_SYMBOL_WIFI);
    ui_label(c, 14, "Sieć");
    lv_obj_align(lv_obj_get_child(c, -1), LV_ALIGN_TOP_LEFT, 0, 28);
    w_ip = ui_label(c, 14, "-");
    lv_obj_set_width(w_ip, 80);
    lv_label_set_long_mode(w_ip, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_align(w_ip, LV_ALIGN_TOP_LEFT, 0, 54);
    w_net2 = caption(c, "");
    lv_obj_set_width(w_net2, 80);
    lv_label_set_long_mode(w_net2, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_align(w_net2, LV_ALIGN_BOTTOM_LEFT, 0, 0);
}

static void dock_create(lv_obj_t *scr)
{
    lv_obj_t *dock = lv_obj_create(scr);
    lv_obj_remove_style_all(dock);
    lv_obj_set_size(dock, LV_SIZE_CONTENT, 62);
    lv_obj_align(dock, LV_ALIGN_BOTTOM_MID, 0, -6);
    lv_obj_set_style_radius(dock, 22, 0);
    lv_obj_set_style_bg_color(dock, lv_color_white(), 0);
    lv_obj_set_style_bg_opa(dock, ui_dark ? LV_OPA_10 : LV_OPA_60, 0);
    lv_obj_set_style_pad_hor(dock, 12, 0);
    lv_obj_set_style_pad_column(dock, 14, 0);
    lv_obj_set_flex_flow(dock, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(dock, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_scrollable(dock, false);

    /* Ulubione po bokach, menu w środku. */
    static const int dock_apps[] = { UI_APP_MONITOR, UI_APP_LOG, ICON_MENU, UI_APP_GAME, UI_APP_SETTINGS };
    for (unsigned i = 0; i < sizeof dock_apps / sizeof dock_apps[0]; i++)
        tile_create(dock, dock_apps[i], TILE_DOCK);
}

lv_obj_t *ui_desktop_create(void)
{
    lv_obj_t *scr = ui_screen_base();
    wallpaper(scr, false);
    widgets_create(scr);
    dock_create(scr);
    lv_obj_add_event_cb(scr, gesture_cb, LV_EVENT_GESTURE, (void *)(intptr_t)UI_MENU);
    return scr;
}

void ui_desktop_update(const app_snapshot_t *s)
{
    uint32_t t = s->time_s;
    lv_label_set_text_fmt(w_uptime, "%02lu:%02lu:%02lu", (unsigned long)(t / 3600u),
                          (unsigned long)(t / 60u % 60u), (unsigned long)(t % 60u));

    unsigned n = 0;
    for (unsigned i = 0; i < s->n_tasks; i++)
        if (s->task[i].tcb != NULL)
            n++;
    lv_label_set_text_fmt(w_info, "%u zadań · %lu przełączeń/s", n, (unsigned long)s->switches);

    uint32_t cpu = (ui_cpu_permille(s) + 5u) / 10u;
    lv_arc_set_value(w_arc, (int32_t)cpu);
    lv_obj_set_style_arc_color(w_arc, cpu >= 80u ? UI_C_EXIT : cpu >= 50u ? UI_C_READY : UI_C_ACCENT,
                               LV_PART_INDICATOR);
    lv_label_set_text_fmt(w_cpu, "%lu%%", (unsigned long)cpu);
    lv_chart_set_next_value(w_chart, w_ser, (int32_t)cpu);

    const net_info_t *ni = &s->net;
    bool up = ni->hw && ni->link && ni->ip[0] != 0u;
    lv_obj_set_style_text_color(w_net_icon, up ? UI_C_RUN : UI_C_SLEEP, 0);
    if (up)
    {
        lv_label_set_text_fmt(w_ip, "%u.%u.%u.%u", ni->ip[0], ni->ip[1], ni->ip[2], ni->ip[3]);
        lv_label_set_text_fmt(w_net2, "%u Mbit/s\nwww: %lu", ni->mbps, (unsigned long)s->www_requests);
    }
    else
    {
        lv_label_set_text(w_ip, !ni->hw ? "brak sprzętu" : !ni->link ? "kabel odłączony" : "DHCP...");
        lv_label_set_text(w_net2, ni->hw && !ni->link ? "podłącz kabel do routera" : "");
    }
}

/* ---- Menu aplikacji ------------------------------------------------------------------ */

lv_obj_t *ui_menu_create(void)
{
    lv_obj_t *scr = ui_screen_base();
    wallpaper(scr, true);
    lv_obj_add_event_cb(scr, gesture_cb, LV_EVENT_GESTURE, (void *)(intptr_t)UI_HOME);

    lv_obj_t *title = ui_label(scr, 14, "Aplikacje");
    lv_obj_set_style_text_color(title, text_color(), 0);
    lv_obj_align(title, LV_ALIGN_TOP_MID, 0, 4);

    /* Siatka: 4 kolumny; kolejne aplikacje zawijają się do następnego wiersza. */
    lv_obj_t *grid = lv_obj_create(scr);
    lv_obj_remove_style_all(grid);
    lv_obj_set_size(grid, 456, 192);
    lv_obj_align(grid, LV_ALIGN_TOP_MID, 0, 26);
    lv_obj_set_flex_flow(grid, LV_FLEX_FLOW_ROW_WRAP);
    lv_obj_set_flex_align(grid, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    lv_obj_set_style_pad_row(grid, 6, 0);
    lv_obj_set_scrollable(grid, false);

    for (int a = 0; a < UI_APP_COUNT; a++)
    {
        lv_obj_t *cell = ui_column(grid);
        lv_obj_set_width(cell, 114);
        lv_obj_set_style_pad_row(cell, 6, 0);
        lv_obj_set_flex_align(cell, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        tile_create(cell, a, TILE_MENU);
        lv_obj_t *l = ui_label(cell, 12, apps[a].name);
        lv_obj_set_style_text_color(l, text_color(), 0);
    }

    lv_obj_t *hint = caption(scr, LV_SYMBOL_DOWN "  pulpit: przesuń w dół albo B1");
    lv_obj_align(hint, LV_ALIGN_BOTTOM_RIGHT, -14, -8);
    return scr;
}
