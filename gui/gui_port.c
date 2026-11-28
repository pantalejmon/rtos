/*
 * gui_port.c — LVGL na JJ OS: czas, ekran, dotyk, czcionki (docs/08, rozdz. 2).
 *
 * Rysowanie w trybie „partial”: LVGL nie potrzebuje pełnego bufora ekranu.
 * Rysuje zmieniony fragment (np. jedną etykietę) do małego bufora, a my
 * kopiujemy go na właściwe miejsce w buforze ramki:
 *
 *   LVGL rysuje procesorem          flush_cb                     LTDC
 *   do draw_buf (SRAM1, cache) ──► clean D-cache ──► DMA2D ──► bufor ramki (SDRAM) ──► panel
 *
 * Dwa bufory i kopiowanie asynchroniczne: flush_cb tylko zleca DMA2D i wraca,
 * więc LVGL rysuje następny fragment do drugiego bufora, a DMA2D w tym samym
 * czasie kopiuje pierwszy. Procesor i akcelerator pracują równolegle.
 *
 *   procesor:  [rysuj A][rysuj B]      [rysuj A]...
 *   DMA2D:              [kopiuj A]     [kopiuj B]
 *
 * Gdy LVGL chce bufor, który DMA2D jeszcze kopiuje, woła flush_wait_cb —
 * a my śpimy na semaforze zamiast kręcić się w pętli.
 */
#include "gui.h"

#include <stdio.h>

#include "display.h"
#include "os.h"

#define DRAW_BUF_LINES  40u             /* wysokość bufora rysowania: 1/7 ekranu, 2 × 37,5 KB */
#define DRAW_BUF_PIXELS (480u * DRAW_BUF_LINES)

/* Bufory rysowania w SRAM1: szybkie (za D-cache), a DMA2D je widzi. */
static uint16_t draw_buf1[DRAW_BUF_PIXELS] __attribute__((section(".sram"), aligned(32)));
static uint16_t draw_buf2[DRAW_BUF_PIXELS] __attribute__((section(".sram"), aligned(32)));

static const bsp_display_t *fb;
static void                *heap_mem;
static size_t               heap_len;
static gui_touch_fn         touch_fn;
static gui_stats_t          stats;
static os_sem_t             flush_sem;  /* przerwanie DMA2D: fragment skopiowany */
static volatile bool        flushing;

/* Plik Montserrat-Medium.ttf wklejony do programu przez .incbin (gui/fonts/fonts.S). */
extern const uint8_t gui_ttf_montserrat[];
extern const uint8_t gui_ttf_montserrat_end[];

/* ---- Czas ------------------------------------------------------------------ */

static uint32_t tick_ms(void)
{
    return os_ticks() * (1000u / OS_TICK_HZ);
}

/* ---- Ekran ----------------------------------------------------------------- */

/* W przerwaniu DMA2D: fragment jest już na ekranie, bufor wolny. */
static void flush_done(void *arg)
{
    flushing = false;
    lv_display_flush_ready((lv_display_t *)arg);   /* wolno z przerwania */
    os_sem_give(&flush_sem);
}

/* LVGL skończył rysować `area` do px_map — przenieś to na ekran. */
static void flush_cb(lv_display_t *d, const lv_area_t *area, uint8_t *px_map)
{
    uint16_t w = (uint16_t)lv_area_get_width(area);
    uint16_t h = (uint16_t)lv_area_get_height(area);
    uint16_t *dst = fb->fb + (uint32_t)area->y1 * fb->width + (uint32_t)area->x1;

    stats.flushes++;
    stats.pixels += (uint32_t)w * h;
    if (lv_display_flush_is_last(d))
        stats.frames++;

    /* Wypycha px_map z D-cache, zleca DMA2D i od razu wraca. */
    flushing = true;
    display_blit_async(dst, fb->width, (const uint16_t *)px_map, w, w, h, flush_done, d);
}

/* LVGL potrzebuje bufora, który DMA2D jeszcze kopiuje: śpij do przerwania. */
static void flush_wait_cb(lv_display_t *d)
{
    (void)d;
    while (flushing)
        os_sem_take(&flush_sem, 5);     /* limit czasu: na wypadek zgubionego przerwania */
}

/* ---- Dotyk ------------------------------------------------------------------ */

static void touch_read_cb(lv_indev_t *indev, lv_indev_data_t *data)
{
    (void)indev;
    int32_t x, y;
    if (touch_fn != NULL && touch_fn(&x, &y))
    {
        data->point.x = x;
        data->point.y = y;
        data->state = LV_INDEV_STATE_PRESSED;
    }
    else
    {
        data->state = LV_INDEV_STATE_RELEASED;   /* LVGL pamięta ostatni punkt */
    }
}

