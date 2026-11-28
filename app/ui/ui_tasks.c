/*
 * ui_tasks.c — zakładka Zadania: lista z CPU i stosem, szczegóły po dotknięciu (docs/08).
 *
 *   zadanie   prio  stan     CPU              stos
 *   tcpip       8   czeka    ▏         0.0%   ██░░░
 *   niski     1→5   działa   ██▏       4.9%   █░░░░   ← 1→5: odziedziczony priorytet
 *
 * Dotknięcie wiersza otwiera okno z liczbami i przyciskami −/+ priorytetu:
 * os_task_set_prio() zmienia go w biegu, a efekt widać na liście i wykresach.
 */
#include <stdio.h>

#include "ui_internal.h"

typedef struct {
    lv_obj_t *row, *name, *prio, *state, *cpu_bar, *cpu_val, *stack_bar;
} task_row_ui_t;

static task_row_ui_t rows[APP_MAX_TASKS];
static app_task_row_t data[APP_MAX_TASKS];  /* ostatnie wartości — dla okna szczegółów */
static unsigned       n_rows;

/* Okno szczegółów (na warstwie nad ekranem). */
static lv_obj_t    *dlg, *dlg_title, *dlg_text, *dlg_prio;
static const tcb_t *dlg_task;

/* ---- Okno szczegółów ------------------------------------------------------- */

static const app_task_row_t *dlg_row(void)
{
    for (unsigned i = 0; i < n_rows; i++)
        if (data[i].tcb == dlg_task)
            return &data[i];
    return NULL;
}

static void dlg_fill(void)
{
    const app_task_row_t *r = dlg_row();
    if (r == NULL)
        return;
    lv_label_set_text(dlg_title, r->name);
    char cpu[16];
    if (r->permille == UINT32_MAX)
        lv_snprintf(cpu, sizeof cpu, "-");
    else
        lv_snprintf(cpu, sizeof cpu, "%lu.%lu%%", (unsigned long)(r->permille / 10u),
                    (unsigned long)(r->permille % 10u));
    lv_label_set_text_fmt(dlg_text,
                          "Stan: %s\n"
                          "CPU w ostatniej sekundzie: %s\n"
                          "Stos: %lu z %lu B (%lu%%)\n"
                          "Uruchomień: %lu",
                          ui_state_text(r), cpu, (unsigned long)r->stack_used,
                          (unsigned long)r->stack_size,
                          (unsigned long)(r->stack_size ? r->stack_used * 100u / r->stack_size : 0u),
                          (unsigned long)r->runs);
    if (r->prio != r->base_prio)
        lv_label_set_text_fmt(dlg_prio, "%u → %u", r->base_prio, r->prio);
    else
        lv_label_set_text_fmt(dlg_prio, "%u", r->prio);
}

static void dlg_close(lv_event_t *e)
{
    (void)e;
    if (dlg != NULL)
        lv_obj_delete_async(dlg);           /* usuwamy z wnętrza zdarzenia — asynchronicznie */
    dlg = NULL;
    dlg_task = NULL;
}

static void dlg_prio_change(lv_event_t *e)
{
    int delta = (int)(intptr_t)lv_event_get_user_data(e);
    const app_task_row_t *r = dlg_row();
    if (r == NULL)
        return;
    int p = (int)r->base_prio + delta;
    /* Zakres 1..9: 0 ma idle, a powyżej 9 nic się już nie dzieje ciekawego. */
    if (p < 1 || p > 9)
        return;
    if (os_task_set_prio((tcb_t *)r->tcb, (uint8_t)p) == OS_OK)
    {
        /* Od razu w oknie (lista odświeży się z następną migawką). Bieżący
         * priorytet = nowy bazowy, chyba że zadanie dziedziczy wyższy. */
        app_task_row_t *w = &data[r - data];
        bool inherited = w->prio != w->base_prio;
        w->base_prio = (uint8_t)p;
        if (!inherited || p > w->prio)
            w->prio = (uint8_t)p;
        dlg_fill();
    }
}

