/*
 * ui_about.c — aplikacja O systemie: co to za system, na czym działa, ile zajmuje (docs/08).
 *
 *   JJ OS                         │  Teraz
 *   własny RTOS na Cortex-M7      │  czas działania   01:23:45
 *   STM32F746G-DISCO, 216 MHz     │  zadania          13
 *   LVGL 9.6.0 · lwIP 2.2.1       │  stosy            34% z 41 KB
 *   zbudowano: …                  │  sterta LVGL      12% z 2 MB
 *                                 │  GUI              46 kl./s, 5% CPU
 *                                 │  MAC / IP         …
 */
#include "ui_internal.h"

#include "bsp.h"

static lv_obj_t *val_uptime, *val_tasks, *val_stack, *val_heap, *val_gui, *val_mac, *val_ip;

static lv_obj_t *kv(lv_obj_t *parent, const char *key)
{
    lv_obj_t *row = ui_row(parent);
    lv_obj_t *k = ui_label(row, 12, key);
    lv_obj_set_width(k, 84);
    lv_obj_set_style_text_color(k, UI_C_SLEEP, 0);
    lv_obj_t *v = ui_label(row, 12, "-");
    lv_obj_set_width(v, 140);
    lv_label_set_long_mode(v, LV_LABEL_LONG_MODE_CLIP);
    return v;
}

void ui_about_create(lv_obj_t *content)
{
    lv_obj_t *left = ui_column(content);
    lv_obj_align(left, LV_ALIGN_TOP_LEFT, 4, 0);
    lv_obj_set_flex_align(left, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    lv_obj_t *t = ui_label(left, 36, OS_NAME);
    lv_obj_set_style_text_color(t, UI_C_ACCENT, 0);
    lv_obj_t *sub = ui_label(left, 12, "własny system czasu rzeczywistego");
    lv_obj_set_style_text_color(sub, UI_C_SLEEP, 0);
    lv_obj_t *info = ui_label(left, 12, "");
    lv_obj_set_style_pad_top(info, 8, 0);
    lv_label_set_text_fmt(info,
                          "%s\nCortex-M7, %lu MHz\nLVGL %d.%d.%d · lwIP 2.2.1\netap 7: interfejs graficzny\n"
                          "zbudowano: " __DATE__ ", " __TIME__,
                          bsp_board_name(), (unsigned long)(bsp_core_clock_hz() / 1000000u),
                          LVGL_VERSION_MAJOR, LVGL_VERSION_MINOR, LVGL_VERSION_PATCH);
    lv_obj_set_style_text_line_space(info, 3, 0);

    lv_obj_t *right = ui_column(content);
    lv_obj_align(right, LV_ALIGN_TOP_RIGHT, 0, 0);
    lv_obj_set_flex_align(right, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    lv_obj_set_style_pad_row(right, 6, 0);
    lv_obj_t *h = ui_label(right, 14, "Teraz");
    lv_obj_set_style_text_color(h, UI_C_ACCENT, 0);
    val_uptime = kv(right, "czas działania");
    val_tasks  = kv(right, "zadania");
    val_stack  = kv(right, "stosy");
    val_heap   = kv(right, "sterta LVGL");
    val_gui    = kv(right, "GUI");
    val_mac    = kv(right, "MAC");
    val_ip     = kv(right, "IP");
}

void ui_about_update(const app_snapshot_t *s)
{
    uint32_t t = s->time_s;
    lv_label_set_text_fmt(val_uptime, "%02lu:%02lu:%02lu", (unsigned long)(t / 3600u),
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
    lv_label_set_text_fmt(val_tasks, "%u · %lu przełączeń/s", n, (unsigned long)s->switches);
    lv_label_set_text_fmt(val_stack, "%lu%% z %lu KB", (unsigned long)(size ? used * 100u / size : 0u),
                          (unsigned long)(size / 1024u));

    lv_mem_monitor_t mon;
    lv_mem_monitor(&mon);
    lv_label_set_text_fmt(val_heap, "%u%% z %lu MB", mon.used_pct,
                          (unsigned long)((mon.total_size + 512u * 1024u) / (1024u * 1024u)));
    lv_label_set_text_fmt(val_gui, "%lu kl./s, %lu.%lu%% CPU", (unsigned long)ui_fps,
                          (unsigned long)(ui_render_permille / 10u), (unsigned long)(ui_render_permille % 10u));

    const net_info_t *ni = &s->net;
    lv_label_set_text_fmt(val_mac, "%02x:%02x:%02x:%02x:%02x:%02x", ni->mac[0], ni->mac[1], ni->mac[2],
                          ni->mac[3], ni->mac[4], ni->mac[5]);
    if (ni->ip[0] != 0u)
        lv_label_set_text_fmt(val_ip, "%u.%u.%u.%u", ni->ip[0], ni->ip[1], ni->ip[2], ni->ip[3]);
    else
        lv_label_set_text(val_ip, ni->link ? "czekam na DHCP" : "brak łącza");
}
