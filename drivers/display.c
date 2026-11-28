/*
 * display.c — DMA2D pod RTOS-em (docs/06, rozdz. 4).
 *
 * Prawie ten sam kształt co drivers/console.c:
 *   zajmij akcelerator → start → sem_take (śpij) → przerwanie → sem_give
 *
 * Różnice:
 *  - Akcelerator zajmujemy semaforem binarnym `gfx_free`, nie mutexem: od etapu 7
 *    kopiowanie bywa asynchroniczne (display_blit_async, docs/08) — zadanie
 *    zleca je i od razu wraca, a akcelerator zwalnia PRZERWANIE na końcu pracy.
 *    Mutexu przerwanie zwolnić nie może (ma właściciela), semafor — tak.
 *    Cena: bez dziedziczenia priorytetu (tu bez znaczenia — DMA2D trwa < 1 ms).
 *  - Używamy go też przed os_start() (czyszczenie ekranu przy starcie). Wtedy
 *    nie ma czego uśpić, więc czekamy, odpytując bit START. `mode` mówi
 *    przerwaniu, co robić — inaczej semafory zostałyby „naładowane” na zapas.
 */
#include "display.h"

#include <stdbool.h>

#include "bsp.h"
#include "os.h"
#include "port.h"

enum { MODE_POLL, MODE_SYNC, MODE_ASYNC };

static os_sem_t   gfx_free;             /* 1 = akcelerator wolny */
static os_sem_t   gfx_done;             /* koniec operacji synchronicznej */
static volatile uint8_t mode;
static void     (*async_done)(void *);
static void      *async_arg;
static bool       hw;
static volatile uint32_t hw_ops;

void display_init(uint32_t irq_prio)
{
    os_sem_init(&gfx_free, 1);
    os_sem_init(&gfx_done, 0);
    hw = bsp_gfx_available();
    if (hw)
        bsp_gfx_init(irq_prio);
}

/* Zajmij akcelerator. Z zadania przy działającym schedulerze: semafor (śpij,
 * jeśli trwa poprzednia operacja). Inaczej: odpytywanie. */
static bool begin(uint8_t m)
{
    if (os_is_running() && !port_in_isr())
    {
        os_sem_take(&gfx_free, OS_WAIT_FOREVER);
        mode = m;
        return true;
    }
    while (bsp_gfx_busy()) { }
    mode = MODE_POLL;
    return false;
}

static void wait_end(bool sem)
{
    if (sem)
        os_sem_take(&gfx_done, OS_WAIT_FOREVER);    /* ← śpimy, DMA2D pracuje */
    else
        while (bsp_gfx_busy()) { }
}

/* W przerwaniu DMA2D: operacja skończona. */
void bsp_gfx_done_callback(void)
{
    hw_ops++;
    uint8_t m = mode;
    if (m == MODE_POLL)
        return;
    mode = MODE_POLL;
    void (*cb)(void *) = async_done;
    os_sem_give(&gfx_free);             /* akcelerator wolny dla następnego */
    if (m == MODE_SYNC)
        os_sem_give(&gfx_done);
    else if (cb != NULL)
        cb(async_arg);                  /* np. „bufor LVGL znów wolny” */
}

void display_fill(uint16_t *dst, uint16_t w, uint16_t h, uint16_t stride, uint16_t color)
{
    if (w == 0u || h == 0u)
        return;
    if (!hw)
    {
        for (uint16_t y = 0; y < h; y++, dst += stride)
            for (uint16_t x = 0; x < w; x++)
                dst[x] = color;
        return;
    }
    bool sem = begin(MODE_SYNC);
    bsp_gfx_fill_start(dst, w, h, stride, color);
    wait_end(sem);
}

static void copy_cpu(uint16_t *dst, uint16_t dst_stride, const uint16_t *src, uint16_t src_stride,
                     uint16_t w, uint16_t h)
{
    for (uint16_t y = 0; y < h; y++, dst += dst_stride, src += src_stride)
        for (uint16_t x = 0; x < w; x++)
            dst[x] = src[x];
}

void display_blit(uint16_t *dst, uint16_t dst_stride, const uint16_t *src, uint16_t src_stride,
                  uint16_t w, uint16_t h)
{
    if (w == 0u || h == 0u)
        return;
    if (!hw)
    {
        copy_cpu(dst, dst_stride, src, src_stride, w, h);
        return;
    }
    bool sem = begin(MODE_SYNC);
    bsp_display_flush(src, (size_t)h * src_stride * 2u);   /* to, co procesor narysował, musi być w pamięci */
    bsp_gfx_copy_start(dst, dst_stride, src, src_stride, w, h);
    wait_end(sem);
}

void display_blit_async(uint16_t *dst, uint16_t dst_stride, const uint16_t *src, uint16_t src_stride,
                        uint16_t w, uint16_t h, void (*done)(void *), void *arg)
{
    if (!hw || !os_is_running() || port_in_isr())
    {
        display_blit(dst, dst_stride, src, src_stride, w, h);   /* nie ma jak czekać — po staremu */
        if (done != NULL)
            done(arg);
        return;
    }
    begin(MODE_ASYNC);                  /* śpi, jeśli DMA2D kopiuje jeszcze poprzedni fragment */
    async_done = done;
    async_arg  = arg;
    bsp_display_flush(src, (size_t)h * src_stride * 2u);
    bsp_gfx_copy_start(dst, dst_stride, src, src_stride, w, h);
    /* wracamy od razu — DMA2D kopiuje, a wołający może już rysować następny fragment */
}

void display_copy(uint16_t *dst, const uint16_t *src, uint16_t w, uint16_t h, uint16_t stride)
{
    display_blit(dst, stride, src, stride, w, h);
}

uint32_t display_hw_ops(void)
{
    return hw_ops;
}