static lv_obj_t *small_button(lv_obj_t *parent, const char *text, lv_event_cb_t cb, void *user)
{
    lv_obj_t *b = lv_button_create(parent);
    lv_obj_set_size(b, 56, 36);
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, user);
    lv_obj_t *l = ui_label(b, 20, text);
    lv_obj_center(l);
    return b;
}

static void dlg_open(const tcb_t *t)
{
    if (dlg != NULL)
        lv_obj_delete(dlg);
    dlg_task = t;

    /* Przyciemnione tło na cały ekran: łapie dotyk, żeby nie klikać „pod spodem”. */
    dlg = lv_obj_create(lv_layer_top());
    lv_obj_remove_style_all(dlg);
    lv_obj_set_size(dlg, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_bg_color(dlg, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(dlg, LV_OPA_50, 0);
    lv_obj_set_clickable(dlg, true);
    lv_obj_add_event_cb(dlg, dlg_close, LV_EVENT_CLICKED, NULL);

    lv_obj_t *panel = lv_obj_create(dlg);
    lv_obj_set_size(panel, 340, 210);
    lv_obj_center(panel);
    lv_obj_set_scrollable(panel, false);
    lv_obj_set_clickable(panel, true);      /* klik w panel nie zamyka okna */

    dlg_title = ui_label(panel, 20, "");
    lv_obj_align(dlg_title, LV_ALIGN_TOP_LEFT, 0, 0);
    lv_obj_t *x = small_button(panel, LV_SYMBOL_CLOSE, dlg_close, NULL);
    lv_obj_align(x, LV_ALIGN_TOP_RIGHT, 0, -4);

    dlg_text = ui_label(panel, 14, "");
    lv_obj_align(dlg_text, LV_ALIGN_TOP_LEFT, 0, 34);

    lv_obj_t *row = ui_row(panel);
    lv_obj_align(row, LV_ALIGN_BOTTOM_LEFT, 0, 0);
    ui_label(row, 14, "Priorytet:");
    small_button(row, LV_SYMBOL_MINUS, dlg_prio_change, (void *)(intptr_t)-1);
    dlg_prio = ui_label(row, 20, "");
    lv_obj_set_width(dlg_prio, 64);
    lv_obj_set_style_text_align(dlg_prio, LV_TEXT_ALIGN_CENTER, 0);
    small_button(row, LV_SYMBOL_PLUS, dlg_prio_change, (void *)(intptr_t)1);

    dlg_fill();
}

static void row_clicked(lv_event_t *e)
{
    unsigned i = (unsigned)(uintptr_t)lv_event_get_user_data(e);
    if (i < n_rows && data[i].tcb != NULL && data[i].tcb != os_idle_task())
        dlg_open(data[i].tcb);
}

/* ---- Lista ------------------------------------------------------------------- */

static lv_obj_t *cell(lv_obj_t *row, int32_t w, const char *text)
{
    lv_obj_t *l = ui_label(row, 14, text);
    lv_obj_set_width(l, w);
    lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_CLIP);
    return l;
}

void ui_tasks_create(lv_obj_t *tab)
{
    lv_obj_set_flex_flow(tab, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(tab, 2, 0);
    lv_obj_set_style_pad_top(tab, 4, 0);

    lv_obj_t *head = ui_row(tab);
    lv_obj_set_style_text_color(head, UI_C_ACCENT, 0);
    cell(head, 80, "zadanie");
    cell(head, 44, "prio");
    cell(head, 66, "stan");
    cell(head, 156, "CPU");
    cell(head, 70, "stos");

    /* Lista przewijana palcem: 13 wierszy nie mieści się na raz. */
    lv_obj_t *list = lv_obj_create(tab);
    lv_obj_remove_style_all(list);
    lv_obj_set_width(list, LV_PCT(100));
    lv_obj_set_flex_grow(list, 1);
    lv_obj_set_flex_flow(list, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(list, 2, 0);
    lv_obj_set_scrollable(list, true);
    lv_obj_set_scroll_dir(list, LV_DIR_VER);

    for (unsigned i = 0; i < APP_MAX_TASKS; i++)
    {
        task_row_ui_t *u = &rows[i];
        u->row = ui_row(list);
        lv_obj_set_height(u->row, 26);
        lv_obj_set_clickable(u->row, true);
        lv_obj_add_event_cb(u->row, row_clicked, LV_EVENT_CLICKED, (void *)(uintptr_t)i);
        /* Wiersz podświetla się przy dotknięciu — widać, że jest „klikalny”. */
        lv_obj_set_style_bg_opa(u->row, LV_OPA_20, LV_STATE_PRESSED);
        lv_obj_set_style_bg_color(u->row, UI_C_ACCENT, LV_STATE_PRESSED);
        lv_obj_set_style_radius(u->row, 4, 0);

        u->name  = cell(u->row, 80, "");
        u->prio  = cell(u->row, 44, "");
        u->state = cell(u->row, 66, "");
        lv_obj_set_style_bg_opa(u->state, LV_OPA_30, 0);
        lv_obj_set_style_radius(u->state, 6, 0);
        lv_obj_set_style_text_align(u->state, LV_TEXT_ALIGN_CENTER, 0);
        u->cpu_bar   = ui_bar(u->row, 100, 10, UI_C_ACCENT);
        u->cpu_val   = cell(u->row, 48, "");
        u->stack_bar = ui_bar(u->row, 64, 10, UI_C_SLEEP);
        lv_obj_set_hidden(u->row, true);
    }
    n_rows = 0;
    dlg = NULL;                             /* po przebudowie stare okno już nie istnieje */
}

void ui_tasks_update(const app_snapshot_t *s)
{
    n_rows = s->n_tasks;
    for (unsigned i = 0; i < APP_MAX_TASKS; i++)
    {
        task_row_ui_t *u = &rows[i];
        if (i >= s->n_tasks || s->task[i].tcb == NULL)
        {
            lv_obj_set_hidden(u->row, true);
            data[i].tcb = NULL;
            continue;
        }
        const app_task_row_t *r = &s->task[i];
        data[i] = *r;
        lv_obj_set_hidden(u->row, false);

        lv_label_set_text(u->name, r->name);
        lv_obj_set_style_text_color(u->name, ui_task_color(r->name), 0);
        if (r->prio != r->base_prio)
        {
            lv_label_set_text_fmt(u->prio, "%u→%u", r->base_prio, r->prio);
            lv_obj_set_style_text_color(u->prio, UI_C_READY, 0);
        }
        else
        {
            lv_label_set_text_fmt(u->prio, "%u", r->prio);
            lv_obj_remove_local_style_prop(u->prio, LV_STYLE_TEXT_COLOR, 0);   /* kolor z motywu */
        }
        lv_label_set_text(u->state, ui_state_text(r));
        lv_obj_set_style_bg_color(u->state, ui_state_color(r), 0);

        uint32_t pm = r->permille == UINT32_MAX ? 0u : r->permille;
        lv_bar_set_value(u->cpu_bar, (int32_t)((pm + 5u) / 10u), LV_ANIM_ON);
        lv_label_set_text_fmt(u->cpu_val, "%lu.%lu%%", (unsigned long)(pm / 10u), (unsigned long)(pm % 10u));
        uint32_t st = r->stack_size ? r->stack_used * 100u / r->stack_size : 0u;
        lv_bar_set_value(u->stack_bar, (int32_t)st, LV_ANIM_ON);
        lv_obj_set_style_bg_color(u->stack_bar, st >= 80u ? UI_C_EXIT : UI_C_SLEEP, LV_PART_INDICATOR);
    }
    if (dlg != NULL)
        dlg_fill();
}
