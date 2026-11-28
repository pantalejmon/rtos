/*
 * ui_charts.c — zakładka Wykresy: ostatnia minuta systemu (docs/08).
 *
 *   [ CPU zadań ][ Przełączenia ][ Sieć ]      ← wybór wykresu
 *   ┌──────────────────────────────────────┐
 *   │      ╱╲    ╱╲    ╱╲    ╱╲    ╱╲        │   60 punktów, nowy co sekundę,
 *   │ ____╱  ╲__╱  ╲__╱  ╲__╱  ╲__╱  ╲___   │   stare przesuwają się w lewo
 *   └──────────────────────────────────────┘
 *   ■ razem 26%  ■ sredni 20%  ■ gui 3%  ■ sieć 1%
 *
 * Dane zbieramy do wszystkich trzech wykresów stale — po przełączeniu od razu
 * widać całą minutę historii.
 */
#include "ui_internal.h"

#define HISTORY 60u

enum { CH_CPU, CH_SWITCH, CH_NET, CH_COUNT };

static lv_obj_t *charts[CH_COUNT];
static lv_obj_t *legend[CH_COUNT];
static lv_obj_t *scale_lbl[CH_COUNT];
static lv_chart_series_t *s_total, *s_mid, *s_gui, *s_net, *s_sw, *s_rx, *s_tx;
static uint32_t max_sw = 100, max_net = 20;
static uint32_t prev_rx, prev_tx;
static bool     have_prev;

static lv_obj_t *make_chart(lv_obj_t *tab)
{
    lv_obj_t *c = lv_chart_create(tab);
    lv_obj_set_size(c, LV_PCT(100), 112);
    lv_chart_set_type(c, LV_CHART_TYPE_LINE);
    lv_chart_set_point_count(c, HISTORY);
    lv_chart_set_update_mode(c, LV_CHART_UPDATE_MODE_SHIFT);
    lv_chart_set_div_line_count(c, 5, 7);
    lv_obj_set_style_size(c, 0, 0, LV_PART_INDICATOR);
    lv_obj_set_style_line_width(c, 2, LV_PART_ITEMS);
    return c;
}

static lv_chart_series_t *series(lv_obj_t *c, lv_color_t color)
{
    lv_chart_series_t *s = lv_chart_add_series(c, color, LV_CHART_AXIS_PRIMARY_Y);
    lv_chart_set_all_values(c, s, LV_CHART_POINT_NONE);   /* pusto, dopóki nie ma danych */
    return s;
}

static void select_cb(lv_event_t *e)
{
    lv_obj_t *btnm = lv_event_get_target_obj(e);
    uint32_t sel = lv_buttonmatrix_get_selected_button(btnm);
    for (unsigned i = 0; i < CH_COUNT; i++)
    {
        bool show = i == sel;
        lv_obj_t *objs[] = { charts[i], legend[i], scale_lbl[i] };
        for (unsigned k = 0; k < 3; k++)
        {
            if (show)
                lv_obj_set_hidden(objs[k], false);
            else
                lv_obj_set_hidden(objs[k], true);
        }
    }
}

