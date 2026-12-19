/*
 * ui_xdrive.c — aplikacja xDrive: moment przekazywany na przednią oś (projekt ~/projekty/xdrive).
 *
 * Wygląd według docs/00-zalozenia.md projektu xdrive, „Ekran xDrive”:
 *   - schemat napędu z góry, przód po lewej: silnik, skrzynia 8HP, LMV, wał i oś
 *     przednia, wał i oś tylna, cztery koła,
 *   - tył niebieski, zawsze aktywny; przód pomarańczowy — grubość i jasność rosną z momentem,
 *   - tarcze sprzęgła w LMV zbliżają się wraz z momentem (ilustracja, nie odczyt),
 *   - na dole moment w Nm dużą czcionką i wykres z ostatnich 30 s,
 *   - brak świeżych danych = „Brak danych” i wygaszony przepływ. Nigdy stara wartość.
 *
 * Dane: xdrive_src_get() — ekran nie wie, czy to symulator, czy auto.
 * Własny timer co 50 ms (jak gra): przepływ na wałach jest animowany.
 */
#include "ui_internal.h"
#include "xdrive_src.h"

#define SCHEME_W   472
#define SCHEME_H   118
#define CY         56                      /* oś samochodu na schemacie */
#define FRONT_X    48                      /* oś przednia */
#define REAR_X     424                     /* oś tylna */
#define FSHAFT_Y   84                      /* wał przedni pod silnikiem; dyferencjał nie może dotykać koła */
#define LMV_X1     226
#define LMV_X2     266
#define LMV_CX     ((LMV_X1 + LMV_X2) / 2)
#define MAX_NM     400.0f                  /* pełna grubość i jasność przodu */
#define HISTORY    300u                    /* 30 s po 100 ms */

#define C_REAR     lv_color_hex(0x2196f3)
#define C_FRONT    lv_color_hex(0xff9800)
#define C_PART     lv_color_hex(0x37474f)  /* silnik, skrzynia, obudowa LMV */
#define C_DIM      lv_color_hex(0x455a64)  /* wygaszony przepływ */
#define C_BG       lv_color_hex(0x0d1117)

static lv_obj_t           *scheme, *lbl_nm, *lbl_unit, *lbl_caption, *lbl_nodata, *chart;
static lv_chart_series_t  *ser;
static lv_timer_t         *timer;
static uint32_t            last_seq;
static float               front_k;        /* 0..1: udział momentu w MAX_NM */
static bool                fresh;
static float               flow_front;     /* przesunięcie kropek na wale przednim (px) */
static uint32_t            t_prev;

/* ---- Rysowanie -------------------------------------------------------------------- */

static int32_t ox, oy;                     /* lewy górny róg schematu na ekranie */

static void rect(lv_layer_t *layer, int32_t x1, int32_t y1, int32_t x2, int32_t y2,
                 lv_color_t c, lv_opa_t opa, int32_t radius)
{
    lv_draw_rect_dsc_t d;
    lv_draw_rect_dsc_init(&d);
    d.bg_color = c;
    d.bg_opa = opa;
    d.radius = radius;
    lv_area_t a = { ox + x1, oy + y1, ox + x2, oy + y2 };
    lv_draw_rect(layer, &d, &a);
}

static void line(lv_layer_t *layer, int32_t x1, int32_t y1, int32_t x2, int32_t y2,
                 int32_t w, lv_color_t c, lv_opa_t opa)
{
    lv_draw_line_dsc_t d;
    lv_draw_line_dsc_init(&d);
    d.color = c;
    d.opa = opa;
    d.width = w;
    d.round_start = d.round_end = 1;
    d.p1.x = ox + x1; d.p1.y = oy + y1;
    d.p2.x = ox + x2; d.p2.y = oy + y2;
    lv_draw_line(layer, &d);
}

static void dot(lv_layer_t *layer, int32_t x, int32_t y, int32_t r, lv_color_t c, lv_opa_t opa)
{
    rect(layer, x - r, y - r, x + r, y + r, c, opa, LV_RADIUS_CIRCLE);
}

