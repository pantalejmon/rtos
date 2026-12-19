/*
 * ui_dtc.c — aplikacja Błędy: pamięć błędów wszystkich sterowników BMW (docs/09). Tylko odczyt.
 *
 *   [⚠ Auto stoi — skanuj]   stan: połączono / skanuję… / gotowe
 *   ┌──────────────────────────────────────────────┐
 *   │ 0x12 DME silnik — 2 błędy                     │
 *   │    1A2B3C  aktywny                            │   czerwony: aktywny / kontrolka
 *   │    1A2B40  zapisany                           │   bursztynowy: oczekujący / zapisany
 *   │ 0x29 DSC hamulce — 1 błąd                     │
 *   │ 0x10 BDC bramka — bez błędów                  │   szary
 *   └──────────────────────────────────────────────┘
 *
 * Zasada projektu: skan tylko na postoju. Przycisk to potwierdzenie człowieka, a zadanie bmw
 * i tak najpierw czyta prędkość z DME (22 F40D) i rusza tylko przy 0 km/h (app/scan.c).
 * Opisów kodów nie mamy (to baza BMW) — kod szuka się po numerze i sterowniku.
 * Kasowania błędów nie ma i nie będzie (0x14 poza białą listą).
 */
#include <stdio.h>

#include "bmw_link.h"
#include "ui_internal.h"

#define C_CRIT  lv_palette_main(LV_PALETTE_RED)
#define C_WARN  lv_palette_main(LV_PALETTE_AMBER)

static lv_obj_t   *btn, *lbl_status, *list;
static lv_timer_t *timer;
static uint32_t    shown_seq = UINT32_MAX;
/* ~1,5 KB w SRAM1 (DTCM pełny); NOLOAD — ale czytamy dopiero po skopiowaniu wyniku */
static scan_t      scan __attribute__((section(".sram")));

static void scan_cb(lv_event_t *e)
{
    (void)e;
    bmw_link_request_scan();               /* wciśnięcie = „potwierdzam: auto stoi” */
}

static void on_delete(lv_event_t *e)
{
    (void)e;
    list = NULL;                           /* timer przeżywa ekran */
}

static lv_obj_t *line(const char *text, int32_t px, lv_color_t color, bool colored)
{
    lv_obj_t *l = ui_label(list, px, text);
    lv_obj_set_width(l, LV_PCT(100));
    lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_WRAP);
    if (colored)
        lv_obj_set_style_text_color(l, color, 0);
    return l;
}

static void ecu_lines(const scan_ecu_t *e)
{
    char buf[80];
    const char *name = dtc_ecu_name(e->addr);
    if (e->nrc)
    {
        snprintf(buf, sizeof buf, "0x%02X %s — odmowa (7F 19 %02X)", e->addr, name ? name : "?", e->nrc);
        line(buf, 14, UI_C_SLEEP, true);
        return;
    }
    if (e->n_dtc == 0)
    {
        snprintf(buf, sizeof buf, "0x%02X %s — bez błędów", e->addr, name ? name : "?");
        line(buf, 12, UI_C_SLEEP, true);
        return;
    }
    snprintf(buf, sizeof buf, "0x%02X %s — %u %s", e->addr, name ? name : "?", e->n_dtc, dtc_plural(e->n_dtc));
    line(buf, 14, UI_C_ACCENT, true);
    for (unsigned i = 0; i < scan.n_dtc; i++)
    {
        if (scan.dtc[i].ecu != e->addr)
            continue;
        const dtc_t *d = &scan.dtc[i].dtc;
        int sev = dtc_severity(d->status);
        snprintf(buf, sizeof buf, "      %06lX   %s   (status %02X)", (unsigned long)d->code,
                 dtc_status_label(d->status), d->status);
        line(buf, 14, sev == 2 ? C_CRIT : sev == 1 ? C_WARN : UI_C_SLEEP, true);
    }
}

