/*
 * ui_monitor.c — aplikacja Monitor systemu: wszystkie pomiary w jednym miejscu (docs/08).
 *
 *   ┌───┬──────────┬─────────┬─────────┬────────────┬──────┐
 *   │ ‹ │ Przegląd │ Zadania │ Wykresy │ Oscyloskop │ Sieć │  36 px: wstecz + zakładki
 *   ├───┴──────────┴─────────┴─────────┴────────────┴──────┤
 *   │                  treść zakładki (480 × 208)           │
 *   └───────────────────────────────────────────────────────┘
 *
 * Zakładki to dawne ekrany pulpitu (ui_overview.c, ui_tasks.c, ui_charts.c,
 * ui_scope.c, ui_net.c) — bez zmian, tylko w nowym domu. Zamiast paska
 * „‹ tytuł” jest jeden wiersz: przycisk wstecz i od razu zakładki, żeby treść
 * miała tyle samo miejsca, co przedtem (200 px → teraz 208).
 */
#include "ui_internal.h"

#define BACK_W 44                           /* miejsce na „‹” po lewej stronie paska zakładek */

static lv_obj_t *tabview;

static const struct {
    const char *name;
    void (*create)(lv_obj_t *);
    void (*update)(const app_snapshot_t *);
} tabs[] = {
    { "Przegląd",   ui_overview_create, ui_overview_update },
    { "Zadania",    ui_tasks_create,    ui_tasks_update },
    { "Wykresy",    ui_charts_create,   ui_charts_update },
    { "Oscyloskop", ui_scope_create,    ui_scope_update },
    { "Sieć",       ui_net_create,      ui_net_update },
};
#define N_TABS (sizeof tabs / sizeof tabs[0])

lv_obj_t *ui_monitor_create(unsigned active_tab)
{
    lv_obj_t *scr = ui_screen_base();

    tabview = lv_tabview_create(scr);
    lv_obj_set_size(tabview, LV_PCT(100), LV_PCT(100));
    lv_tabview_set_tab_bar_position(tabview, LV_DIR_TOP);
    lv_tabview_set_tab_bar_size(tabview, UI_HEADER_H);
    lv_obj_t *bar = lv_tabview_get_tab_bar(tabview);
    lv_obj_set_style_text_font(bar, gui_font(14), 0);
    lv_obj_set_style_pad_left(bar, BACK_W, 0);
    lv_obj_set_style_bg_color(bar, ui_dark ? lv_color_hex(0x182026) : lv_color_hex(0xeef2f4), 0);
    /* Przewijanie zakładek palcem wyłączone: kolidowałoby z suwakami i listą. */
    lv_obj_set_scrollable(lv_tabview_get_content(tabview), false);

    for (unsigned i = 0; i < N_TABS; i++)
    {
        lv_obj_t *tab = lv_tabview_add_tab(tabview, tabs[i].name);
        lv_obj_set_style_pad_all(tab, 8, 0);
        tabs[i].create(tab);
    }
    lv_tabview_set_active(tabview, active_tab < N_TABS ? active_tab : 0u, LV_ANIM_OFF);

    /* Wstecz na wierzchu paska zakładek (tworzony po tabview = rysowany nad nim). */
    lv_obj_t *back = ui_back_button(scr);
    lv_obj_align(back, LV_ALIGN_TOP_LEFT, 4, 3);
    return scr;
}

void ui_monitor_update(const app_snapshot_t *s)
{
    for (unsigned i = 0; i < N_TABS; i++)
        tabs[i].update(s);
}

void ui_monitor_show_tab(unsigned tab)
{
    if (tabview != NULL && tab < N_TABS)
        lv_tabview_set_active(tabview, tab, LV_ANIM_OFF);
}

unsigned ui_monitor_tab(void)
{
    return tabview != NULL ? lv_tabview_get_tab_active(tabview) : 0u;
}