/* Oś z dwoma kołami: pionowa linia na schemacie (oś biegnie w poprzek auta). */
static void axle(lv_layer_t *layer, int32_t x, int32_t w, lv_color_t c, lv_opa_t opa)
{
    line(layer, x, 10, x, 106, w, c, opa);
    rect(layer, x - 17, 2, x + 17, 18, c, opa, 4);
    rect(layer, x - 17, 98, x + 17, 114, c, opa, 4);
}

/* Kropki płynące wzdłuż poziomego odcinka od x_from do x_to (w tę stronę). */
static void flow(lv_layer_t *layer, int32_t x_from, int32_t x_to, int32_t y, int32_t offset, lv_color_t c)
{
    const int32_t step = 22;
    int32_t dir = x_to > x_from ? 1 : -1;
    int32_t len = (x_to - x_from) * dir;
    for (int32_t s = offset % step; s < len; s += step)
        dot(layer, x_from + dir * s, y, 2, c, LV_OPA_COVER);
}

static void draw_cb(lv_event_t *e)
{
    lv_layer_t *layer = lv_event_get_layer(e);
    lv_area_t a;
    lv_obj_get_coords(scheme, &a);
    ox = a.x1;
    oy = a.y1;

    float k = fresh ? front_k : 0.0f;
    lv_color_t rear = fresh ? C_REAR : C_DIM;
    lv_color_t front = (fresh && k > 0.01f) ? C_FRONT : C_DIM;
    lv_opa_t front_opa = (lv_opa_t)(LV_OPA_40 + (int32_t)(k * (LV_OPA_COVER - LV_OPA_40)));
    int32_t front_w = 2 + (int32_t)(k * 8.0f);

    /* Tył: wał, mechanizm różnicowy, oś i koła — zawsze aktywny. */
    line(layer, LMV_X2, CY, REAR_X, CY, 5, rear, LV_OPA_COVER);
    axle(layer, REAR_X, 5, rear, LV_OPA_80);
    dot(layer, REAR_X, CY, 10, rear, LV_OPA_COVER);

    /* Przód: z LMV w dół, pod silnikiem do osi przedniej. */
    line(layer, LMV_CX, 76, LMV_CX, FSHAFT_Y, front_w, front, front_opa);
    line(layer, LMV_CX, FSHAFT_Y, FRONT_X, FSHAFT_Y, front_w, front, front_opa);
    axle(layer, FRONT_X, 2 + front_w / 2, front, front_opa);
    dot(layer, FRONT_X, FSHAFT_Y, 7, front, front_opa);   /* 77..91, koło od 98 */

    /* Silnik i skrzynia: napęd wchodzi do LMV. */
    rect(layer, 72, 34, 150, 74, C_PART, LV_OPA_COVER, 6);
    rect(layer, 154, 40, 222, 72, C_PART, LV_OPA_COVER, 4);
    line(layer, 150, CY, 154, CY, 4, C_DIM, LV_OPA_COVER);
    line(layer, 222, CY, LMV_X1, CY, 4, C_DIM, LV_OPA_COVER);

    /* LMV: obudowa i tarcze sprzęgła — im większy moment, tym ciaśniej. */
    rect(layer, LMV_X1, 36, LMV_X2, 76, C_PART, LV_OPA_COVER, 4);
    float gap = 6.0f - 4.0f * k;
    for (int i = 0; i < 6; i++)
    {
        int32_t x = LMV_CX + (int32_t)(((float)i - 2.5f) * gap);
        line(layer, x, 42, x, 70, 2, (i & 1) ? front : rear, (i & 1) ? front_opa : LV_OPA_COVER);
    }

    /* Przepływ: tył stałym tempem, przód tym szybciej, im większy moment. */
    if (fresh)
    {
        int32_t t = (int32_t)(lv_tick_get() / 30u);
        flow(layer, LMV_X2 + 6, REAR_X - 12, CY, t, lv_color_white());
        if (k > 0.01f)
            flow(layer, LMV_CX - 6, FRONT_X + 10, FSHAFT_Y, (int32_t)flow_front, lv_color_white());
    }
}

static void on_delete(lv_event_t *e)
{
    (void)e;
    scheme = NULL;                          /* timer przeżywa ekran — nie dotykaj usuniętych obiektów */
}