/* ---- Start ------------------------------------------------------------------ */

/* lv_init() pyta o pamięć na stertę (LV_MEM_POOL_ALLOC w lv_conf.h). */
void *gui_heap_alloc(size_t size)
{
    if (heap_mem == NULL || heap_len < size)
    {
        printf("\n*** gui: brak %lu B na sterte LVGL (jest %lu B)\n", (unsigned long)size,
               (unsigned long)heap_len);
        for (;;)
            os_delay(1000);             /* sterty jeszcze nie ma — gui_assert_failed nic by nie pokazał */
    }
    return heap_mem;
}

void gui_init(const bsp_display_t *disp, gui_touch_fn touch, void *heap, size_t heap_size)
{
    fb = disp;
    touch_fn = touch;
    heap_mem = heap;
    heap_len = heap_size;

    lv_init();
    lv_tick_set_cb(tick_ms);

    lv_display_t *d = lv_display_create(disp->width, disp->height);
    lv_display_set_color_format(d, LV_COLOR_FORMAT_RGB565);
    lv_display_set_buffers(d, draw_buf1, draw_buf2, sizeof draw_buf1, LV_DISPLAY_RENDER_MODE_PARTIAL);
    lv_display_set_flush_cb(d, flush_cb);
    os_sem_init(&flush_sem, 0);
    lv_display_set_flush_wait_cb(d, flush_wait_cb);

    lv_indev_t *ts = lv_indev_create();
    lv_indev_set_type(ts, LV_INDEV_TYPE_POINTER);
    lv_indev_set_read_cb(ts, touch_read_cb);
}

/* ---- Czcionki ----------------------------------------------------------------- */

typedef struct {
    int32_t    px;
    lv_font_t *font;
} font_slot_t;

/* Każdy rozmiar to osobna czcionka z własną pamięcią podręczną liter (~kilkadziesiąt KB
 * w stercie LVGL). Interfejs używa 8 rozmiarów (12–56 px); zapas na kolejne. */
static font_slot_t fonts[12];

const lv_font_t *gui_font(int32_t px)
{
    for (unsigned i = 0; i < sizeof fonts / sizeof fonts[0]; i++)
    {
        if (fonts[i].px == px)
            return fonts[i].font;
        if (fonts[i].font != NULL)
            continue;
        /* Nowy rozmiar: Tiny TTF czyta kształty liter z pliku .ttf i rysuje
         * je dopiero przy pierwszym użyciu (potem z pamięci podręcznej). */
        size_t size = (size_t)(gui_ttf_montserrat_end - gui_ttf_montserrat);
        /* Bez kerningu (dosuwania par liter, np. „AV”): przy każdej parze liter
         * Tiny TTF przeszukiwałby tabelę w pliku — zauważalnie wolniej. */
        lv_font_t *f = lv_tiny_ttf_create_data_ex(gui_ttf_montserrat, size, px, LV_FONT_KERNING_NONE, 256);
        if (f == NULL)
            return LV_FONT_DEFAULT;
        /* Ikon (LV_SYMBOL_*) w Montserrat nie ma — LVGL poszuka ich w czcionce
         * zapasowej: wbudowanej, z ikonami FontAwesome. */
        f->fallback = px >= 18 ? &lv_font_montserrat_20 : &lv_font_montserrat_14;
        fonts[i].px = px;
        fonts[i].font = f;
        return f;
    }
    /* Zabrakło miejsc: rozmiar domyślny. Po cichu wyglądałoby to jak błąd
     * w układzie ekranu (napis nagle mały) — więc mówimy o tym głośno. */
    LV_LOG_WARN("gui_font: brak miejsca na rozmiar %d px (powieksz fonts[])", (int)px);
    return LV_FONT_DEFAULT;
}

void gui_assert_failed(const char *file, int line)
{
    lv_mem_monitor_t mon;
    lv_mem_monitor(&mon);
    printf("\n*** LVGL assert: %s:%d (sterta: wolne %lu z %lu B, najwiekszy blok %lu B)\n",
           file, line, (unsigned long)mon.free_size, (unsigned long)mon.total_size,
           (unsigned long)mon.free_biggest_size);
    for (;;)
        os_delay(1000);                 /* zadanie gui stoi, reszta systemu działa */
}

void gui_stats(gui_stats_t *st)
{
    *st = stats;
}
