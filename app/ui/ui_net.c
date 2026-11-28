/*
 * ui_net.c — zakładka Sieć: adres, łącze, liczniki i ruch na żywo (docs/07, docs/08).
 */
#include "ui_internal.h"

#define HISTORY 60u

static lv_obj_t *val_ip, *val_mask, *val_gw, *val_mac, *val_link, *val_name;
static lv_obj_t *cnt, *chart;
static lv_chart_series_t *s_rx, *s_tx;
static uint32_t prev_rx, prev_tx;
static bool     have_prev;

static lv_obj_t *kv(lv_obj_t *parent, const char *key)
{
    lv_obj_t *row = ui_row(parent);
    lv_obj_t *k = ui_label(row, 12, key);
    lv_obj_set_width(k, 52);
    lv_obj_set_style_text_color(k, UI_C_SLEEP, 0);
    return ui_label(row, 14, "-");
}

void ui_net_create(lv_obj_t *tab)
{
    lv_obj_set_scrollable(tab, false);

    lv_obj_t *left = ui_column(tab);
    lv_obj_align(left, LV_ALIGN_TOP_LEFT, 0, 0);
    lv_obj_set_flex_align(left, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    val_ip   = kv(left, "IP");
    lv_obj_set_style_text_font(val_ip, gui_font(20), 0);
    val_mask = kv(left, "maska");
    val_gw   = kv(left, "brama");
    val_mac  = kv(left, "MAC");
    val_link = kv(left, "łącze");
    val_name = kv(left, "nazwa");
    lv_label_set_text(val_name, NET_HOSTNAME);

    chart = lv_chart_create(tab);
    lv_obj_set_size(chart, 220, 110);
    lv_obj_align(chart, LV_ALIGN_TOP_RIGHT, 0, 0);
    lv_chart_set_type(chart, LV_CHART_TYPE_LINE);
    lv_chart_set_point_count(chart, HISTORY);
    lv_chart_set_update_mode(chart, LV_CHART_UPDATE_MODE_SHIFT);
    lv_chart_set_div_line_count(chart, 4, 5);
    lv_obj_set_style_size(chart, 0, 0, LV_PART_INDICATOR);
    s_rx = lv_chart_add_series(chart, UI_C_RUN, LV_CHART_AXIS_PRIMARY_Y);
    s_tx = lv_chart_add_series(chart, UI_C_READY, LV_CHART_AXIS_PRIMARY_Y);
    lv_chart_set_all_values(chart, s_rx, LV_CHART_POINT_NONE);
    lv_chart_set_all_values(chart, s_tx, LV_CHART_POINT_NONE);

    cnt = ui_label(tab, 12, "");
    lv_label_set_recolor(cnt, true);
    lv_obj_align(cnt, LV_ALIGN_BOTTOM_RIGHT, 0, 0);
    lv_obj_set_width(cnt, 220);
    have_prev = false;
}

void ui_net_update(const app_snapshot_t *s)
{
    const net_info_t *n = &s->net;
    if (!n->hw)
    {
        lv_label_set_text(val_ip, "brak sprzętu");
        return;
    }
    lv_label_set_text_fmt(val_ip, "%u.%u.%u.%u", n->ip[0], n->ip[1], n->ip[2], n->ip[3]);
    lv_label_set_text_fmt(val_mask, "%u.%u.%u.%u", n->mask[0], n->mask[1], n->mask[2], n->mask[3]);
    lv_label_set_text_fmt(val_gw, "%u.%u.%u.%u", n->gw[0], n->gw[1], n->gw[2], n->gw[3]);
    lv_label_set_text_fmt(val_mac, "%02x:%02x:%02x:%02x:%02x:%02x", n->mac[0], n->mac[1], n->mac[2],
                          n->mac[3], n->mac[4], n->mac[5]);
    if (n->link)
        lv_label_set_text_fmt(val_link, "%u Mbit/s, %s", n->mbps, n->full_duplex ? "full duplex" : "half duplex");
    else
        lv_label_set_text(val_link, "kabel odłączony");
    lv_obj_set_style_text_color(val_link, n->link ? UI_C_RUN : UI_C_EXIT, 0);

    uint32_t rx = have_prev ? n->rx_frames - prev_rx : 0u;
    uint32_t tx = have_prev ? n->tx_frames - prev_tx : 0u;
    prev_rx = n->rx_frames;
    prev_tx = n->tx_frames;
    have_prev = true;
    lv_chart_set_next_value(chart, s_rx, (int32_t)rx);
    lv_chart_set_next_value(chart, s_tx, (int32_t)tx);
    lv_chart_refresh(chart);

    lv_label_set_text_fmt(cnt,
                          "ramki/s: #%06lx rx %lu# #%06lx tx %lu#\n"
                          "www: %lu stron · ICMP %lu/%lu · TCP %lu/%lu\n"
                          "błędy %lu · zgubione %lu",
                          (unsigned long)(lv_color_to_u32(UI_C_RUN) & 0xFFFFFFu), (unsigned long)rx,
                          (unsigned long)(lv_color_to_u32(UI_C_READY) & 0xFFFFFFu), (unsigned long)tx,
                          (unsigned long)s->www_requests, (unsigned long)n->icmp_rx, (unsigned long)n->icmp_tx,
                          (unsigned long)n->tcp_rx, (unsigned long)n->tcp_tx, (unsigned long)n->rx_errors,
                          (unsigned long)(n->rx_missed + n->rx_no_pbuf));
}
