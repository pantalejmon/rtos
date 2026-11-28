/*
 * ui_settings.c — zakładka Ustawienia: zmiany w działającym systemie (docs/08).
 *
 * Każde ustawienie działa od razu, bez restartu:
 *   dziedziczenie priorytetu  → os_mutex_set_inheritance()   (jądro)
 *   obciążenie zadania sredni → app_mid_busy_ms              (demo inwersji)
 *   miganie diody             → app_led_toggle_ms            (zadanie led)
 *   motyw, wygaszanie ekranu  → samo GUI
 * Efekty widać na wykresach, w „oscyloskopie” i na liście zadań.
 */
#include "ui_internal.h"

static lv_obj_t *sw_inh, *lb_mid, *lb_led, *lb_off, *perf, *sl_mid, *sl_led;

/* Wiersz: opis po lewej (dwie linie: nazwa + podpowiedź), kontrolka po prawej. */
static lv_obj_t *setting_row(lv_obj_t *parent, const char *name, const char *hint)
{
    lv_obj_t *row = lv_obj_create(parent);
    lv_obj_set_size(row, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_style_pad_all(row, 6, 0);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_scrollable(row, false);
    lv_obj_t *col = ui_column(row);
    lv_obj_set_style_pad_row(col, 0, 0);
    lv_obj_set_flex_align(col, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    lv_obj_set_width(col, 220);
    ui_label(col, 14, name);
    lv_obj_t *h = ui_label(col, 12, hint);
    lv_obj_set_width(h, 220);
    lv_label_set_long_mode(h, LV_LABEL_LONG_MODE_WRAP);   /* długa podpowiedź: w dwóch liniach */
    lv_obj_set_style_text_color(h, UI_C_SLEEP, 0);
    return row;
}

static lv_obj_t *slider(lv_obj_t *row, int32_t min, int32_t max, int32_t val, lv_event_cb_t cb, lv_obj_t **lbl)
{
    lv_obj_t *box = ui_row(row);
    lv_obj_t *s = lv_slider_create(box);
    lv_obj_set_width(s, 120);
    lv_slider_set_range(s, min, max);
    lv_slider_set_value(s, val, LV_ANIM_OFF);
    lv_obj_add_event_cb(s, cb, LV_EVENT_VALUE_CHANGED, NULL);
    *lbl = ui_label(box, 14, "");
    lv_obj_set_width(*lbl, 64);
    return s;
}

static void show_values(void)
{
    lv_label_set_text_fmt(lb_mid, "%lu ms/s", (unsigned long)app_mid_busy_ms);
    lv_label_set_text_fmt(lb_led, "%lu ms", (unsigned long)app_led_toggle_ms);
    if (ui_screen_off_s == 0u)
        lv_label_set_text(lb_off, "nigdy");
    else
        lv_label_set_text_fmt(lb_off, "%lu s", (unsigned long)ui_screen_off_s);
}

static void inh_cb(lv_event_t *e)
{
    os_mutex_set_inheritance(lv_obj_has_state(lv_event_get_target_obj(e), LV_STATE_CHECKED));
}

static void mid_cb(lv_event_t *e)
{
    /* Co 50 ms; 0 = sredni nic nie liczy (inwersja wtedy nie występuje). */
    int32_t v = lv_slider_get_value(lv_event_get_target_obj(e));
    app_mid_busy_ms = (uint32_t)(v / 50 * 50);
    show_values();
}

static void led_cb(lv_event_t *e)
{
    app_led_toggle_ms = (uint32_t)lv_slider_get_value(lv_event_get_target_obj(e));
    show_values();
}

static void off_cb(lv_event_t *e)
{
    int32_t v = lv_slider_get_value(lv_event_get_target_obj(e));
    ui_screen_off_s = (uint32_t)(v / 10 * 10);
    show_values();
}

static void theme_cb(lv_event_t *e)
{
    ui_dark = lv_obj_has_state(lv_event_get_target_obj(e), LV_STATE_CHECKED);
    ui_rebuild();
}

void ui_settings_create(lv_obj_t *tab)
{
    lv_obj_set_flex_flow(tab, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(tab, 6, 0);
    lv_obj_set_scroll_dir(tab, LV_DIR_VER);

    lv_obj_t *r = setting_row(tab, "Dziedziczenie priorytetu", "wyłącz i zobacz inwersję w Oscyloskopie");
    sw_inh = lv_switch_create(r);
    lv_obj_add_event_cb(sw_inh, inh_cb, LV_EVENT_VALUE_CHANGED, NULL);

    r = setting_row(tab, "Obciążenie: sredni", "ms liczenia na sekundę (prio 3); > 0 = inwersja w Oscyloskopie");
    sl_mid = slider(r, 0, 800, (int32_t)app_mid_busy_ms, mid_cb, &lb_mid);

    r = setting_row(tab, "Dioda LD1", "co ile zmienia stan");
    sl_led = slider(r, 50, 1000, (int32_t)app_led_toggle_ms, led_cb, &lb_led);

    r = setting_row(tab, "Wygaszanie ekranu", "po tylu sekundach bez dotyku");
    slider(r, 0, 300, (int32_t)ui_screen_off_s, off_cb, &lb_off);

    r = setting_row(tab, "Ciemny motyw", "przebudowuje cały interfejs");
    lv_obj_t *sw = lv_switch_create(r);
    if (ui_dark)
        lv_obj_add_state(sw, LV_STATE_CHECKED);
    lv_obj_add_event_cb(sw, theme_cb, LV_EVENT_VALUE_CHANGED, NULL);

    /* O systemie. */
    lv_obj_t *about = lv_obj_create(tab);
    lv_obj_set_size(about, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_style_pad_all(about, 8, 0);
    lv_obj_t *t = ui_label(about, 20, OS_NAME);
    lv_obj_set_style_text_color(t, UI_C_ACCENT, 0);
    lv_obj_t *info = ui_label(about, 12, "");
    lv_obj_align(info, LV_ALIGN_TOP_LEFT, 0, 28);
    lv_label_set_text_fmt(info,
                          "Własny RTOS na Cortex-M7 · etap 7: interfejs graficzny\n"
                          "%s, %lu MHz · LVGL %d.%d.%d · lwIP 2.2.1\n"
                          "zbudowano: " __DATE__ " " __TIME__,
                          bsp_board_name(), (unsigned long)(bsp_core_clock_hz() / 1000000u),
                          LVGL_VERSION_MAJOR, LVGL_VERSION_MINOR, LVGL_VERSION_PATCH);
    perf = ui_label(about, 12, "");
    lv_obj_align(perf, LV_ALIGN_TOP_LEFT, 0, 76);

    show_values();
}

void ui_settings_update(const app_snapshot_t *s)
{
    (void)s;
    /* Dziedziczenie można zmienić też w Oscyloskopie — pokaż aktualny stan. */
    if (os_mutex_inheritance())
        lv_obj_add_state(sw_inh, LV_STATE_CHECKED);
    else
        lv_obj_remove_state(sw_inh, LV_STATE_CHECKED);

    /* Wartości mogły się zmienić z konsoli (komenda `sredni`) — pokaż aktualne,
     * chyba że ktoś właśnie trzyma suwak palcem. */
    if (!lv_obj_has_state(sl_mid, LV_STATE_PRESSED))
        lv_slider_set_value(sl_mid, (int32_t)app_mid_busy_ms, LV_ANIM_OFF);
    if (!lv_obj_has_state(sl_led, LV_STATE_PRESSED))
        lv_slider_set_value(sl_led, (int32_t)app_led_toggle_ms, LV_ANIM_OFF);
    show_values();

    gui_stats_t st;
    gui_stats(&st);
    lv_label_set_text_fmt(perf, "GUI: %lu klatek/s, rysowanie %lu.%lu%% procesora, %lu kopii DMA2D",
                          (unsigned long)ui_fps, (unsigned long)(ui_render_permille / 10u),
                          (unsigned long)(ui_render_permille % 10u), (unsigned long)st.flushes);
}
