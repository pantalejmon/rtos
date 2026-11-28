/*
 * ui_scope.c — „oscyloskop” zadań: kto miał procesor w każdej chwili (docs/08).
 *
 * Nagrywa 320 ms każdej sekundy od 480. ms — tam, gdzie dzieje się scenariusz
 * inwersji priorytetów (app.h: 500 niski bierze mutex, 510 wysoki go chce,
 * 520 sredni zaczyna liczyć). Jądro zapisuje każde przełączenie kontekstu
 * (os_trace_start), a my rysujemy z tego paski — jak analizator stanów logicznych:
 *
 *   wysoki  ·  ▌            ·                    ▌        ← czeka 40 ms (z dziedziczeniem)
 *   sredni  ·    ███████████████████████████████    ·
 *   niski   ·██ ███       ·                            ← trzyma mutex
 *   idle    ███  ·        ·                         ████
 *           480  500      550 ms                   800
 *
 * W czasie nagrania zadanie gui śpi (nie rysuje), żeby samo nie zaśmiecało
 * pomiaru. Ekran zamiera na ~0,3 s — to celowe.
 */
#include <string.h>

#include "bsp.h"
#include "os.h"
#include "ui_internal.h"

#define WIN_START_MS   480u
#define WIN_LEN_MS     320u
#define TRACE_MAX      1024u
#define ROWS_MAX       9u
#define NAME_W         58                  /* px na nazwy zadań po lewej */

static os_trace_ev_t trace[TRACE_MAX] __attribute__((section(".sram")));
static uint32_t      trace_n;
static volatile bool armed;
static bool          auto_rec;

/* Wynik nagrania: wiersze (zadania) posortowane po priorytecie bazowym. */
static const tcb_t *row_task[ROWS_MAX];
static unsigned     n_rows;
static uint32_t     cyc_per_ms;
static uint32_t     wait_ms;               /* ile wysoki czekał na mutex w nagraniu */

static lv_obj_t *plot, *btn_rec, *sw_inh, *sw_auto, *status;

/* ---- Nagranie (z pętli zadania gui, poza LVGL) ----------------------------- */

static int row_of(const tcb_t *t)
{
    for (unsigned i = 0; i < n_rows; i++)
        if (row_task[i] == t)
            return (int)i;
    return -1;
}

static void analyze(void)
{
    n_rows = 0;
    for (uint32_t i = 0; i < trace_n; i++)
    {
        const tcb_t *t = trace[i].task;
        if (t == NULL || row_of(t) >= 0 || n_rows >= ROWS_MAX)
            continue;
        /* Wstaw posortowane malejąco po priorytecie bazowym (ważniejsze wyżej). */
        unsigned k = n_rows++;
        while (k > 0 && row_task[k - 1]->base_prio < t->base_prio)
        {
            row_task[k] = row_task[k - 1];
            k--;
        }
        row_task[k] = t;
    }
}

void ui_scope_poll(void)
{
    if (!armed)
        return;
    uint32_t now = os_ticks();
    uint32_t ms = now % 1000u;
    /* Czekamy na okno tuż przed 480 ms — nie śpimy dłużej niż 100 ms, żeby
     * ekran nie zamierał na pełną sekundę. */
    if (ms < WIN_START_MS - 100u || ms >= WIN_START_MS)
        return;

    uint32_t t = now - ms + WIN_START_MS;
    os_delay_until(&t, 0);                 /* śpij dokładnie do 480. ms */
    os_trace_start(trace, TRACE_MAX);
    t += WIN_LEN_MS;
    os_delay_until(&t, 0);                 /* … i do 800. — teraz pracują inni */
    trace_n = os_trace_stop();

    armed = auto_rec;                      /* tryb ciągły: następne nagranie za sekundę */
    cyc_per_ms = bsp_core_clock_hz() / 1000u;
    analyze();
    if (plot != NULL)
        lv_obj_invalidate(plot);           /* narysuj na nowo */
}

/* ---- Rysowanie ------------------------------------------------------------- */