/* ---- Dane --------------------------------------------------------------------------- */

static void timer_cb(lv_timer_t *t)
{
    (void)t;
    if (scheme == NULL || lv_obj_get_screen(scheme) != lv_screen_active())
        return;                             /* aplikacja w tle */

    xdrive_sample_t s;
    xdrive_src_get(&s);
    fresh = s.valid && s.age_ms < XDRIVE_STALE_MS;

    uint32_t now = lv_tick_get();
    uint32_t dt = now - t_prev;
    t_prev = now;

    if (s.seq != last_seq)                  /* nowy odczyt albo kolejne 100 ms bez odczytu */
    {
        last_seq = s.seq;
        if (fresh)
        {
            float k = s.front_nm / MAX_NM;
            front_k = k < 0.0f ? 0.0f : (k > 1.0f ? 1.0f : k);
            int32_t nm = (int32_t)(s.front_nm + (s.front_nm >= 0.0f ? 0.5f : -0.5f));
            lv_chart_set_next_value(chart, ser, nm);
            lv_label_set_text_fmt(lbl_nm, "%d", (int)nm);
        }
    }
    /* Wykres płynie także bez danych: dziura zamiast powtarzania starej wartości. */
    static uint32_t gap_t;
    if (!fresh && now - gap_t >= XDRIVE_PERIOD_MS)
    {
        gap_t = now;
        lv_chart_set_next_value(chart, ser, LV_CHART_POINT_NONE);
    }

    if (fresh)
    {
        flow_front += front_k * (float)dt * 0.12f;
        if (flow_front > 22000.0f)
            flow_front = 0.0f;
        lv_obj_set_hidden(lbl_nodata, true);
        lv_obj_set_style_text_color(lbl_nm, lv_color_white(), 0);
        lv_label_set_text_fmt(lbl_caption, "na przednią oś · %s · %s",
                              s.state == XDRIVE_STATE_RWD ? "sam tył" :
                              s.state == XDRIVE_STATE_AWD ? "4x4" : "stan ?", s.source);
    }
    else
    {
        lv_obj_set_hidden(lbl_nodata, false);
        lv_label_set_text(lbl_nm, "—");
        lv_obj_set_style_text_color(lbl_nm, C_DIM, 0);
        if (s.status[0] != '\0')
            lv_label_set_text_fmt(lbl_caption, "%s · %s", s.status, s.source);
        else if (s.valid)
            lv_label_set_text_fmt(lbl_caption, "brak odczytu od %u.%u s", (unsigned)(s.age_ms / 1000u),
                                  (unsigned)(s.age_ms % 1000u / 100u));
        else
            lv_label_set_text_fmt(lbl_caption, "brak odczytu · %s", s.source);
    }
    lv_obj_invalidate(scheme);
}

/* ---- Budowa ekranu -------------------------------------------------------------------- */

static lv_obj_t *part_label(const char *text, int32_t x, int32_t y)
{
    lv_obj_t *l = ui_label(scheme, 12, text);
    lv_obj_set_style_text_color(l, lv_color_hex(0xb0bec5), 0);
    lv_obj_set_pos(l, x, y);
    return l;
}

