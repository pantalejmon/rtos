/*
 * ui_live.c — aplikacja Odczyty: wartości z auta, także te, których samo nie pokazuje (docs/09).
 *
 *   DME: 25 PID-ów OBD · pomarańczowe = hipoteza BMW (inne auto) · HSFZ 10.0.0.135
 *   DPF i spaliny
 *     Temp. spalin, bank 1, czujnik 1              250 °C
 *     DPF: różnica ciśnień (bank 1)       01 00 2A 00 00 00 00     ← układ bajtów nieznany
 *   Silnik
 *     Temp. oleju silnika                           95 °C
 *   Napęd
 *     Temp. oleju skrzyni (ZF 8HP)                  70 °C          ← pomarańczowe: hipoteza
 *
 * Zadanie bmw czyta listę tylko wtedy, gdy ten ekran jest widoczny (bmw_link_want_live):
 * nic nie pytamy auta „na zapas”. Lista pochodzi z live_discover() — tylko PID-y, które DME
 * samo zgłasza jako obsługiwane, i hipotezy BMW z bmwdid.c (zawsze ze źródłem w kodzie).
 */
#include <stdio.h>
#include <string.h>

#include "bmw_link.h"
#include "ui_internal.h"

#define C_HYP    lv_palette_main(LV_PALETTE_ORANGE)
#define STALE_MS 5000u                     /* starszy odczyt szarzeje */

static lv_obj_t   *lbl_info, *list;
static lv_obj_t   *val_lbl[LIVE_MAX];
static lv_timer_t *timer;
/* Kopia listy (~2 KB) w SRAM1 (DTCM pełny); NOLOAD — wypełnia ją bmw_link_live() przed użyciem */
static live_t      live __attribute__((section(".sram")));
static uint32_t    shown_seq = UINT32_MAX;
static unsigned    built_n = UINT32_MAX;

static void on_delete(lv_event_t *e)
{
    (void)e;
    list = NULL;
}

/* Liczba z `dec` miejscami po przecinku — bez printf("%f") (newlib-nano go nie ma). */
static void fmt_num(char *buf, size_t n, float v, int dec)
{
    int32_t scale = dec == 2 ? 100 : dec == 1 ? 10 : 1;
    int32_t x = (int32_t)(v * (float)scale + (v >= 0.0f ? 0.5f : -0.5f));
    int32_t a = x < 0 ? -x : x;
    if (dec == 0)
        snprintf(buf, n, "%s%ld", x < 0 ? "-" : "", (long)a);
    else
        snprintf(buf, n, "%s%ld,%0*ld", x < 0 ? "-" : "", (long)(a / scale), dec, (long)(a % scale));
}

static void value_text(const live_item_t *it, char *buf, size_t n)
{
    char num[24], hex[3 * LIVE_RAW_MAX + 1] = "";
    for (unsigned i = 0; i < it->raw_len && i < 8u; i++)
        snprintf(hex + 3 * i, sizeof hex - 3 * i, "%02X ", it->raw[i]);
    switch (it->state)
    {
    case LIVE_OK:
    {
        float a = it->value < 0.0f ? -it->value : it->value;
        int dec = a >= 1000.0f ? 0 : (it->pid == NULL && a < 100.0f) || a < 20.0f ? 2 : 1;
        fmt_num(num, sizeof num, it->value, dec);
        snprintf(buf, n, "%s %s", num, live_unit(it));
        break;
    }
    case LIVE_RAW:     snprintf(buf, n, "%s", hex); break;
    case LIVE_RANGE:   snprintf(buf, n, "poza zakresem: %s", hex); break;
    case LIVE_NRC:     snprintf(buf, n, "odmowa 7F 22 %02X", it->nrc); break;
    case LIVE_NOREPLY: snprintf(buf, n, "brak odpowiedzi"); break;
    default:           snprintf(buf, n, "…"); break;
    }
}