static void draw_cb(lv_event_t *e)
{
    lv_obj_t *obj = lv_event_get_target_obj(e);
    lv_layer_t *layer = lv_event_get_layer(e);
    lv_area_t a;
    lv_obj_get_content_coords(obj, &a);
    int32_t x0 = a.x1 + NAME_W, w = lv_area_get_width(&a) - NAME_W - 16;   /* 16: miejsce na „800” */
    int32_t h_axis = 16;
    int32_t h = lv_area_get_height(&a) - h_axis;

    lv_draw_label_dsc_t ld;
    lv_draw_label_dsc_init(&ld);
    ld.font = gui_font(12);
    ld.color = lv_obj_get_style_text_color(obj, 0);

    lv_draw_rect_dsc_t rd;
    lv_draw_rect_dsc_init(&rd);
    rd.radius = 0;

    /* Oś czasu i znaczniki zdarzeń scenariusza. */
    lv_draw_line_dsc_t line;
    lv_draw_line_dsc_init(&line);
    line.color = lv_palette_main(LV_PALETTE_GREY);
    line.width = 1;
    line.dash_width = 2;
    line.dash_gap = 3;
    for (uint32_t ms = 0; ms <= WIN_LEN_MS; ms += 40u)
    {
        int32_t x = x0 + (int32_t)(ms * (uint32_t)w / WIN_LEN_MS);
        line.p1.x = x; line.p1.y = a.y1;
        line.p2.x = x; line.p2.y = a.y1 + h;
        lv_draw_line(layer, &line);
        char txt[8];
        lv_snprintf(txt, sizeof txt, "%lu", (unsigned long)(WIN_START_MS + ms));
        /* LVGL 9 rysuje później (z kolejki zadań rysowania), gdy txt już nie
         * istnieje — text_local każe mu zrobić własną kopię napisu. */
        ld.text = txt;
        ld.text_local = 1;
        ld.align = LV_TEXT_ALIGN_CENTER;
        lv_area_t ta = { x - 20, a.y1 + h + 2, x + 20, a.y2 };
        lv_draw_label(layer, &ld, &ta);
    }
    ld.text_local = 0;                      /* dalej napisy stałe albo z TCB — żyją dłużej */

    if (n_rows == 0)
    {
        ld.text = trace_n == 0 ? "Dotknij „Nagraj”, żeby zobaczyć, kto ma procesor." :
                                 "Brak danych (QEMU nie ma licznika cykli).";
        ld.align = LV_TEXT_ALIGN_CENTER;
        lv_area_t ta = { a.x1, a.y1 + h / 2 - 8, a.x2, a.y1 + h / 2 + 10 };
        lv_draw_label(layer, &ld, &ta);
        return;
    }

    int32_t rh = h / (int32_t)n_rows;
    ld.align = LV_TEXT_ALIGN_LEFT;
    for (unsigned r = 0; r < n_rows; r++)
    {
        ld.text = row_task[r]->name;
        ld.color = ui_task_color(row_task[r]->name);
        lv_area_t ta = { a.x1, a.y1 + (int32_t)r * rh + (rh - 14) / 2, x0 - 4, a.y1 + (int32_t)(r + 1) * rh };
        lv_draw_label(layer, &ld, &ta);
    }

    /* Odcinek i: od trace[i].cycles do trace[i+1].cycles procesor ma trace[i].task. */
    uint32_t c0 = trace[0].cycles;
    uint64_t win = (uint64_t)WIN_LEN_MS * cyc_per_ms;
    for (uint32_t i = 0; i + 1u < trace_n; i++)
    {
        int r = row_of(trace[i].task);
        if (r < 0)
            continue;
        uint64_t s = trace[i].cycles - c0, f = trace[i + 1u].cycles - c0;
        if (s >= win)
            break;
        if (f > win)
            f = win;
        lv_area_t ra;
        ra.x1 = x0 + (int32_t)(s * (uint64_t)w / win);
        ra.x2 = x0 + (int32_t)(f * (uint64_t)w / win);
        if (ra.x2 < ra.x1)
            ra.x2 = ra.x1;                  /* odcinek krótszy niż piksel: i tak go pokaż */
        ra.y1 = a.y1 + r * rh + 2;
        ra.y2 = a.y1 + (r + 1) * rh - 2;
        rd.bg_color = ui_task_color(trace[i].task->name);
        lv_draw_rect(layer, &rd, &ra);
    }
}