void ui_xdrive_create(lv_obj_t *content)
{
    lv_obj_set_scrollable(content, false);
    lv_obj_set_style_pad_all(content, 4, 0);
    lv_obj_set_style_bg_color(content, C_BG, 0);     /* ciemne tło niezależnie od motywu */
    lv_obj_set_style_bg_opa(content, LV_OPA_COVER, 0);

    scheme = lv_obj_create(content);
    lv_obj_remove_style_all(scheme);
    lv_obj_set_size(scheme, SCHEME_W, SCHEME_H);
    lv_obj_set_pos(scheme, 0, 0);
    lv_obj_set_scrollable(scheme, false);
    lv_obj_add_event_cb(scheme, draw_cb, LV_EVENT_DRAW_MAIN_END, NULL);
    lv_obj_add_event_cb(scheme, on_delete, LV_EVENT_DELETE, NULL);

    part_label("silnik", 92, 48);
    part_label("8HP", 176, 48);
    part_label("LMV", 232, 20);
    part_label("przód", 70, 100);
    part_label("tył", 380, 36);

    lbl_nodata = ui_label(scheme, 20, LV_SYMBOL_WARNING " Brak danych");
    lv_obj_set_style_text_color(lbl_nodata, lv_palette_main(LV_PALETTE_RED), 0);
    lv_obj_set_style_bg_color(lbl_nodata, C_BG, 0);
    lv_obj_set_style_bg_opa(lbl_nodata, LV_OPA_80, 0);
    lv_obj_set_style_pad_hor(lbl_nodata, 8, 0);
    lv_obj_set_pos(lbl_nodata, 56, 2);                 /* nad silnikiem, nie zasłania „LMV” */
    lv_obj_set_hidden(lbl_nodata, true);

    /* Dół: liczba, jednostka, podpis — i wykres 30 s po prawej. */
    /* Liczba i „Nm” w jednym wierszu: jednostka zawsze tuż za liczbą, wyrównana do dołu. */
    lv_obj_t *row = ui_row(content);
    lv_obj_set_pos(row, 4, SCHEME_H + 2);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_END);
    lv_obj_set_style_pad_column(row, 6, 0);
    lbl_nm = ui_label(row, 44, "—");
    lv_obj_set_style_text_color(lbl_nm, lv_color_white(), 0);
    lbl_unit = ui_label(row, 16, "Nm");
    lv_obj_set_style_text_color(lbl_unit, C_FRONT, 0);
    lv_obj_set_style_pad_bottom(lbl_unit, 8, 0);
    lbl_caption = ui_label(content, 12, "");
    lv_obj_set_style_text_color(lbl_caption, lv_color_hex(0x90a4ae), 0);
    lv_obj_set_width(lbl_caption, 160);
    lv_label_set_long_mode(lbl_caption, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_pos(lbl_caption, 4, SCHEME_H + 50);

    chart = lv_chart_create(content);
    lv_obj_set_size(chart, 300, 78);
    lv_obj_align(chart, LV_ALIGN_BOTTOM_RIGHT, 0, 0);
    lv_chart_set_type(chart, LV_CHART_TYPE_LINE);
    lv_chart_set_point_count(chart, HISTORY);
    lv_chart_set_axis_range(chart, LV_CHART_AXIS_PRIMARY_Y, -50, (int32_t)MAX_NM);
    lv_chart_set_div_line_count(chart, 4, 0);
    lv_chart_set_update_mode(chart, LV_CHART_UPDATE_MODE_SHIFT);
    lv_obj_set_style_bg_color(chart, lv_color_hex(0x161b22), 0);
    lv_obj_set_style_bg_opa(chart, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(chart, 0, 0);
    lv_obj_set_style_radius(chart, 6, 0);
    lv_obj_set_style_pad_all(chart, 4, 0);
    lv_obj_set_style_line_color(chart, lv_color_hex(0x263238), LV_PART_MAIN);
    lv_obj_set_style_line_width(chart, 2, LV_PART_ITEMS);
    lv_obj_set_style_size(chart, 0, 0, LV_PART_INDICATOR);   /* bez kropek na punktach */
    ser = lv_chart_add_series(chart, C_FRONT, LV_CHART_AXIS_PRIMARY_Y);
    lv_chart_set_all_values(chart, ser, LV_CHART_POINT_NONE);

    /* Podpisy w rogach wykresu: skala i oś czasu. */
    static const struct { const char *text; lv_align_t align; } marks[] = {
        { "400 Nm", LV_ALIGN_TOP_LEFT }, { "−30 s", LV_ALIGN_BOTTOM_LEFT }, { "teraz", LV_ALIGN_BOTTOM_RIGHT },
    };
    for (unsigned i = 0; i < sizeof marks / sizeof marks[0]; i++)
    {
        lv_obj_t *m = ui_label(chart, 12, marks[i].text);
        lv_obj_set_style_text_color(m, lv_color_hex(0x607d8b), 0);
        lv_obj_align(m, marks[i].align, 0, 0);
    }

    last_seq = 0;
    t_prev = lv_tick_get();
    if (timer == NULL)
        timer = lv_timer_create(timer_cb, 50, NULL);   /* raz — przeżywa przebudowę ekranu */
}