static void rebuild(void)
{
    lv_obj_clean(list);
    char buf[96];
    if (scan.result != SCAN_OK)
    {
        if (scan.result == SCAN_MOVING)
            snprintf(buf, sizeof buf, LV_SYMBOL_WARNING " Auto jedzie (%d km/h) — skan zablokowany. "
                     "Zatrzymaj auto i spróbuj ponownie.", scan.speed_kmh);
        else
            snprintf(buf, sizeof buf, LV_SYMBOL_WARNING " %s", scan_result_name(scan.result));
        line(buf, 16, C_CRIT, true);
        return;
    }
    snprintf(buf, sizeof buf, "Sterowników: %u (%s), razem %u %s%s", scan.n_ecu,
             scan.functional ? "adres 0xDF" : "pytane po kolei", scan.n_dtc, dtc_plural(scan.n_dtc),
             scan.truncated ? " — lista ucięta" : "");
    line(buf, 12, lv_color_white(), false);
    /* Najpierw sterowniki z błędami, potem odmowy, na końcu te bez błędów. */
    for (int pass = 0; pass < 3; pass++)
        for (unsigned i = 0; i < scan.n_ecu; i++)
        {
            const scan_ecu_t *e = &scan.ecu[i];
            int kind = e->nrc ? 1 : e->n_dtc ? 0 : 2;
            if (kind == pass)
                ecu_lines(e);
        }
    line("Kody BMW (6 cyfr hex) — opis po numerze i sterowniku. Kasowania nie ma: tylko odczyt.",
         12, UI_C_SLEEP, true);
}

static void timer_cb(lv_timer_t *t)
{
    (void)t;
    if (list == NULL || lv_obj_get_screen(list) != lv_screen_active())
        return;

    bmw_scan_state_t st;
    bmw_link_scan_state(&st, NULL);
    bool up = bmw_link_up();
    lv_obj_set_state(btn, LV_STATE_DISABLED, !up || st.running);

    char src[32], status[48];
    bmw_link_info(src, sizeof src, status, sizeof status);
    if (!bmw_link_active() || !up)
        lv_label_set_text_fmt(lbl_status, "Brak połączenia z autem\n%s", status);
    else if (st.running)
        lv_label_set_text_fmt(lbl_status, "Skanuję…\n%s", st.progress);
    else if (st.have)
        lv_label_set_text_fmt(lbl_status, "%s\nskan %lu s temu", src,
                              (unsigned long)((os_ticks() - st.done_at) / 1000u));
    else
        lv_label_set_text_fmt(lbl_status, "%s\ngotowe do skanu", src);

    if (st.have && st.seq != shown_seq)
    {
        bmw_link_scan_state(&st, &scan);
        shown_seq = st.seq;
        rebuild();
    }
}

void ui_dtc_create(lv_obj_t *content)
{
    lv_obj_set_scrollable(content, false);
    lv_obj_set_style_pad_all(content, 6, 0);

    btn = lv_button_create(content);
    lv_obj_set_size(btn, 220, 38);
    lv_obj_set_pos(btn, 0, 0);
    lv_obj_add_event_cb(btn, scan_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *l = ui_label(btn, 14, LV_SYMBOL_WARNING " Auto stoi — skanuj");
    lv_obj_center(l);

    lbl_status = ui_label(content, 12, "");
    lv_obj_set_width(lbl_status, 232);
    lv_label_set_long_mode(lbl_status, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_pos(lbl_status, 232, 2);

    list = lv_obj_create(content);
    lv_obj_set_size(list, LV_PCT(100), UI_CONTENT_H - 12 - 46);
    lv_obj_set_pos(list, 0, 46);
    lv_obj_set_flex_flow(list, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(list, 6, 0);
    lv_obj_set_style_pad_row(list, 3, 0);
    lv_obj_set_scroll_dir(list, LV_DIR_VER);
    lv_obj_add_event_cb(list, on_delete, LV_EVENT_DELETE, NULL);

    line("Czyta pamięć błędów wszystkich sterowników (tylko odczyt). Skan rusza wyłącznie na postoju: "
         "przycisk to Twoje potwierdzenie, a płytka i tak sprawdza w DME, czy prędkość to 0 km/h.",
         14, UI_C_SLEEP, false);

    shown_seq = UINT32_MAX;                /* po przebudowie ekranu pokaż ostatni wynik od nowa */
    if (timer == NULL)
        timer = lv_timer_create(timer_cb, 300, NULL);
}