/* Lista się zmieniła (nowe auto, pierwsze odkrycie): budujemy wiersze od nowa. */
static void rebuild(void)
{
    lv_obj_clean(list);
    const char *group = "";
    for (unsigned i = 0; i < live.n; i++)
    {
        const live_item_t *it = &live.item[i];
        if (strcmp(group, live_group(it)) != 0)
        {
            group = live_group(it);
            lv_obj_t *h = ui_label(list, 14, group);
            lv_obj_set_style_text_color(h, UI_C_ACCENT, 0);
        }
        lv_obj_t *row = ui_row(list);
        lv_obj_set_width(row, LV_PCT(100));
        lv_obj_set_flex_align(row, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_t *name = ui_label(row, 14, live_name(it));
        lv_obj_set_width(name, 250);
        lv_label_set_long_mode(name, LV_LABEL_LONG_MODE_DOTS);
        val_lbl[i] = ui_label(row, 14, "…");
        lv_obj_set_width(val_lbl[i], 190);
        lv_obj_set_style_text_align(val_lbl[i], LV_TEXT_ALIGN_RIGHT, 0);
        if (it->bmw != NULL)
            lv_obj_set_style_text_color(name, C_HYP, 0);
    }
    built_n = live.n;
    lv_obj_scroll_to_y(list, 0, LV_ANIM_OFF);   /* nowa lista zawsze od początku (DPF na górze) */
}

static void update_values(void)
{
    uint32_t now = os_ticks();
    for (unsigned i = 0; i < live.n && i < built_n; i++)
    {
        const live_item_t *it = &live.item[i];
        char buf[64];
        value_text(it, buf, sizeof buf);
        lv_label_set_text(val_lbl[i], buf);
        bool dim = it->state != LIVE_OK || now - it->at > STALE_MS;
        lv_color_t c = it->bmw != NULL ? C_HYP : lv_obj_get_style_text_color(lbl_info, 0);
        lv_obj_set_style_text_color(val_lbl[i], dim ? UI_C_SLEEP : c, 0);
    }
}

static void timer_cb(lv_timer_t *t)
{
    (void)t;
    bool visible = list != NULL && lv_obj_get_screen(list) == lv_screen_active();
    bmw_link_want_live(visible);           /* poza ekranem: auto nie jest pytane */
    if (!visible)
        return;

    char src[32], status[48];
    bmw_link_info(src, sizeof src, status, sizeof status);
    if (!bmw_link_active() || !bmw_link_up())
    {
        lv_label_set_text_fmt(lbl_info, "Brak połączenia z autem — %s", status);
        return;
    }
    if (bmw_link_live(NULL) != shown_seq)
        shown_seq = bmw_link_live(&live);  /* kopia ~2 KB tylko, gdy przyszło coś nowego */
    if (!live.discovered)
    {
        lv_label_set_text_fmt(lbl_info, "Pytam DME o obsługiwane PID-y… · %s", src);
        return;
    }
    lv_label_set_text_fmt(lbl_info, "DME: %u PID-ów OBD · " "#ff9800 pomarańczowe# = hipoteza BMW · %s",
                          live.obd_count, src);
    if (live.n != built_n)
        rebuild();
    update_values();
}

void ui_live_create(lv_obj_t *content)
{
    lv_obj_set_scrollable(content, false);
    lv_obj_set_style_pad_all(content, 6, 0);

    lbl_info = ui_label(content, 12, "");
    lv_label_set_recolor(lbl_info, true);
    lv_obj_set_width(lbl_info, LV_PCT(100));
    lv_label_set_long_mode(lbl_info, LV_LABEL_LONG_MODE_DOTS);

    list = lv_obj_create(content);
    lv_obj_set_size(list, LV_PCT(100), UI_CONTENT_H - 12 - 20);
    lv_obj_set_pos(list, 0, 20);
    lv_obj_set_flex_flow(list, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(list, 6, 0);
    lv_obj_set_style_pad_row(list, 2, 0);
    lv_obj_set_scroll_dir(list, LV_DIR_VER);
    lv_obj_add_event_cb(list, on_delete, LV_EVENT_DELETE, NULL);

    shown_seq = UINT32_MAX;
    built_n = UINT32_MAX;
    if (timer == NULL)
        timer = lv_timer_create(timer_cb, 500, NULL);
}