void ui_charts_create(lv_obj_t *tab)
{
    lv_obj_set_scrollable(tab, false);
    lv_obj_set_flex_flow(tab, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(tab, 4, 0);
    lv_obj_set_style_pad_top(tab, 4, 0);

    static const char *const map[] = { "CPU zadań", "Przełączenia", "Sieć", "" };
    lv_obj_t *btnm = lv_buttonmatrix_create(tab);
    lv_buttonmatrix_set_map(btnm, map);
    lv_buttonmatrix_set_button_ctrl_all(btnm, LV_BUTTONMATRIX_CTRL_CHECKABLE);
    lv_buttonmatrix_set_one_checked(btnm, true);
    lv_buttonmatrix_set_button_ctrl(btnm, 0, LV_BUTTONMATRIX_CTRL_CHECKED);
    lv_obj_set_size(btnm, LV_PCT(100), 34);
    lv_obj_set_style_pad_all(btnm, 2, 0);
    lv_obj_add_event_cb(btnm, select_cb, LV_EVENT_VALUE_CHANGED, NULL);

    for (unsigned i = 0; i < CH_COUNT; i++)
    {
        scale_lbl[i] = ui_label(tab, 12, "");
        charts[i] = make_chart(tab);
        legend[i] = ui_label(tab, 14, "");
        lv_label_set_recolor(legend[i], true);   /* #rrggbb tekst# — kolorowe fragmenty */
    }

    lv_chart_set_axis_range(charts[CH_CPU], LV_CHART_AXIS_PRIMARY_Y, 0, 100);
    s_total = series(charts[CH_CPU], UI_C_ACCENT);
    s_mid   = series(charts[CH_CPU], ui_task_color("sredni"));
    s_gui   = series(charts[CH_CPU], ui_task_color("gui"));
    s_net   = series(charts[CH_CPU], ui_task_color("tcpip"));
    lv_label_set_text(scale_lbl[CH_CPU], "0–100% procesora, ostatnie 60 s");

    s_sw = series(charts[CH_SWITCH], ui_task_color("top"));
    s_rx = series(charts[CH_NET], UI_C_RUN);
    s_tx = series(charts[CH_NET], UI_C_READY);

    for (unsigned i = 1; i < CH_COUNT; i++)
    {
        lv_obj_set_hidden(charts[i], true);
        lv_obj_set_hidden(legend[i], true);
        lv_obj_set_hidden(scale_lbl[i], true);
    }
    have_prev = false;
}

static uint32_t pct(const app_task_row_t *r)
{
    return r == NULL || r->permille == UINT32_MAX ? 0u : (r->permille + 5u) / 10u;
}

/* Skala „ładna”: najbliższa wartość 1-2-5 × 10^n powyżej v. */
static uint32_t nice_max(uint32_t v)
{
    uint32_t m = 10;
    for (;;)
    {
        if (v <= m)      return m;
        if (v <= 2 * m)  return 2 * m;
        if (v <= 5 * m)  return 5 * m;
        m *= 10u;
    }
}

static uint32_t series_max(lv_obj_t *c, lv_chart_series_t *s)
{
    int32_t *v = lv_chart_get_series_y_array(c, s);
    uint32_t m = 0;
    for (unsigned i = 0; i < HISTORY; i++)
        if (v[i] != LV_CHART_POINT_NONE && (uint32_t)v[i] > m)
            m = (uint32_t)v[i];
    return m;
}

void ui_charts_update(const app_snapshot_t *s)
{
    /* CPU: razem i trzy zadania, które warto obserwować. */
    uint32_t total = (ui_cpu_permille(s) + 5u) / 10u;
    uint32_t mid = pct(ui_find_task(s, "sredni"));
    uint32_t gui = pct(ui_find_task(s, "gui"));
    uint32_t net = pct(ui_find_task(s, "tcpip")) + pct(ui_find_task(s, "eth"));
    lv_chart_set_next_value(charts[CH_CPU], s_total, (int32_t)total);
    lv_chart_set_next_value(charts[CH_CPU], s_mid, (int32_t)mid);
    lv_chart_set_next_value(charts[CH_CPU], s_gui, (int32_t)gui);
    lv_chart_set_next_value(charts[CH_CPU], s_net, (int32_t)net);
    lv_label_set_text_fmt(legend[CH_CPU], "#%06lx " LV_SYMBOL_STOP "# razem %lu%%   #%06lx " LV_SYMBOL_STOP "# sredni %lu%%   "
                          "#%06lx " LV_SYMBOL_STOP "# gui %lu%%   #%06lx " LV_SYMBOL_STOP "# sieć %lu%%",
                          (unsigned long)lv_color_to_u32(UI_C_ACCENT) & 0xFFFFFFu, (unsigned long)total,
                          (unsigned long)lv_color_to_u32(ui_task_color("sredni")) & 0xFFFFFFu, (unsigned long)mid,
                          (unsigned long)lv_color_to_u32(ui_task_color("gui")) & 0xFFFFFFu, (unsigned long)gui,
                          (unsigned long)lv_color_to_u32(ui_task_color("tcpip")) & 0xFFFFFFu, (unsigned long)net);

    /* Przełączenia kontekstu na sekundę — skala dopasowuje się do danych. */
    lv_chart_set_next_value(charts[CH_SWITCH], s_sw, (int32_t)s->switches);
    uint32_t m = nice_max(series_max(charts[CH_SWITCH], s_sw));
    if (m != max_sw)
    {
        max_sw = m;
        lv_chart_set_axis_range(charts[CH_SWITCH], LV_CHART_AXIS_PRIMARY_Y, 0, (int32_t)m);
    }
    lv_label_set_text_fmt(scale_lbl[CH_SWITCH], "0–%lu przełączeń kontekstu na sekundę", (unsigned long)m);
    lv_label_set_text_fmt(legend[CH_SWITCH], "teraz: %lu/s   (każde uśpienie i obudzenie zadania to dwa)",
                          (unsigned long)s->switches);

    /* Sieć: ramki na sekundę (różnica liczników z kolejnych migawek). */
    uint32_t rx = 0, tx = 0;
    if (have_prev)
    {
        rx = s->net.rx_frames - prev_rx;
        tx = s->net.tx_frames - prev_tx;
    }
    prev_rx = s->net.rx_frames;
    prev_tx = s->net.tx_frames;
    have_prev = true;
    lv_chart_set_next_value(charts[CH_NET], s_rx, (int32_t)rx);
    lv_chart_set_next_value(charts[CH_NET], s_tx, (int32_t)tx);
    uint32_t mr = series_max(charts[CH_NET], s_rx), mt = series_max(charts[CH_NET], s_tx);
    m = nice_max(mr > mt ? mr : mt);
    if (m != max_net)
    {
        max_net = m;
        lv_chart_set_axis_range(charts[CH_NET], LV_CHART_AXIS_PRIMARY_Y, 0, (int32_t)m);
    }
    lv_label_set_text_fmt(scale_lbl[CH_NET], "0–%lu ramek Ethernet na sekundę", (unsigned long)m);
    lv_label_set_text_fmt(legend[CH_NET], "#%06lx " LV_SYMBOL_STOP "# odebrane %lu/s   #%06lx " LV_SYMBOL_STOP "# wysłane %lu/s",
                          (unsigned long)lv_color_to_u32(UI_C_RUN) & 0xFFFFFFu, (unsigned long)rx,
                          (unsigned long)lv_color_to_u32(UI_C_READY) & 0xFFFFFFu, (unsigned long)tx);
}
