/*
 * ui_overview.c — Monitor systemu, zakładka Przegląd: najważniejsze liczby na jeden rzut oka (docs/08).
 *
 *   ╭────────╮   01:23:45  czas działania
 *  │  26 %  │   13 zadań · 2034 przełączeń/s
 *   ╰─CPU────╯   Stosy zadań  ████░░░  34 %
 *                Sterta LVGL  ███░░░░  41 %
 *                ● 10.0.0.156 · 100 Mbit/s
 *                ▁▂▃▂▅▃▂▁▂▃▅▇▅  CPU, ostatnia minuta
 */
#include "ui_internal.h"

#define HISTORY 60u

static lv_obj_t *arc, *arc_val, *uptime, *info, *bar_stack, *lbl_stack, *bar_heap, *lbl_heap, *net;
static lv_obj_t *chart;
static lv_chart_series_t *ser_cpu;

static lv_obj_t *bar_line(lv_obj_t *parent, const char *name, lv_obj_t **bar, lv_obj_t **val)
{
    lv_obj_t *row = ui_row(parent);
    lv_obj_t *l = ui_label(row, 14, name);
    lv_obj_set_width(l, 96);
    *bar = ui_bar(row, 90, 10, UI_C_ACCENT);
    *val = ui_label(row, 14, "-");
    return row;
}

void ui_overview_create(lv_obj_t *tab)
{
    lv_obj_set_scrollable(tab, false);

    /* Wskaźnik CPU: łuk 270° jak w samochodzie. Bez „gałki” i bez klikania —
     * to tylko wskaźnik, nie suwak. */
    arc = lv_arc_create(tab);
    lv_obj_set_size(arc, 150, 150);
    lv_obj_align(arc, LV_ALIGN_LEFT_MID, 0, 0);
    lv_arc_set_rotation(arc, 135);
    lv_arc_set_bg_angles(arc, 0, 270);
    lv_arc_set_range(arc, 0, 100);
    lv_arc_set_value(arc, 0);
    lv_obj_remove_style(arc, NULL, LV_PART_KNOB);
    lv_obj_set_clickable(arc, false);
    lv_obj_set_style_arc_width(arc, 14, LV_PART_MAIN);
    lv_obj_set_style_arc_width(arc, 14, LV_PART_INDICATOR);

    arc_val = ui_label(arc, 32, "-");
    lv_obj_align(arc_val, LV_ALIGN_CENTER, 0, -6);
    lv_obj_t *cap = ui_label(arc, 14, "CPU");
    lv_obj_align(cap, LV_ALIGN_CENTER, 0, 26);

    lv_obj_t *col = ui_column(tab);
    lv_obj_align(col, LV_ALIGN_TOP_LEFT, 165, 0);
    lv_obj_set_flex_align(col, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);

    lv_obj_t *r = ui_row(col);
    uptime = ui_label(r, 20, "00:00:00");
    ui_label(r, 12, "czas działania");
    info = ui_label(col, 14, "-");
    bar_line(col, "Stosy zadań", &bar_stack, &lbl_stack);
    bar_line(col, "Sterta LVGL", &bar_heap, &lbl_heap);
    net = ui_label(col, 14, "-");

    /* Mała historia CPU: 60 punktów co sekundę, bez osi — „sparkline”. */
    chart = lv_chart_create(col);
    lv_obj_set_size(chart, 290, 46);
    lv_chart_set_type(chart, LV_CHART_TYPE_LINE);
    lv_chart_set_point_count(chart, HISTORY);
    lv_chart_set_axis_range(chart, LV_CHART_AXIS_PRIMARY_Y, 0, 100);
    lv_chart_set_update_mode(chart, LV_CHART_UPDATE_MODE_SHIFT);
    lv_chart_set_div_line_count(chart, 0, 0);
    lv_obj_set_style_size(chart, 0, 0, LV_PART_INDICATOR);     /* bez kropek na punktach */
    lv_obj_set_style_pad_all(chart, 2, 0);
    ser_cpu = lv_chart_add_series(chart, UI_C_ACCENT, LV_CHART_AXIS_PRIMARY_Y);
    lv_chart_set_all_values(chart, ser_cpu, LV_CHART_POINT_NONE);
}

void ui_overview_update(const app_snapshot_t *s)
{
    uint32_t cpu = (ui_cpu_permille(s) + 5u) / 10u;
    lv_arc_set_value(arc, (int32_t)cpu);
    lv_label_set_text_fmt(arc_val, "%lu%%", (unsigned long)cpu);
    lv_obj_set_style_arc_color(arc, cpu >= 80u ? UI_C_EXIT : cpu >= 50u ? UI_C_READY : UI_C_ACCENT,
                               LV_PART_INDICATOR);

    uint32_t t = s->time_s;
    lv_label_set_text_fmt(uptime, "%02lu:%02lu:%02lu", (unsigned long)(t / 3600u),
                          (unsigned long)(t / 60u % 60u), (unsigned long)(t % 60u));

    unsigned n = 0;
    uint32_t used = 0, size = 0;
    for (unsigned i = 0; i < s->n_tasks; i++)
    {
        if (s->task[i].tcb == NULL)
            continue;
        n++;
        used += s->task[i].stack_used;
        size += s->task[i].stack_size;
    }
    lv_label_set_text_fmt(info, "%u zadań · %lu przełączeń/s · %lu kl./s", n,
                          (unsigned long)s->switches, (unsigned long)ui_fps);

    uint32_t pct = size ? used * 100u / size : 0u;
    lv_bar_set_value(bar_stack, (int32_t)pct, LV_ANIM_ON);
    lv_label_set_text_fmt(lbl_stack, "%lu%% z %lu KB", (unsigned long)pct, (unsigned long)(size / 1024u));

    lv_mem_monitor_t mon;
    lv_mem_monitor(&mon);
    lv_bar_set_value(bar_heap, mon.used_pct, LV_ANIM_ON);
    if (mon.total_size >= 1024u * 1024u)
        lv_label_set_text_fmt(lbl_heap, "%u%% z %lu MB", mon.used_pct,
                              (unsigned long)((mon.total_size + 512u * 1024u) / (1024u * 1024u)));
    else
        lv_label_set_text_fmt(lbl_heap, "%u%% z %lu KB", mon.used_pct,
                              (unsigned long)(mon.total_size / 1024u));

    const net_info_t *ni = &s->net;
    if (ni->hw && ni->link && ni->ip[0] != 0u)
        lv_label_set_text_fmt(net, LV_SYMBOL_OK " %u.%u.%u.%u · %u Mbit/s · www: %lu",
                              ni->ip[0], ni->ip[1], ni->ip[2], ni->ip[3], ni->mbps,
                              (unsigned long)s->www_requests);
    else
        lv_label_set_text(net, ni->hw ? LV_SYMBOL_WARNING " sieć: brak łącza lub adresu"
                                      : "sieć: brak sprzętu");

    lv_chart_set_next_value(chart, ser_cpu, (int32_t)cpu);
}