/* ---- Kontrolki --------------------------------------------------------------- */

void ui_scope_record(void)
{
    armed = true;                           /* zapis bool: atomowy; resztę zrobi zadanie gui */
}

static void rec_cb(lv_event_t *e)
{
    (void)e;
    armed = true;
    lv_label_set_text(status, "nagrywam w następnej sekundzie...");
}

static void inh_cb(lv_event_t *e)
{
    os_mutex_set_inheritance(lv_obj_has_state(lv_event_get_target_obj(e), LV_STATE_CHECKED));
}

static void auto_cb(lv_event_t *e)
{
    auto_rec = lv_obj_has_state(lv_event_get_target_obj(e), LV_STATE_CHECKED);
    if (auto_rec)
        armed = true;
}

static lv_obj_t *labeled_switch(lv_obj_t *parent, const char *text, lv_event_cb_t cb)
{
    lv_obj_t *row = ui_row(parent);
    lv_obj_t *sw = lv_switch_create(row);
    lv_obj_set_size(sw, 44, 22);
    lv_obj_add_event_cb(sw, cb, LV_EVENT_VALUE_CHANGED, NULL);
    ui_label(row, 12, text);
    return sw;
}

void ui_scope_create(lv_obj_t *tab)
{
    /* Stałe rozmiary zamiast flex_grow: wiersz „szeroki jak zawartość”
     * z elementem „rozciągnij się” to zależność w kółko — układ się rozjeżdżał. */
    lv_obj_set_scrollable(tab, false);
    lv_obj_set_style_pad_all(tab, 4, 0);

    lv_obj_t *top = ui_row(tab);
    lv_obj_set_size(top, LV_PCT(100), 36);
    lv_obj_align(top, LV_ALIGN_TOP_LEFT, 0, 0);
    btn_rec = lv_button_create(top);
    lv_obj_set_size(btn_rec, 96, 32);
    lv_obj_add_event_cb(btn_rec, rec_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *l = ui_label(btn_rec, 14, LV_SYMBOL_PLAY " Nagraj");
    lv_obj_center(l);
    sw_auto = labeled_switch(top, "ciągle", auto_cb);
    sw_inh = labeled_switch(top, "dziedzi-\nczenie", inh_cb);
    status = ui_label(top, 12, "");
    lv_obj_set_width(status, 150);

    plot = lv_obj_create(tab);
    lv_obj_set_size(plot, LV_PCT(100), 152);
    lv_obj_align(plot, LV_ALIGN_BOTTOM_LEFT, 0, 0);
    lv_obj_set_style_pad_all(plot, 4, 0);
    lv_obj_set_scrollable(plot, false);
    lv_obj_add_event_cb(plot, draw_cb, LV_EVENT_DRAW_MAIN_END, NULL);

    if (auto_rec)
        lv_obj_add_state(sw_auto, LV_STATE_CHECKED);
}

void ui_scope_update(const app_snapshot_t *s)
{
    if (os_mutex_inheritance())
        lv_obj_add_state(sw_inh, LV_STATE_CHECKED);
    else
        lv_obj_remove_state(sw_inh, LV_STATE_CHECKED);

    wait_ms = s->high_wait_last;
    if (armed && !auto_rec)
        return;                             /* zostaw „nagrywam…” */
    lv_label_set_text_fmt(status, "wysoki czekał: %lu ms\nprzełączeń: %lu",
                          (unsigned long)wait_ms, (unsigned long)(trace_n ? trace_n - 1u : 0u));
}
